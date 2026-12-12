// WP-2.1: the DA connector (M-07) against the test simulation server, with a
// test transport in place of the link. Expected reactions of the server:
// tests/citations/da-2.05a.md, "Behaviour".
#include <windows.h>
#include <tlhelp32.h>
#include <objbase.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "connector/connector.h"
#include "opc/opc_da.h"
#include "opc/opc_error.h"
#include "opcsim_ids.h"
#include "test_files.h"
#include "testrunner.h"

namespace codec = spancom::codec;
namespace msg = spancom::codec::msg;
namespace conn = spancom::connector;

namespace {

int run_sim(const wchar_t* arg) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

struct SimRegistration {
    bool ok;
    SimRegistration() : ok(run_sim(L"-regserver") == 0) {}
    ~SimRegistration() { run_sim(L"-unregserver"); }
};

// Records what the connector sends.
class Recorder : public conn::SessionTransport {
public:
    struct Out {
        std::uint32_t channel;
        std::uint16_t type;
        std::uint32_t request_id;  // 0 for messages
        std::string body;
    };
    conn::SendResult respond(std::uint32_t ch, std::uint16_t type, std::uint32_t id,
                             const std::string& body) override {
        if (busy_responses) return conn::SendResult::busy;
        push(Out{ch, type, id, body});
        return conn::SendResult::sent;
    }
    conn::SendResult send(std::uint32_t ch, std::uint16_t type, const std::string& body) override {
        if (busy_type != 0 && busy_type == type) return conn::SendResult::busy;
        push(Out{ch, type, 0, body});
        return conn::SendResult::sent;
    }
    // Review C-02: while set, the channel layer is "full" for messages of
    // this type, or for responses.
    std::atomic<std::uint16_t> busy_type{0};
    std::atomic<bool> busy_responses{false};
    // The response to a request on a channel, waiting up to ms.
    bool response(std::uint32_t ch, std::uint32_t id, std::string* body, unsigned ms = 10000) {
        return wait([&](const Out& o) { return o.channel == ch && o.request_id == id; }, body,
                    ms);
    }
    // A message of the type on the channel that satisfies pred.
    template <typename T>
    bool message(std::uint32_t ch, std::uint16_t type, T* out,
                 const std::function<bool(const T&)>& pred, unsigned ms = 10000) {
        std::string body;
        return wait(
            [&](const Out& o) {
                if (o.channel != ch || o.type != type || o.request_id != 0) return false;
                T m;
                codec::CodecError e;
                if (!codec::decode(o.body, &m, &e) || !pred(m)) return false;
                *out = m;
                return true;
            },
            &body, ms);
    }

private:
    void push(const Out& o) {
        {
            std::lock_guard<std::mutex> lock(m_);
            out_.push_back(o);
        }
        cv_.notify_all();
    }
    bool wait(const std::function<bool(const Out&)>& match, std::string* body, unsigned ms) {
        std::unique_lock<std::mutex> lock(m_);
        return cv_.wait_for(lock, std::chrono::milliseconds(ms), [&] {
            for (const Out& o : out_) {
                if (match(o)) {
                    *body = o.body;
                    return true;
                }
            }
            return false;
        });
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Out> out_;
};

// A client session driven through the connector.
struct Client {
    std::shared_ptr<conn::Connector> connector;
    std::shared_ptr<Recorder> rec;
    std::uint32_t channel;
    std::uint32_t next_id = 1;

    template <typename Req, typename Resp>
    bool call(std::uint16_t type, const Req& req, Resp* resp) {
        const std::uint32_t id = next_id++;
        connector->on_request(channel, type, id, codec::encode(req));
        std::string body;
        // ADR-0035: an OPEN may have to wait for Windows to start the test
        // server; that start is allowed the product's call time-out (30 s)
        // plus a margin. Every other request keeps the 10 s wait.
        const unsigned wait_ms = type == msg::kOpen ? 35000u : 10000u;
        if (!rec->response(channel, id, &body, wait_ms)) return false;
        codec::CodecError e;
        return codec::decode(body, resp, &e);
    }
    void send(std::uint16_t type, const std::string& body) { connector->on_message(channel, type, body); }
};

bool lookup(const std::wstring& name, conn::Exposure* out) {
    if (name == L"Sim") {
        out->prog_id = L"SpanCOM.TestSim.1";
        out->read_only = false;
        return true;
    }
    if (name == L"Sim32") {  // the 32-bit in-process test server (WP-2.10)
        out->prog_id = L"SpanCOM.TestSim32.1";
        out->read_only = false;
        return true;
    }
    if (name == L"SimRules") {  // WP-3.1, TC-210
        static const std::shared_ptr<const spancom::security::ItemRules> rules =
            std::make_shared<const spancom::security::ItemRules>(spancom::security::ItemRules::from_lists(
                {"*"}, {"*", "!Static.R8"}, {"Writable.*", "!Writable.R8"}));
        out->prog_id = L"SpanCOM.TestSim.1";
        out->read_only = false;
        out->rules = rules;
        return true;
    }
    if (name == L"SimBrowse") {  // WP-3.1: the browse rule
        static const std::shared_ptr<const spancom::security::ItemRules> rules =
            std::make_shared<const spancom::security::ItemRules>(
                spancom::security::ItemRules::from_lists({"*", "!Static.*"}, {"*"}, {"*"}));
        out->prog_id = L"SpanCOM.TestSim.1";
        out->read_only = false;
        out->rules = rules;
        return true;
    }
    if (name == L"SimReadOnlyRules") {  // WP-3.1: order of checks
        static const std::shared_ptr<const spancom::security::ItemRules> rules =
            std::make_shared<const spancom::security::ItemRules>(
                spancom::security::ItemRules::from_lists({"*"}, {"*"}, {"*"}));
        out->prog_id = L"SpanCOM.TestSim.1";
        out->read_only = true;
        out->rules = rules;
        return true;
    }
    if (name == L"SimReadOnly") {
        out->prog_id = L"SpanCOM.TestSim.1";
        out->read_only = true;
        return true;
    }
    return false;
}

codec::Value int_value(std::int32_t v) {
    codec::Value x;
    x.vt = codec::kVtI4;
    x.bits = static_cast<std::uint32_t>(v);
    return x;
}
std::int32_t as_int(const codec::Value& v) { return static_cast<std::int32_t>(v.bits); }

// OPEN, ADD_GROUP and ADD_ITEMS; returns the server group and handles.
bool open_with_items(Client& c, const wchar_t* exposure, const std::vector<std::wstring>& ids,
                     std::uint32_t* group, std::vector<std::uint32_t>* handles,
                     std::uint32_t rate = 1000) {
    codec::Open open;
    open.exposure = exposure;
    open.client_name = L"connector test";
    codec::OpenAck ack;
    if (!c.call(msg::kOpen, open, &ack) || ack.result != 0) return false;
    codec::AddGroup ag;
    ag.name = L"g";
    ag.update_rate = rate;
    ag.client_group = 77;
    codec::AddGroupResult agr;
    if (!c.call(msg::kAddGroup, ag, &agr) || static_cast<HRESULT>(agr.result) < 0) return false;
    *group = agr.server_group;
    codec::AddItems ai;
    ai.server_group = agr.server_group;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        codec::ItemDef d;
        d.item_id = ids[i];
        d.client = static_cast<std::uint32_t>(10 + i);
        ai.items.push_back(d);
    }
    codec::AddItemsResult air;
    if (!c.call(msg::kAddItems, ai, &air) || air.result != 0) return false;
    for (const codec::ItemResult& r : air.items) handles->push_back(r.server);
    return true;
}

}  // namespace

