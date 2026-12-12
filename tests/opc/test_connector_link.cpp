// WP-2.1 acceptance (Part 3, 3.3): "Reads, writes and subscriptions against
// [the] simulation server[s] from a scripted peer." The connector sits behind
// a real link (TLS, frames, channels); the scripted peer is a dialing link
// whose channel layer sends the session messages, as the facade will.
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <future>
#include <mutex>
#include <string>
#include <vector>

#include "codec/messages.h"
#include "codec/session.h"
#include "codec/tunnel_errors.h"
#include "connector/connector.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "opc/opc_error.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/io_service.h"
#include "transport/tls.h"

namespace codec = spancom::codec;
namespace msg = spancom::codec::msg;
namespace conn = spancom::connector;
namespace link = spancom::link;
namespace transport = spancom::transport;
namespace sec = spancom::security;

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

struct Env {
    transport::WinsockScope winsock;
    transport::IoService io;
    link::TimerService timers;
    Env() {
        io.start(4);
        timers.start();
    }
    ~Env() {
        timers.stop();
        io.stop();
    }
};

std::shared_ptr<const sec::NodeIdentity> identity(const char* name) {
    auto r = sec::NodeIdentity::create(name);
    return r.ok() ? r.take() : nullptr;
}

link::LinkSettings settings(const char* name, spancom::config::LinkMode mode) {
    link::LinkSettings s;
    s.name = name;
    s.node_id = name;
    s.mode = mode;
    s.keepalive_ms = 500;
    std::string why;
    spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &s.allow, &why);
    return s;
}

// Messages the scripted peer receives.
struct Inbox {
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::pair<std::uint16_t, std::string>> got;
    void push(std::uint16_t type, const std::string& p) {
        {
            std::lock_guard<std::mutex> lock(m);
            got.push_back(std::make_pair(type, p));
        }
        cv.notify_all();
    }
    template <typename T>
    bool wait(std::uint16_t type, T* out, const std::function<bool(const T&)>& pred,
              unsigned ms = 10000) {
        std::unique_lock<std::mutex> lock(m);
        return cv.wait_for(lock, std::chrono::milliseconds(ms), [&] {
            for (const auto& g : got) {
                T x;
                codec::CodecError e;
                if (g.first == type && codec::decode(g.second, &x, &e) && pred(x)) {
                    *out = x;
                    return true;
                }
            }
            return false;
        });
    }
};

// One request through the scripted peer's channel layer; waits for the
// response and decodes it.
template <typename Req, typename Resp>
bool call(link::Mux& mux, std::uint32_t ch, std::uint16_t type, const Req& req, Resp* resp) {
    std::promise<std::pair<std::uint32_t, std::string>> p;
    std::future<std::pair<std::uint32_t, std::string>> f = p.get_future();
    auto shared = std::make_shared<std::promise<std::pair<std::uint32_t, std::string>>>(std::move(p));
    // ADR-0035: an OPEN may have to wait for Windows to start the test
    // server, allowed the product's call time-out (30 s); other requests 10 s.
    const unsigned wait_ms = type == msg::kOpen ? 30000u : 10000u;
    mux.request(ch, type, codec::encode(req), [shared](std::uint32_t result, const std::string& body) {
        shared->set_value(std::make_pair(result, body));
    }, wait_ms);
    if (f.wait_for(std::chrono::milliseconds(wait_ms + 2000u)) != std::future_status::ready) return false;
    const auto r = f.get();
    if (r.first != 0) {
        std::printf("    request 0x%04X failed with tunnel code 0x%08X\n", type, r.first);
        return false;
    }
    codec::CodecError e;
    return codec::decode(r.second, resp, &e);
}

codec::Value int_value(std::int32_t v) {
    codec::Value x;
    x.vt = codec::kVtI4;
    x.bits = static_cast<std::uint32_t>(v);
    return x;
}

}  // namespace

