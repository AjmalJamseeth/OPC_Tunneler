// WP-2.1: the DA connector (M-07) against the test simulation server, with a
// test transport in place of the link. Expected reactions of the server:
// tests/citations/da-2.05a.md, "Behaviour".
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "connector/connector.h"
#include "opc/opc_error.h"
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
    void respond(std::uint32_t ch, std::uint16_t type, std::uint32_t id,
                 const std::string& body) override {
        push(Out{ch, type, id, body});
    }
    void send(std::uint32_t ch, std::uint16_t type, const std::string& body) override {
        push(Out{ch, type, 0, body});
    }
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
        if (!rec->response(channel, id, &body)) return false;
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