TEST_CASE("connector.open_read_write") {
    SimRegistration reg;
    CHECK(reg.ok);
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};

    // An exposure that is not configured is refused.
    codec::Open bad;
    bad.exposure = L"Unknown";
    codec::OpenAck bad_ack;
    Client other{connector, rec, 3};
    CHECK(other.call(msg::kOpen, bad, &bad_ack));
    CHECK(bad_ack.result == codec::TUNNEL_E_NOT_EXPOSED);

    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"Sim", {L"Static.Int4", L"Writable.Int4"}, &group, &h));
    CHECK(h.size() == 2);
    if (h.size() != 2) return;
    codec::Write w;
    w.server_group = group;
    w.handles = {h[0], h[1]};
    w.values = {int_value(5), int_value(321)};
    codec::ItemErrors we;
    CHECK(c.call(msg::kWrite, w, &we));
    std::printf("    WRITE: result 0x%08X, items 0x%08X / 0x%08X\n", we.result,
                we.errors.size() > 0 ? we.errors[0] : 0, we.errors.size() > 1 ? we.errors[1] : 0);
    CHECK(we.result == static_cast<std::uint32_t>(S_FALSE));  // 4.5.5.2, pages 96-97
    CHECK(we.errors.size() == 2 &&
          we.errors[0] == static_cast<std::uint32_t>(spancom::opc::OPC_E_BADRIGHTS) &&
          we.errors[1] == 0);
    codec::Read r;
    r.server_group = group;
    r.source = 2;
    r.handles = {h[0], h[1]};
    codec::ReadResult rr;
    CHECK(c.call(msg::kRead, r, &rr));
    CHECK(rr.result == 0 && rr.items.size() == 2);
    if (rr.items.size() == 2) {
        std::printf("    READ: %d (client %u, quality 0x%02X), %d\n", as_int(rr.items[0].value),
                    rr.items[0].client, rr.items[0].quality, as_int(rr.items[1].value));
        CHECK(as_int(rr.items[0].value) == 1234 && rr.items[0].client == 10);
        CHECK(rr.items[0].quality == 0xC0);
        CHECK(as_int(rr.items[1].value) == 321);
    }
    connector->close_all();
    CHECK(connector->session_count() == 0);
}

TEST_CASE("connector.read_only_exposure_never_writes") {
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"SimReadOnly", {L"Writable.Int4"}, &group, &h));
    if (h.empty()) return;
    codec::Write w;
    w.server_group = group;
    w.handles = {h[0]};
    w.values = {int_value(99)};
    codec::ItemErrors we;
    CHECK(c.call(msg::kWrite, w, &we));
    CHECK(we.result == codec::TUNNEL_E_READ_ONLY);
    codec::Read r;
    r.server_group = group;
    r.source = 2;
    r.handles = {h[0]};
    codec::ReadResult rr;
    CHECK(c.call(msg::kRead, r, &rr));
    CHECK(rr.items.size() == 1 && as_int(rr.items[0].value) != 99);  // unchanged
    connector->close_all();
}

TEST_CASE("connector.subscription_async_refresh_shutdown") {
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 5};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"Sim", {L"Ramp.Int4", L"Static.Int4", L"Control.Shutdown"}, &group,
                          &h, 100));
    if (h.size() != 3) return;
    // Subscription (4.3.3): changes arrive as DATA_CHANGE with transaction 0
    // and the client handles given in ADD_ITEMS.
    codec::ItemValues dc;
    CHECK(rec->message<codec::ItemValues>(5, msg::kDataChange, &dc, [](const codec::ItemValues& m) {
        return m.transaction == 0 && !m.items.empty() && m.items[0].client == 10;
    }));
    std::printf("    DATA_CHANGE: group %u, %u item(s), first client %u\n", dc.client_group,
                static_cast<unsigned>(dc.items.size()), dc.items.empty() ? 0u : dc.items[0].client);
    CHECK(dc.client_group == 77);
    // Asynchronous read: READ_COMPLETE with the transaction.
    codec::AsyncRead ar;
    ar.server_group = group;
    ar.transaction = 42;
    ar.handles = {h[1]};
    c.send(msg::kAsyncRead, codec::encode(ar));
    codec::ItemValues rc;
    CHECK(rec->message<codec::ItemValues>(5, msg::kReadComplete, &rc,
                                          [](const codec::ItemValues& m) { return m.transaction == 42; }));
    CHECK(rc.items.size() == 1 && as_int(rc.items[0].value) == 1234);
    // Refresh: DATA_CHANGE with the transaction, every active item (4.5.6.3).
    codec::Refresh rf;
    rf.server_group = group;
    rf.transaction = 44;
    rf.source = 2;
    c.send(msg::kRefresh, codec::encode(rf));
    codec::ItemValues rfc;
    CHECK(rec->message<codec::ItemValues>(5, msg::kDataChange, &rfc,
                                          [](const codec::ItemValues& m) { return m.transaction == 44; }));
    CHECK(rfc.items.size() == 3);  // every active item (4.5.6.3)
    std::printf("    REFRESH: %u item(s)\n", static_cast<unsigned>(rfc.items.size()));
    // Shutdown request from the real server: SHUTDOWN_NOTICE (4.6.2).
    codec::Write w;
    w.server_group = group;
    w.handles = {h[2]};
    codec::Value t;
    t.vt = codec::kVtBool;
    t.bits = 0xFFFF;
    w.values = {t};
    codec::ItemErrors we;
    CHECK(c.call(msg::kWrite, w, &we));
    codec::ShutdownNotice sn;
    CHECK(rec->message<codec::ShutdownNotice>(5, msg::kShutdownNotice, &sn,
                                              [](const codec::ShutdownNotice&) { return true; }));
    std::printf("    SHUTDOWN_NOTICE: \"%ls\"\n", sn.reason.c_str());
    // CLOSE_SESSION ends the session.
    codec::CloseSession cs;
    c.send(msg::kCloseSession, codec::encode(cs));
    CHECK(connector->session_count() == 0);
    connector->close_all();
}