TEST_CASE("connector.acceptance_over_link") {
    CHECK(run_sim(L"-regserver") == 0);
    {
        Env env;
        auto server_id = identity("server-node");
        auto client_id = identity("client-node");

        // Server side: the link's channel layer feeds the connector.
        auto holder = std::make_shared<std::weak_ptr<conn::Connector>>();
        link::Mux::Handlers sh;
        sh.on_request = [holder](std::uint32_t ch, std::uint16_t t, std::uint32_t id,
                                 const std::string& b) {
            if (auto c = holder->lock()) c->on_request(ch, t, id, b);
        };
        sh.on_message = [holder](std::uint32_t ch, std::uint16_t t, const std::string& p) {
            if (auto c = holder->lock()) c->on_message(ch, t, p);
        };
        sh.on_link = [holder](bool up) {
            if (auto c = holder->lock()) c->on_link(up);
        };
        auto server_mux = link::Mux::create(env.timers, link::Mux::Settings(), sh);
        auto connector = conn::Connector::create(
            std::make_shared<conn::MuxTransport>(server_mux),
            [](const std::wstring& name, conn::Exposure* out) {
                if (name != L"Plant.Sim") return false;
                out->prog_id = L"SpanCOM.TestSim.1";
                out->read_only = false;
                return true;
            });
        *holder = connector;
        link::LinkSettings ls = settings("server", spancom::config::LinkMode::listen);
        ls.peer_check = transport::pin_fingerprint(client_id->fingerprint());
        auto server_link = link::Link::create(env.io, env.timers, server_id, ls,
                                              server_mux->link_handlers());
        server_mux->attach(server_link, false);
        CHECK(server_link->start().ok());

        // Client side: the scripted peer.
        Inbox inbox;
        std::atomic<bool> up(false);
        link::Mux::Handlers ch;
        ch.on_message = [&inbox](std::uint32_t, std::uint16_t t, const std::string& p) {
            inbox.push(t, p);
        };
        ch.on_link = [&up](bool u) { up = u; };
        auto client_mux = link::Mux::create(env.timers, link::Mux::Settings(), ch);
        link::LinkSettings ds = settings("client", spancom::config::LinkMode::dial);
        ds.address = "127.0.0.1";
        ds.port = server_link->listen_port();
        ds.peer_check = transport::pin_fingerprint(server_id->fingerprint());
        auto client_link = link::Link::create(env.io, env.timers, client_id, ds,
                                              client_mux->link_handlers());
        client_mux->attach(client_link, true);
        CHECK(client_link->start().ok());
        const ULONGLONG t_end = GetTickCount64() + 10000;
        while (!up && GetTickCount64() < t_end) Sleep(20);
        CHECK(up.load());

        // Session: OPEN, ADD_GROUP, ADD_ITEMS.
        const std::uint32_t chn = client_mux->open_channel();
        codec::Open open;
        open.exposure = L"Plant.Sim";
        open.client_name = L"scripted peer";
        codec::OpenAck ack;
        CHECK(call(*client_mux, chn, msg::kOpen, open, &ack));
        std::printf("    OPEN_ACK: result 0x%08X, server state %u, vendor \"%ls\"\n", ack.result,
                    ack.status.state, ack.status.vendor_info.c_str());
        CHECK(ack.result == 0 && ack.status.state == 1);
        codec::AddGroup ag;
        ag.name = L"acceptance";
        ag.update_rate = 100;
        ag.client_group = 500;
        codec::AddGroupResult agr;
        CHECK(call(*client_mux, chn, msg::kAddGroup, ag, &agr));
        codec::AddItems ai;
        ai.server_group = agr.server_group;
        const wchar_t* ids[] = {L"Ramp.Int4", L"Writable.Int4", L"Static.String"};
        for (std::uint32_t i = 0; i < 3; ++i) {
            codec::ItemDef d;
            d.item_id = ids[i];
            d.client = 900 + i;
            ai.items.push_back(d);
        }
        codec::AddItemsResult air;
        CHECK(call(*client_mux, chn, msg::kAddItems, ai, &air));
        CHECK(air.result == 0 && air.items.size() == 3);
        if (air.items.size() != 3) {
            connector->close_all();
            return;
        }

        // Write, then read back.
        codec::Write w;
        w.server_group = agr.server_group;
        w.handles = {air.items[1].server};
        w.values = {int_value(4711)};
        codec::ItemErrors we;
        CHECK(call(*client_mux, chn, msg::kWrite, w, &we));
        CHECK(we.result == 0);
        codec::Read r;
        r.server_group = agr.server_group;
        r.source = 2;
        r.handles = {air.items[1].server, air.items[2].server};
        codec::ReadResult rr;
        CHECK(call(*client_mux, chn, msg::kRead, r, &rr));
        CHECK(rr.items.size() == 2);
        if (rr.items.size() == 2) {
            std::printf("    READ over the link: Writable.Int4 = %d, Static.String = \"%ls\"\n",
                        static_cast<std::int32_t>(rr.items[0].value.bits),
                        rr.items[1].value.str.c_str());
            CHECK(static_cast<std::int32_t>(rr.items[0].value.bits) == 4711);
            CHECK(rr.items[1].value.str == L"hello");
        }

        // Subscription: DATA_CHANGE over the link, the ramp changing.
        codec::ItemValues first;
        codec::ItemValues later;
        CHECK(inbox.wait<codec::ItemValues>(msg::kDataChange, &first, [](const codec::ItemValues& m) {
            return m.transaction == 0 && m.client_group == 500 && !m.items.empty();
        }));
        const std::int32_t ramp0 = first.items.empty() ? 0 : static_cast<std::int32_t>(first.items[0].value.bits);
        CHECK(inbox.wait<codec::ItemValues>(msg::kDataChange, &later, [ramp0](const codec::ItemValues& m) {
            return m.transaction == 0 && m.items.size() == 1 && m.items[0].client == 900 &&
                   static_cast<std::int32_t>(m.items[0].value.bits) > ramp0 + 2;
        }));
        std::printf("    DATA_CHANGE over the link: first %u item(s); ramp %d -> %d\n",
                    static_cast<unsigned>(first.items.size()), ramp0,
                    later.items.empty() ? 0 : static_cast<std::int32_t>(later.items[0].value.bits));

        codec::CloseSession cs;
        client_mux->send(chn, msg::kCloseSession, codec::encode(cs));
        const ULONGLONG t_close = GetTickCount64() + 5000;
        while (connector->session_count() != 0 && GetTickCount64() < t_close) Sleep(20);
        CHECK(connector->session_count() == 0);
        client_link->stop();
        server_link->stop();
        client_mux->detach();
        server_mux->detach();
        connector->close_all();
    }
    run_sim(L"-unregserver");
}