TEST_CASE("connector.hung_server_blocks_only_its_session") {
    // Part 3, 4.1 and R-04: a hanging call blocks its own session only.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client a{connector, rec, 7};
    Client b{connector, rec, 9};
    b.next_id = 1000;
    std::uint32_t ga = 0;
    std::uint32_t gb = 0;
    std::vector<std::uint32_t> ha;
    std::vector<std::uint32_t> hb;
    CHECK(open_with_items(a, L"Sim", {L"Hang.Read"}, &ga, &ha));
    CHECK(open_with_items(b, L"Sim", {L"Static.Int4", L"Control.ReleaseHang"}, &gb, &hb));
    if (ha.empty() || hb.size() != 2) return;
    // Session A's read hangs in the real server.
    codec::Read r;
    r.server_group = ga;
    r.source = 2;
    r.handles = {ha[0]};
    const std::uint32_t hung_id = a.next_id++;
    connector->on_request(7, msg::kRead, hung_id, codec::encode(r));
    Sleep(300);
    std::string body;
    CHECK(!rec->response(7, hung_id, &body, 10));  // still hanging
    // Session B goes on.
    const ULONGLONG t0 = GetTickCount64();
    codec::Read rb;
    rb.server_group = gb;
    rb.source = 2;
    rb.handles = {hb[0]};
    codec::ReadResult rrb;
    CHECK(b.call(msg::kRead, rb, &rrb));
    const ULONGLONG took = GetTickCount64() - t0;
    std::printf("    session B read during session A's hang: %llu ms\n", took);
    CHECK(took < 2000 && rrb.items.size() == 1);
    // Release the hang: A's read answers.
    codec::Write w;
    w.server_group = gb;
    w.handles = {hb[1]};
    codec::Value t;
    t.vt = codec::kVtBool;
    t.bits = 0xFFFF;
    w.values = {t};
    codec::ItemErrors we;
    CHECK(b.call(msg::kWrite, w, &we));
    CHECK(rec->response(7, hung_id, &body, 5000));
    connector->close_all();
}

namespace {

// An Int4 item read from the device through a client session.
bool read_writable(Client& c, std::uint32_t group, std::uint32_t handle, std::int32_t* out) {
    codec::Read r;
    r.server_group = group;
    r.source = 2;
    r.handles = {handle};
    codec::ReadResult rr;
    if (!c.call(msg::kRead, r, &rr) || rr.items.size() != 1) return false;
    *out = as_int(rr.items[0].value);
    return true;
}

bool write_one(Client& c, std::uint32_t group, std::uint32_t handle, const codec::Value& v,
               codec::ItemErrors* we) {
    codec::Write w;
    w.server_group = group;
    w.handles = {handle};
    w.values = {v};
    return c.call(msg::kWrite, w, we);
}

codec::Value true_value() {
    codec::Value t;
    t.vt = codec::kVtBool;
    t.bits = 0xFFFF;
    return t;
}

}  // namespace

TEST_CASE("connector.queued_write_dropped_on_link_loss") {
    // Review C-01 (REL-004): a write waiting in a session's queue behind a
    // hung call when the link breaks is never carried out afterwards.
    // Shared.Int4 has one value per test-server process, so the second
    // session sees what the first one wrote.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client a{connector, rec, 7};
    std::uint32_t ga = 0;
    std::vector<std::uint32_t> ha;
    CHECK(open_with_items(a, L"Sim", {L"Hang.Read", L"Shared.Int4"}, &ga, &ha));
    if (ha.size() != 2) return;
    codec::ItemErrors we;
    CHECK(write_one(a, ga, ha[1], int_value(1), &we) && we.result == 0);
    // A read that hangs, then a write queued behind it.
    codec::Read r;
    r.server_group = ga;
    r.source = 2;
    r.handles = {ha[0]};
    connector->on_request(7, msg::kRead, a.next_id++, codec::encode(r));
    Sleep(300);
    codec::Write w;
    w.server_group = ga;
    w.handles = {ha[1]};
    w.values = {int_value(4242)};
    const std::uint32_t write_id = a.next_id++;
    connector->on_request(7, msg::kWrite, write_id, codec::encode(w));
    Sleep(100);
    connector->on_link(false);  // the link breaks
    // A new session (same server process: session A still holds it) releases
    // the hang and reads the item.
    Client c{connector, rec, 11};
    c.next_id = 5000;
    std::uint32_t gc = 0;
    std::vector<std::uint32_t> hc;
    CHECK(open_with_items(c, L"Sim", {L"Shared.Int4", L"Control.ReleaseHang"}, &gc, &hc));
    if (hc.size() != 2) return;
    CHECK(write_one(c, gc, hc[1], true_value(), &we));
    Sleep(1000);  // session A's read returns; its queue must be gone
    std::int32_t value = 0;
    CHECK(read_writable(c, gc, hc[0], &value));
    std::printf("    Shared.Int4 after the link break: %d (4242 would mean the queued write ran)\n", value);
    CHECK(value == 1);
    std::string body;
    CHECK(!rec->response(7, write_id, &body, 10));  // dropped, never answered with a result
    connector->close_all();
}

TEST_CASE("connector.queued_write_refused_after_wait_limit") {
    // Review C-01 (REL-004, ADR-0025): a write that waited in the queue
    // longer than write_wait_ms is refused, not carried out late; the same
    // for an asynchronous write.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    conn::ConnectorSettings settings;
    settings.write_wait_ms = 500;
    auto connector = conn::Connector::create(rec, lookup, settings);
    Client a{connector, rec, 7};
    Client b{connector, rec, 9};
    b.next_id = 1000;
    std::uint32_t ga = 0;
    std::uint32_t gb = 0;
    std::vector<std::uint32_t> ha;
    std::vector<std::uint32_t> hb;
    CHECK(open_with_items(a, L"Sim", {L"Hang.Read", L"Shared.Int4"}, &ga, &ha));
    CHECK(open_with_items(b, L"Sim", {L"Shared.Int4", L"Control.ReleaseHang"}, &gb, &hb));
    if (ha.size() != 2 || hb.size() != 2) return;
    codec::ItemErrors we;
    CHECK(write_one(a, ga, ha[1], int_value(1), &we) && we.result == 0);
    codec::Read r;
    r.server_group = ga;
    r.source = 2;
    r.handles = {ha[0]};
    connector->on_request(7, msg::kRead, a.next_id++, codec::encode(r));
    Sleep(300);
    // A synchronous and an asynchronous write wait behind the hung read.
    codec::Write w;
    w.server_group = ga;
    w.handles = {ha[1]};
    w.values = {int_value(4242)};
    const std::uint32_t write_id = a.next_id++;
    connector->on_request(7, msg::kWrite, write_id, codec::encode(w));
    codec::AsyncWrite aw;
    aw.server_group = ga;
    aw.transaction = 31;
    aw.handles = {ha[1]};
    aw.values = {int_value(5353)};
    a.send(msg::kAsyncWrite, codec::encode(aw));
    Sleep(1000);  // longer than write_wait_ms
    CHECK(write_one(b, gb, hb[1], true_value(), &we));  // release the hang
    std::string body;
    CHECK(rec->response(7, write_id, &body, 5000));
    codec::ItemErrors refused;
    codec::CodecError e;
    CHECK(codec::decode(body, &refused, &e));
    std::printf("    queued WRITE answered 0x%08X\n", refused.result);
    CHECK(refused.result == codec::TUNNEL_E_TIMEOUT);
    codec::WriteComplete wc;
    CHECK(rec->message<codec::WriteComplete>(7, msg::kWriteComplete, &wc,
                                             [](const codec::WriteComplete& m) { return m.transaction == 31; },
                                             5000));
    CHECK(wc.master_error == codec::TUNNEL_E_TIMEOUT);
    std::int32_t value = 0;
    CHECK(read_writable(b, gb, hb[0], &value));
    std::printf("    Shared.Int4 after the refused writes: %d\n", value);
    CHECK(value == 1);
    // A write that did not wait is carried out as before.
    CHECK(write_one(a, ga, ha[1], int_value(77), &we) && we.result == 0);
    CHECK(read_writable(b, gb, hb[0], &value) && value == 77);
    connector->close_all();
}

TEST_CASE("connector.refused_send_is_sent_again") {
    // Review C-02: a message the channel layer cannot take now is kept and
    // sent when there is room: a data change (newest value per item), a
    // response. Nothing is dropped in silence.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 5};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"Sim", {L"Writable.Int4"}, &group, &h, 50));
    if (h.size() != 1) return;
    codec::ItemErrors we;
    CHECK(write_one(c, group, h[0], int_value(10), &we) && we.result == 0);
    codec::ItemValues dc;
    CHECK(rec->message<codec::ItemValues>(5, msg::kDataChange, &dc, [](const codec::ItemValues& m) {
        return m.transaction == 0 && m.items.size() == 1 && as_int(m.items[0].value) == 10;
    }));
    // The channel is full for data changes while the value changes twice.
    rec->busy_type = msg::kDataChange;
    CHECK(write_one(c, group, h[0], int_value(11), &we) && we.result == 0);
    CHECK(write_one(c, group, h[0], int_value(12), &we) && we.result == 0);
    Sleep(500);  // the server has reported both changes meanwhile
    rec->busy_type = 0;
    const ULONGLONG t0 = GetTickCount64();
    const bool arrived = rec->message<codec::ItemValues>(5, msg::kDataChange, &dc, [](const codec::ItemValues& m) {
        return m.transaction == 0 && m.items.size() == 1 && as_int(m.items[0].value) == 12;
    }, 3000);
    std::printf("    newest value after the channel had room again: %s after %llu ms\n",
                arrived ? "arrived" : "MISSING", GetTickCount64() - t0);
    CHECK(arrived);
    // A response the channel cannot take now arrives later.
    rec->busy_responses = true;
    codec::Read r;
    r.server_group = group;
    r.source = 2;
    r.handles = {h[0]};
    const std::uint32_t id = c.next_id++;
    connector->on_request(5, msg::kRead, id, codec::encode(r));
    Sleep(300);
    rec->busy_responses = false;
    std::string body;
    CHECK(rec->response(5, id, &body, 3000));
    CHECK(connector->dropped_messages() == 0);
    connector->close_all();
}

namespace {

int kill_sim_processes() {
    int killed = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"spancom_opcsim.exe") == 0) {
            HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (h != nullptr) {
                if (TerminateProcess(h, 9)) ++killed;
                WaitForSingleObject(h, 5000);
                CloseHandle(h);
            }
        }
    }
    CloseHandle(snap);
    return killed;
}

// The test server refuses the n-th AddGroup after its next start.
bool refuse_after_restart(DWORD n) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\SpanCOM\\TestSim", 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool ok = RegSetValueExW(key, L"RefuseAddGroup", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&n),
                                   sizeof n) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok;
}

}  // namespace

TEST_CASE("connector.group_refused_after_restart_no_crash") {
    // Review M-01: the real server restarts and refuses one group when the
    // connector makes it again. Calls on that group are answered with an
    // error; the service does not crash.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    conn::ConnectorSettings settings;
    settings.status_poll_ms = 200;
    settings.reconnect_first_ms = 200;
    settings.reconnect_max_ms = 1000;
    auto connector = conn::Connector::create(rec, lookup, settings);
    Client c{connector, rec, 3};
    std::uint32_t ga = 0;
    std::vector<std::uint32_t> ha;
    CHECK(open_with_items(c, L"Sim", {L"Writable.Int4"}, &ga, &ha));
    // A second group, accepted after the restart: shows when it is done.
    codec::AddGroup ag;
    ag.name = L"second";
    ag.update_rate = 1000;
    ag.client_group = 78;
    codec::AddGroupResult agr;
    CHECK(c.call(msg::kAddGroup, ag, &agr) && agr.result == 0);
    codec::AddItems ai;
    ai.server_group = agr.server_group;
    codec::ItemDef d;
    d.item_id = L"Static.Int4";
    d.client = 50;
    ai.items.push_back(d);
    codec::AddItemsResult air;
    CHECK(c.call(msg::kAddItems, ai, &air) && air.result == 0 && air.items.size() == 1);
    if (ha.size() != 1 || air.items.size() != 1) return;
    CHECK(refuse_after_restart(1));  // the first group made again: ga
    CHECK(kill_sim_processes() >= 1);
    // Wait until the second group reads again: the connector has reconnected.
    codec::Read r;
    r.server_group = agr.server_group;
    r.source = 2;
    r.handles = {air.items[0].server};
    bool back = false;
    const ULONGLONG end = GetTickCount64() + 20000;
    while (!back && GetTickCount64() < end) {
        codec::ReadResult rr;
        back = c.call(msg::kRead, r, &rr) && rr.result == 0 && rr.items.size() == 1;
        if (!back) Sleep(100);
    }
    CHECK(back);
    // Calls on the refused group: answered, no crash.
    codec::AddItems more;
    more.server_group = ga;
    codec::ItemDef d2;
    d2.item_id = L"Static.R8";
    d2.client = 60;
    more.items.push_back(d2);
    codec::AddItemsResult mr;
    CHECK(c.call(msg::kAddItems, more, &mr));
    std::printf("    ADD_ITEMS on the refused group: 0x%08X\n", mr.result);
    CHECK(FAILED(static_cast<HRESULT>(mr.result)));
    codec::ItemHandles ih;
    ih.server_group = ga;
    ih.handles = {ha[0]};
    ih.active = false;
    codec::ItemErrors ie;
    CHECK(c.call(msg::kSetActive, ih, &ie) && FAILED(static_cast<HRESULT>(ie.result)));
    CHECK(c.call(msg::kRemoveItems, ih, &ie) && FAILED(static_cast<HRESULT>(ie.result)));
    codec::SetDatatypes sd;
    sd.server_group = ga;
    sd.handles = {ha[0]};
    sd.types = {5};
    CHECK(c.call(msg::kSetDatatype, sd, &ie) && FAILED(static_cast<HRESULT>(ie.result)));
    connector->close_all();
    kill_sim_processes();
}

namespace {

// Registers (or removes) the 32-bit in-process test server for the current
// user with the 32-bit regsvr32.
bool regsvr32(bool reg) {
    wchar_t dir[MAX_PATH] = {};
    if (GetSystemWow64DirectoryW(dir, MAX_PATH) == 0) {
        // A 32-bit Windows (not a test target), or a 32-bit view already.
        GetSystemDirectoryW(dir, MAX_PATH);
    }
    std::wstring cmd = L"\"" + std::wstring(dir) + L"\\regsvr32.exe\" /s " + (reg ? L"" : L"/u ") + L"\"" +
                       std::wstring(SPANCOM_OPCSIM32_PATH) + L"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code == 0;
}

}  // namespace

TEST_CASE("connector.inproc32_server_reached") {
    // WP-2.10 acceptance (TUN-007): a 32-bit in-process server is reached.
    // The 64-bit build cannot load it and goes through the helper
    // spancom-com32.exe; the 32-bit legacy build loads it directly.
    CHECK(regsvr32(true));
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        IUnknown* direct = nullptr;
        const HRESULT dh = CoCreateInstance(spancom::opcsim::CLSID_TestSim32, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_IUnknown, reinterpret_cast<void**>(&direct));
        if (direct != nullptr) direct->Release();
        std::printf("    loading the DLL into this %d-bit process: 0x%08lX\n", static_cast<int>(sizeof(void*) * 8),
                    static_cast<unsigned long>(dh));
#ifdef _WIN64
        CHECK(FAILED(dh));  // hence the helper
#else
        CHECK(SUCCEEDED(dh));
#endif
    }
    {
        auto rec = std::make_shared<Recorder>();
        conn::ConnectorSettings settings;
        settings.com32_helper = SPANCOM_COM32_HELPER_PATH;
        auto connector = conn::Connector::create(rec, lookup, settings);
        Client c{connector, rec, 3};
        std::uint32_t group = 0;
        std::vector<std::uint32_t> h;
        CHECK(open_with_items(c, L"Sim32", {L"Static.Int4", L"Writable.Int4"}, &group, &h, 100));
        if (h.size() == 2) {
            std::int32_t v = 0;
            CHECK(read_writable(c, group, h[0], &v) && v == 1234);
            codec::ItemErrors we;
            CHECK(write_one(c, group, h[1], int_value(77), &we) && we.result == 0);
            CHECK(read_writable(c, group, h[1], &v) && v == 77);
            codec::ItemValues dc;
            CHECK(rec->message<codec::ItemValues>(3, msg::kDataChange, &dc, [](const codec::ItemValues& m) {
                for (const codec::ItemValue& x : m.items) {
                    if (x.client == 11 && as_int(x.value) == 77) return true;
                }
                return false;
            }));
            std::printf("    read 1234, wrote and read back 77, data change received\n");
        }
        connector->close_all();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    CHECK(regsvr32(false));
}

TEST_CASE("connector.close_all_waits_for_sessions_stopping_after_link_loss") {
    // Found in WP-2.10: after a link loss the sessions stop on threads of
    // their own. close_all (the service's stop) must wait until they have
    // released the real server's objects; otherwise the real server keeps
    // them until COM's clean-up, minutes later. Here session A is inside a
    // hung read when the link breaks; the hang is released after 1 s from a
    // second connector; close_all must not return before that.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    auto rec2 = std::make_shared<Recorder>();
    auto other = conn::Connector::create(rec2, lookup);
    Client a{connector, rec, 7};
    Client b{other, rec2, 9};
    b.next_id = 1000;
    std::uint32_t ga = 0;
    std::uint32_t gb = 0;
    std::vector<std::uint32_t> ha;
    std::vector<std::uint32_t> hb;
    CHECK(open_with_items(a, L"Sim", {L"Hang.Read"}, &ga, &ha));
    CHECK(open_with_items(b, L"Sim", {L"Control.ReleaseHang"}, &gb, &hb));
    if (ha.size() != 1 || hb.size() != 1) return;
    codec::Read r;
    r.server_group = ga;
    r.source = 2;
    r.handles = {ha[0]};
    connector->on_request(7, msg::kRead, a.next_id++, codec::encode(r));
    Sleep(300);
    connector->on_link(false);
    std::thread releaser([&] {
        Sleep(1000);
        codec::ItemErrors we;
        write_one(b, gb, hb[0], true_value(), &we);
    });
    const ULONGLONG t0 = GetTickCount64();
    connector->close_all();
    const ULONGLONG took = GetTickCount64() - t0;
    releaser.join();
    std::printf("    close_all after the link loss returned after %llu ms (the hang was released after 1000 ms)\n", took);
    CHECK(took >= 800);
    other->close_all();
}

namespace {

codec::Value r8_value(double d) {
    codec::Value x;
    x.vt = codec::kVtR8;
    std::memcpy(&x.bits, &d, sizeof d);
    return x;
}

std::int32_t write_count(Client& c, std::uint32_t group, std::uint32_t handle) {
    std::int32_t v = -1;
    read_writable(c, group, handle, &v);
    return v;
}

}  // namespace

TEST_CASE("connector.tc209_read_only_exposure") {
    // TC-209 (SEC-006): synchronous and asynchronous writes on a read-only
    // exposure are refused at the server-side node; the server is never
    // called (its write count stays 0).
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"SimReadOnly", {L"Writable.Int4", L"Control.WriteCount"}, &group, &h));
    if (h.size() != 2) return;
    codec::ItemErrors we;
    CHECK(write_one(c, group, h[0], int_value(5), &we));
    CHECK(we.result == codec::TUNNEL_E_READ_ONLY);
    CHECK(we.errors.size() == 1 && we.errors[0] == codec::TUNNEL_E_READ_ONLY);
    codec::AsyncWrite aw;
    aw.server_group = group;
    aw.transaction = 21;
    aw.handles = {h[0]};
    aw.values = {int_value(6)};
    c.send(msg::kAsyncWrite, codec::encode(aw));
    codec::WriteComplete wc;
    CHECK(rec->message<codec::WriteComplete>(1, msg::kWriteComplete, &wc,
                                             [](const codec::WriteComplete& m) { return m.transaction == 21; }));
    CHECK(wc.master_error == codec::TUNNEL_E_READ_ONLY);
    const std::int32_t writes = write_count(c, group, h[1]);
    std::printf("    TC-209: sync write 0x%08X, async write completion 0x%08X, writes at the server: %d\n", we.result,
                wc.master_error, writes);
    CHECK(writes == 0);
    connector->close_all();
}

TEST_CASE("connector.tc210_item_rules") {
    // TC-210 (SEC-007, ADR-0028): read allowed, write denied by pattern. The
    // read succeeds; the write is refused per item; mixed calls return
    // per-item results. Rules: read "*" and "!Static.R8"; write "Writable.*"
    // and "!Writable.R8".
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    codec::Open open;
    open.exposure = L"SimRules";
    codec::OpenAck ack;
    CHECK(c.call(msg::kOpen, open, &ack) && ack.result == 0);
    codec::AddGroup ag;
    ag.name = L"g";
    ag.update_rate = 1000;
    ag.client_group = 77;
    codec::AddGroupResult agr;
    CHECK(c.call(msg::kAddGroup, ag, &agr) && agr.result == 0);
    // AddItems: Static.R8 may not be read, so it is refused per item.
    codec::AddItems ai;
    ai.server_group = agr.server_group;
    const wchar_t* ids[] = {L"Writable.Int4", L"Writable.R8", L"Static.R8", L"Control.WriteCount"};
    for (int i = 0; i < 4; ++i) {
        codec::ItemDef d;
        d.item_id = ids[i];
        d.client = static_cast<std::uint32_t>(10 + i);
        ai.items.push_back(d);
    }
    codec::AddItemsResult air;
    CHECK(c.call(msg::kAddItems, ai, &air));
    CHECK(air.result == static_cast<std::uint32_t>(S_FALSE) && air.items.size() == 4);
    if (air.items.size() != 4) return;
    CHECK(air.items[0].error == 0 && air.items[1].error == 0 && air.items[3].error == 0);
    CHECK(air.items[2].error == codec::TUNNEL_E_RULE_DENIED);
    const std::uint32_t g = agr.server_group;
    const std::uint32_t h_int = air.items[0].server;
    const std::uint32_t h_r8 = air.items[1].server;
    const std::uint32_t h_count = air.items[3].server;
    // Read allowed.
    std::int32_t v = 0;
    CHECK(read_writable(c, g, h_int, &v));
    // Mixed synchronous write: Writable.Int4 written, Writable.R8 refused.
    codec::Write w;
    w.server_group = g;
    w.handles = {h_int, h_r8};
    w.values = {int_value(5), r8_value(2.5)};
    codec::ItemErrors we;
    CHECK(c.call(msg::kWrite, w, &we));
    CHECK(we.result == static_cast<std::uint32_t>(S_FALSE));
    CHECK(we.errors.size() == 2 && we.errors[0] == 0 && we.errors[1] == codec::TUNNEL_E_RULE_DENIED);
    CHECK(read_writable(c, g, h_int, &v) && v == 5);
    CHECK(write_count(c, g, h_count) == 1);  // only the allowed item reached the server
    // Mixed asynchronous write: one completion with a result for each item.
    codec::AsyncWrite aw;
    aw.server_group = g;
    aw.transaction = 41;
    aw.handles = {h_int, h_r8};
    aw.values = {int_value(6), r8_value(3.5)};
    c.send(msg::kAsyncWrite, codec::encode(aw));
    codec::WriteComplete wc;
    CHECK(rec->message<codec::WriteComplete>(1, msg::kWriteComplete, &wc,
                                             [](const codec::WriteComplete& m) { return m.transaction == 41; }));
    CHECK(wc.master_error == static_cast<std::uint32_t>(S_FALSE));
    bool int_ok = false;
    bool r8_refused = false;
    for (std::size_t i = 0; i < wc.clients.size() && i < wc.errors.size(); ++i) {
        if (wc.clients[i] == 10 && wc.errors[i] == 0) int_ok = true;
        if (wc.clients[i] == 11 && wc.errors[i] == codec::TUNNEL_E_RULE_DENIED) r8_refused = true;
    }
    CHECK(int_ok && r8_refused);
    // An asynchronous write of only the refused item: the server is not called.
    aw.transaction = 42;
    aw.handles = {h_r8};
    aw.values = {r8_value(4.5)};
    c.send(msg::kAsyncWrite, codec::encode(aw));
    CHECK(rec->message<codec::WriteComplete>(1, msg::kWriteComplete, &wc,
                                             [](const codec::WriteComplete& m) { return m.transaction == 42; }));
    CHECK(wc.clients.size() == 1 && wc.errors.size() == 1 && wc.errors[0] == codec::TUNNEL_E_RULE_DENIED);
    const std::int32_t writes = write_count(c, g, h_count);
    std::printf("    TC-210: AddItems S_FALSE (Static.R8 refused); mixed write S_FALSE [0, rule]; "
                "async completion with both items; writes at the server: %d (2 expected)\n", writes);
    CHECK(writes == 2);
    // The properties of an item that may not be read.
    codec::GetProperties gp;
    gp.op = codec::kPropertiesQuery;
    gp.item_id = L"Static.R8";
    codec::Properties pr;
    CHECK(c.call(msg::kGetProperties, gp, &pr) && pr.result == codec::TUNNEL_E_RULE_DENIED);
    connector->close_all();
}

namespace {

int count_sim_processes() {
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"spancom_opcsim.exe") == 0) ++n;
    }
    CloseHandle(snap);
    return n;
}

bool browse(Client& c, std::uint8_t op, std::uint32_t kind, const std::wstring& text, codec::BrowseResult* r) {
    codec::Browse m;
    m.op = op;
    m.kind = kind;
    m.text = text;
    return c.call(msg::kBrowse, m, r);
}

bool contains_prefix(const std::vector<std::wstring>& v, const std::wstring& prefix) {
    for (const std::wstring& x : v) {
        if (x.compare(0, prefix.size(), prefix) == 0) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("connector.tc208_exposure_list") {
    // TC-208 (SEC-005): a peer opens a server that is not exposed to it. It
    // is refused, and the server is never started.
    SimRegistration reg;
    kill_sim_processes();
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    codec::Open open;
    open.exposure = L"SpanCOM.TestSim.1";  // registered on this computer, but not exposed
    codec::OpenAck ack;
    CHECK(c.call(msg::kOpen, open, &ack));
    Sleep(500);
    const int running = count_sim_processes();
    std::printf("    TC-208: OPEN of a server not exposed: 0x%08X; test server processes running: %d\n", ack.result,
                running);
    CHECK(ack.result == codec::TUNNEL_E_NOT_EXPOSED);
    CHECK(running == 0);
    connector->close_all();
}

TEST_CASE("connector.browse_rule_filters_items") {
    // SEC-007, WP-3.1: the browse rule "*" and "!Static.*". Items under
    // Static are left out of flat and leaf browsing, their IDs are refused;
    // branches are shown.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    codec::Open open;
    open.exposure = L"SimBrowse";
    codec::OpenAck ack;
    CHECK(c.call(msg::kOpen, open, &ack) && ack.result == 0);
    codec::BrowseResult flat;
    CHECK(browse(c, codec::kBrowseItemIds, spancom::opc::OPC_FLAT, L"", &flat));
    CHECK(flat.result == 0);
    CHECK(contains_prefix(flat.strings, L"Writable."));
    CHECK(!contains_prefix(flat.strings, L"Static."));
    codec::BrowseResult branches;
    CHECK(browse(c, codec::kBrowseItemIds, spancom::opc::OPC_BRANCH, L"", &branches));
    bool static_branch = false;
    for (const std::wstring& x : branches.strings) static_branch = static_branch || x == L"Static";
    CHECK(static_branch);
    codec::BrowseResult moved;
    CHECK(browse(c, codec::kBrowseChangePosition, spancom::opc::OPC_BROWSE_DOWN, L"Static", &moved) &&
          moved.result == 0);
    codec::BrowseResult leaves;
    CHECK(browse(c, codec::kBrowseItemIds, spancom::opc::OPC_LEAF, L"", &leaves));
    std::printf("    flat: %zu items, none under Static; Static leaves: %zu, result 0x%08X\n", flat.strings.size(),
                leaves.strings.size(), leaves.result);
    CHECK(leaves.result == static_cast<std::uint32_t>(S_FALSE) && leaves.strings.empty());
    codec::BrowseResult id;
    CHECK(browse(c, codec::kBrowseGetItemId, 0, L"Int4", &id));
    CHECK(id.result == codec::TUNNEL_E_RULE_DENIED && id.item_id.empty());
    connector->close_all();
}

TEST_CASE("connector.order_of_checks_read_only_before_rules") {
    // Part 2, 5.9: exposure, then read-only, then the item rule. A write on
    // a read-only exposure whose rules would allow it is refused as
    // read-only.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client c{connector, rec, 1};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"SimReadOnlyRules", {L"Writable.Int4"}, &group, &h));
    if (h.size() != 1) return;
    codec::ItemErrors we;
    CHECK(write_one(c, group, h[0], int_value(5), &we));
    CHECK(we.result == codec::TUNNEL_E_READ_ONLY);
    connector->close_all();
}

namespace {

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(line);
        start = end + 1;
    }
    return out;
}

}  // namespace

TEST_CASE("connector.tc211_audit_of_writes") {
    // TC-211 (SEC-008): 100 writes by two Windows accounts give 100 records
    // with the right account, item, value and result. The accounts come in
    // the WRITE messages (ADR-0030), as the facade sends them.
    SimRegistration reg;
    spancom::test::TempDir dir;
    auto rec = std::make_shared<Recorder>();
    conn::ConnectorSettings settings;
    settings.audit = std::make_shared<spancom::security::AuditLog>(dir.path() + L"\\audit.log");
    settings.peer = L"link-a";
    auto connector = conn::Connector::create(rec, lookup, settings);
    Client c{connector, rec, 1};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"Sim", {L"Writable.Int4"}, &group, &h));
    if (h.size() != 1) return;
    for (int i = 0; i < 100; ++i) {
        codec::Write w;
        w.server_group = group;
        w.handles = {h[0]};
        w.values = {int_value(1000 + i)};
        w.account = (i % 2) == 0 ? L"SITE\\alice" : L"SITE\\bob";
        codec::ItemErrors we;
        CHECK(c.call(msg::kWrite, w, &we) && we.result == 0);
    }
    const std::vector<std::string> lines = lines_of(spancom::test::read_all(dir.path() + L"\\audit.log"));
    std::size_t right = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        const std::string account = (i % 2) == 0 ? "account=SITE\\\\alice" : "account=SITE\\\\bob";
        if (l.find("\twrite\t") != std::string::npos && l.find("peer=link-a") != std::string::npos &&
            l.find(account) != std::string::npos && l.find("server=SpanCOM.TestSim.1") != std::string::npos &&
            l.find("item=Writable.Int4") != std::string::npos &&
            l.find("value=" + std::to_string(1000 + i)) != std::string::npos &&
            l.find("result=0x00000000") != std::string::npos) {
            ++right;
        }
    }
    std::printf("    TC-211: %zu records, %zu with the right account, item, value and result\n", lines.size(), right);
    CHECK(lines.size() == 100);
    CHECK(right == 100);
    CHECK(connector->audit_failures() == 0);
    connector->close_all();
}

TEST_CASE("connector.tc212_audit_failure_refuses_writes") {
    // TC-212 (Part 2, 5.9): with the audit file made unwritable, writes are
    // refused and never carried out; reads continue. Writes work again once
    // the file can be written.
    SimRegistration reg;
    spancom::test::TempDir dir;
    const std::wstring path = dir.path() + L"\\audit.log";
    auto rec = std::make_shared<Recorder>();
    conn::ConnectorSettings settings;
    settings.audit = std::make_shared<spancom::security::AuditLog>(path);
    auto connector = conn::Connector::create(rec, lookup, settings);
    Client c{connector, rec, 1};
    std::uint32_t group = 0;
    std::vector<std::uint32_t> h;
    CHECK(open_with_items(c, L"Sim", {L"Writable.Int4", L"Control.WriteCount"}, &group, &h));
    if (h.size() != 2) return;
    codec::ItemErrors we;
    CHECK(write_one(c, group, h[0], int_value(1), &we) && we.result == 0);
    CHECK(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
    CHECK(write_one(c, group, h[0], int_value(2), &we));
    CHECK(we.result == codec::TUNNEL_E_AUDIT_FAILED);
    CHECK(we.errors.size() == 1 && we.errors[0] == codec::TUNNEL_E_AUDIT_FAILED);
    codec::AsyncWrite aw;
    aw.server_group = group;
    aw.transaction = 51;
    aw.handles = {h[0]};
    aw.values = {int_value(3)};
    c.send(msg::kAsyncWrite, codec::encode(aw));
    codec::WriteComplete wc;
    CHECK(rec->message<codec::WriteComplete>(1, msg::kWriteComplete, &wc,
                                             [](const codec::WriteComplete& m) { return m.transaction == 51; }));
    CHECK(wc.master_error == codec::TUNNEL_E_AUDIT_FAILED);
    std::int32_t v = 0;
    CHECK(read_writable(c, group, h[0], &v) && v == 1);  // reads continue; the refused writes never ran
    const std::int32_t writes = write_count(c, group, h[1]);
    std::printf("    TC-212: sync write 0x%08X, async completion 0x%08X, value %d, writes at the server: %d\n",
                we.result, wc.master_error, v, writes);
    CHECK(writes == 1);
    CHECK(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);
    CHECK(write_one(c, group, h[0], int_value(4), &we) && we.result == 0);
    CHECK(read_writable(c, group, h[0], &v) && v == 4);
    connector->close_all();
}

TEST_CASE("connector.end_sessions_of_exposure") {
    // WP-4.4 (CFG-007, ADR-0036): the configuration of exposure "SimRules"
    // changed. Its session receives the shutdown notice with the reason and
    // ends; the session on "Sim" is not touched and reads on.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto connector = conn::Connector::create(rec, lookup);
    Client a{connector, rec, 1};
    Client b{connector, rec, 3};
    std::uint32_t ga = 0;
    std::uint32_t gb = 0;
    std::vector<std::uint32_t> ha;
    std::vector<std::uint32_t> hb;
    CHECK(open_with_items(a, L"Sim", {L"Writable.Int4"}, &ga, &ha));
    CHECK(open_with_items(b, L"SimRules", {L"Writable.Int4"}, &gb, &hb));
    if (ha.size() != 1 || hb.size() != 1) return;
    std::int32_t v = 0;
    CHECK(read_writable(a, ga, ha[0], &v));
    CHECK(read_writable(b, gb, hb[0], &v));
    CHECK(connector->session_count() == 2);

    const std::wstring reason = L"The tunnel's configuration for this server changed";
    const std::size_t ended = connector->end_sessions_of(L"SimRules", reason);
    std::printf("    sessions ended: %zu\n", ended);
    CHECK(ended == 1);
    codec::ShutdownNotice n;
    CHECK(rec->message<codec::ShutdownNotice>(3, msg::kShutdownNotice, &n,
                                              [](const codec::ShutdownNotice&) { return true; }, 5000));
    CHECK(n.reason == reason);
    CHECK(connector->session_count() == 1);
    CHECK(!read_writable(b, gb, hb[0], &v));  // no session on that channel any more
    // The other session: no notice, and it reads on.
    codec::ShutdownNotice none;
    CHECK(!rec->message<codec::ShutdownNotice>(1, msg::kShutdownNotice, &none,
                                               [](const codec::ShutdownNotice&) { return true; }, 500));
    CHECK(read_writable(a, ga, ha[0], &v));
    // An exposure without sessions: nothing to end.
    CHECK(connector->end_sessions_of(L"SimReadOnly", reason) == 0);
    connector->close_all();
}

TEST_CASE("connector.trace_per_exposure") {
    // WP-4.6 (DGN-003, ADR-0038): the sessions of a traced exposure give a
    // line per message with name, request number, result and milliseconds;
    // others none; switched off while running, no more lines.
    SimRegistration reg;
    auto rec = std::make_shared<Recorder>();
    auto on = std::make_shared<std::atomic<bool>>(true);
    auto lines = std::make_shared<std::vector<std::string>>();
    auto lines_mutex = std::make_shared<std::mutex>();
    conn::ConnectorSettings cs;
    cs.trace_enabled = [on](const std::wstring& exposure) { return exposure == L"Sim" && on->load(); };
    cs.trace = [lines, lines_mutex](const std::string& line) {
        std::lock_guard<std::mutex> lock(*lines_mutex);
        lines->push_back(line);
    };
    auto connector = conn::Connector::create(rec, lookup, cs);
    Client a{connector, rec, 1};
    Client b{connector, rec, 3};
    std::uint32_t ga = 0;
    std::uint32_t gb = 0;
    std::vector<std::uint32_t> ha;
    std::vector<std::uint32_t> hb;
    CHECK(open_with_items(a, L"Sim", {L"Writable.Int4"}, &ga, &ha));
    CHECK(open_with_items(b, L"SimRules", {L"Writable.Int4"}, &gb, &hb));
    if (ha.size() != 1 || hb.size() != 1) return;
    std::int32_t v = 0;
    CHECK(read_writable(a, ga, ha[0], &v));
    CHECK(read_writable(b, gb, hb[0], &v));
    auto snapshot = [lines, lines_mutex] {
        std::lock_guard<std::mutex> lock(*lines_mutex);
        return *lines;
    };
    auto count = [](const std::vector<std::string>& ls, const std::string& part) {
        std::size_t n = 0;
        for (const std::string& l : ls) n += l.find(part) != std::string::npos ? 1 : 0;
        return n;
    };
    std::vector<std::string> got = snapshot();
    for (const std::string& l : got) std::printf("    trace: %s\n", l.c_str());
    CHECK(count(got, "OPEN_ACK") == 1);
    CHECK(count(got, "READ_RESULT") == 1);
    CHECK(count(got, "result=0x00000000") >= 4);  // open, group, items, read
    CHECK(count(got, " ms=") >= 4);
    CHECK(count(got, "ch=1 ") == got.size());  // only the traced exposure's channel
    CHECK(count(got, "exposure=Sim ") == got.size());
    // Switched off while the session runs: no more lines.
    on->store(false);
    const std::size_t before = got.size();
    CHECK(read_writable(a, ga, ha[0], &v));
    CHECK(snapshot().size() == before);
    on->store(true);
    CHECK(read_writable(a, ga, ha[0], &v));
    CHECK(count(snapshot(), "READ_RESULT") == 2);
    connector->close_all();
}

TEST_CASE("connector.not_licensed_refused") {
    // LIC-003 (WP-5.1, ADR-0044 point 5): without the DA flag an OPEN is
    // answered TUNNEL_E_NOT_LICENSED and the real server is never started;
    // the exposure check comes first; with the flag the OPEN succeeds.
    SimRegistration reg;
    kill_sim_processes();
    auto rec = std::make_shared<Recorder>();
    auto da = std::make_shared<std::atomic<bool>>(false);
    auto asked = std::make_shared<std::string>();
    conn::ConnectorSettings cs;
    cs.licensed = [da, asked](const char* feature) {
        *asked = feature;
        return da->load();
    };
    auto connector = conn::Connector::create(rec, lookup, cs);
    Client c{connector, rec, 1};
    codec::Open open;
    open.exposure = L"Unknown";
    codec::OpenAck ack;
    CHECK(c.call(msg::kOpen, open, &ack));
    CHECK(ack.result == codec::TUNNEL_E_NOT_EXPOSED);  // not exposed comes before the licence
    Client c3{connector, rec, 3};
    open.exposure = L"Sim";
    CHECK(c3.call(msg::kOpen, open, &ack));
    Sleep(500);
    const int running = count_sim_processes();
    std::printf("    OPEN without DA: 0x%08X, flag asked: \"%s\", test server processes: %d\n", ack.result,
                asked->c_str(), running);
    CHECK(ack.result == codec::TUNNEL_E_NOT_LICENSED);
    CHECK_STR_EQ(*asked, "DA");
    CHECK(running == 0);
    da->store(true);
    Client c5{connector, rec, 5};
    CHECK(c5.call(msg::kOpen, open, &ack));
    std::printf("    OPEN with DA: 0x%08X\n", ack.result);
    CHECK(ack.result == 0);
    connector->close_all();
}
