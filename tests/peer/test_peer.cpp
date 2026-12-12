// WP-1.8: scripted peer. A test node that speaks TLS and raw frames to a real
// listening link and checks its reaction to a misbehaving peer (Part 2, 5.5
// "Robustness"; NFR-004), plus a link-level fuzz over real TLS.
#include <winsock2.h>
#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../transport/transport_test_util.h"
#include "codec/compress.h"
#include "codec/frame.h"
#include "codec/messages.h"
#include "codec/wire.h"
#include "core/log.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/tls.h"

namespace link = spancom::link;
namespace transport = spancom::transport;
namespace sec = spancom::security;
namespace codec = spancom::codec;
using link::LinkState;
using link::TimerService;

namespace {

struct Env {
    transport::WinsockScope winsock;
    transport::IoService io;
    TimerService timers;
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

// The node under test: a listening link with a mux on top.
struct Server {
    std::shared_ptr<const sec::NodeIdentity> id = identity("server");
    std::shared_ptr<link::Mux> mux;
    std::shared_ptr<link::Link> link;
    std::atomic<int> ups{0};
    // Events in the order the layer above saw them: "up", "down", and
    // "msg:" plus the first byte of each message.
    std::mutex event_mutex;
    std::vector<std::string> events;

    link::LinkSettings::TestHooks hooks;
    std::uint32_t keepalive_ms = 0;  // 0: the default
    std::function<void(const std::string& payload)> on_payload;

    bool start(Env& env, const std::string& peer_fp) {
        link::Mux::Handlers mh;
        mh.on_link = [this](bool up) {
            if (up) {
                ++ups;
            }
            std::lock_guard<std::mutex> lock(event_mutex);
            events.push_back(up ? "up" : "down");
        };
        mh.on_message = [this](std::uint32_t, std::uint16_t, const std::string& payload) {
            {
                std::lock_guard<std::mutex> lock(event_mutex);
                events.push_back("msg:" + payload.substr(0, 1));
            }
            if (on_payload) {
                on_payload(payload);
            }
        };
        mux = link::Mux::create(env.timers, link::Mux::Settings(), mh);
        link::LinkSettings s;
        s.name = "server";
        s.node_id = "server";
        s.mode = spancom::config::LinkMode::listen;
        std::string why_allow;  // an empty allow-list admits nobody
        spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &s.allow, &why_allow);
        s.peer_check = transport::pin_fingerprint(peer_fp);
        s.handshake_timeout_ms = 3000;
        if (keepalive_ms != 0) {
            s.keepalive_ms = keepalive_ms;
            s.missed = 3;
        }
        s.test_hooks = hooks;
        link = link::Link::create(env.io, env.timers, id, s, mux->link_handlers());
        mux->attach(link, false);
        return link->start().ok();
    }
    void stop() {
        link->stop();
        mux->detach();
    }
};

// The scripted peer: TLS client plus hand-made frames.
struct RawPeer {
    std::shared_ptr<const sec::NodeIdentity> id;
    std::shared_ptr<transport::TlsContext> ctx;
    std::shared_ptr<transport::TlsSession> tls;
    std::shared_ptr<transport::Connection> conn;
    codec::FrameDecoder decoder;
    std::mutex m;
    std::vector<codec::Message> got;
    std::atomic<bool> established{false};
    std::atomic<bool> closed{false};
    std::uint32_t seq = 0;

    explicit RawPeer(std::shared_ptr<const sec::NodeIdentity> ident) : id(std::move(ident)) {}

    bool connect(transport::IoService& io, std::uint16_t port, const std::string& server_fp) {
        auto c = transport::TlsContext::create(transport::TlsRole::client, id);
        if (!c.ok()) {
            return false;
        }
        ctx = c.take();
        conn = spancom::test::dial(io, "127.0.0.1", port);
        if (!conn) {
            return false;
        }
        transport::TlsSession::Handlers h;
        h.on_established = [this](const transport::TlsInfo&) { established = true; };
        h.on_data = [this](const std::uint8_t* p, std::size_t n) {
            std::lock_guard<std::mutex> lock(m);
            decoder.feed(p, n, &got);
        };
        h.on_closed = [this](const spancom::Error&) { closed = true; };
        tls = transport::TlsSession::create(ctx, conn, transport::pin_fingerprint(server_fp), h);
        tls->begin();
        return spancom::test::wait_for([this] { return established.load() || closed.load(); },
                                       5000) &&
               established;
    }
    void raw(const std::string& bytes) { tls->send(bytes); }
    void frame(std::uint16_t type, std::uint32_t channel, const std::string& payload,
               std::uint16_t flags = 0, long long force_seq = -1) {
        codec::FrameHeader h;
        h.type = type;
        h.channel = channel;
        h.flags = flags;
        h.sequence = force_seq >= 0 ? static_cast<std::uint32_t>(force_seq) : seq++;
        tls->send(codec::encode_frame(h, payload));
    }
    void message(std::uint16_t type, std::uint32_t channel, const std::string& payload) {
        for (const std::string& f :
             codec::encode_message(type, channel, payload, &seq, 1024 * 1024)) {
            tls->send(f);
        }
    }
    std::uint64_t hello_clock = 0;  // 0: the current time
    void hello(std::uint64_t capabilities = 0) {
        codec::Hello h;
        h.versions = {1};
        h.node_id = "peer";
        h.build = "scripted peer";
        h.capabilities = capabilities;
        h.clock_utc = hello_clock != 0 ? hello_clock : spancom::current_time_utc();
        message(codec::msg::kHello, 0, codec::encode(h));
    }
    bool wait_type(std::uint16_t type, codec::Message* out, unsigned ms = 5000) {
        return spancom::test::wait_for(
            [&] {
                std::lock_guard<std::mutex> lock(m);
                for (const codec::Message& x : got) {
                    if (x.type == type) {
                        if (out != nullptr) {
                            *out = x;
                        }
                        return true;
                    }
                }
                return false;
            },
            ms);
    }
    // Completes the HELLO exchange: the link is up afterwards.
    bool handshake() {
        hello();
        if (!wait_type(codec::msg::kHello, nullptr) || !wait_type(codec::msg::kHelloAck, nullptr)) {
            return false;
        }
        codec::HelloAck ack;
        ack.version = 1;
        message(codec::msg::kHelloAck, 0, codec::encode(ack));
        return true;
    }
    // The check named in the link's ERROR message.
    std::string error_check() {
        codec::Message e;
        if (!wait_type(codec::msg::kError, &e)) {
            return "(no ERROR received)";
        }
        codec::ErrorMessage em;
        codec::CodecError ce;
        if (!codec::decode(e.payload, &em, &ce)) {
            return "(ERROR not readable)";
        }
        std::printf("    link answered: ERROR %s: %s\n", em.check.c_str(), em.text.c_str());
        return em.check;
    }
    void close() {
        if (tls) {
            tls->abort();
            spancom::test::wait_for([this] { return closed.load(); }, 3000);
        }
    }
};

// One misbehaviour: connect, act, expect the named check, and see the
// connection closed by the link.
void expect(const char* check, const std::function<void(RawPeer&)>& act) {
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer peer(peer_id);
    const bool connected = peer.connect(env.io, server.link->listen_port(), server.id->fingerprint());
    CHECK(connected);
    if (!connected) {
        // Fails here, cleanly: without a connection the action would use a
        // session that does not exist (seen once when the computer had run
        // out of local ports, WP-4.5). Expected results are unchanged.
        server.stop();
        return;
    }
    act(peer);
    CHECK_STR_EQ(peer.error_check(), check);
    CHECK(spancom::test::wait_for([&] { return peer.closed.load(); }, 5000));
    peer.close();
    server.stop();
}

std::string u32(std::uint32_t v) {
    codec::Writer w;
    w.u32(v);
    return w.take();
}

}  // namespace

TEST_CASE("peer.conformance_oversized_frame") {
    expect("limit.frame_payload", [](RawPeer& p) {
        codec::FrameHeader h;
        h.payload_length = 2u * 1024u * 1024u;
        std::string header = codec::encode_frame(h, std::string());
        header[0] = 0;
        header[1] = 0;
        header[2] = 0x20;  // 2 MiB announced, nothing sent
        header[3] = 0;
        p.raw(header);
    });
}

TEST_CASE("peer.conformance_bad_sequence") {
    expect("format.sequence",
           [](RawPeer& p) { p.frame(codec::msg::kKeepalive, 0, std::string(8, '\0'), 0, 5); });
}

TEST_CASE("peer.conformance_unknown_flags") {
    expect("format.flags",
           [](RawPeer& p) { p.frame(codec::msg::kKeepalive, 0, std::string(8, '\0'), 0x0004); });
}

TEST_CASE("peer.conformance_compressed_without_agreement") {
    expect("format.compression", [](RawPeer& p) {
        p.frame(codec::msg::kHello, 0, codec::compress(std::string(64, 'h')),
                codec::kFlagCompressed);
    });
}

TEST_CASE("peer.conformance_message_before_hello") {
    expect("state.unexpected", [](RawPeer& p) { p.frame(codec::msg::kDataChange, 3, "early"); });
}

TEST_CASE("peer.conformance_second_hello") {
    expect("state.duplicate", [](RawPeer& p) {
        p.hello();
        p.wait_type(codec::msg::kHelloAck, nullptr);
        p.hello();
    });
}

TEST_CASE("peer.conformance_unknown_type_after_up") {
    expect("format.type", [](RawPeer& p) {
        CHECK(p.handshake());
        Sleep(100);
        p.message(0x7777, 3, "?");
    });
}

TEST_CASE("peer.conformance_truncated_hello") {
    expect("format.truncated", [](RawPeer& p) {
        codec::Hello h;
        h.versions = {1};
        h.node_id = "peer";
        p.frame(codec::msg::kHello, 0, codec::encode(h).substr(0, 5));
    });
}

TEST_CASE("peer.conformance_credit_exceeded") {
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer peer(peer_id);
    const bool connected = peer.connect(env.io, server.link->listen_port(), server.id->fingerprint());
    CHECK(connected);
    if (!connected) {  // fails cleanly (see expect)
        server.stop();
        return;
    }
    CHECK(peer.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    server.mux->set_consuming(3, false);  // nothing consumed: no credit comes back
    peer.message(codec::msg::kDataChange, 3, std::string(200 * 1024, 'a'));  // within 256 KiB
    peer.message(codec::msg::kDataChange, 3, std::string(200 * 1024, 'b'));  // beyond
    CHECK_STR_EQ(peer.error_check(), "credit.exceeded");
    CHECK(spancom::test::wait_for([&] { return peer.closed.load(); }, 5000));
    peer.close();
    server.stop();
}

TEST_CASE("peer.conformance_unknown_response") {
    expect("state.unknown_request", [](RawPeer& p) {
        CHECK(p.handshake());
        Sleep(100);
        p.message(codec::msg::kWriteResult, 3, u32(4242) + "x");
    });
}

TEST_CASE("peer.recovers_after_misbehaviour") {
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    const std::uint16_t port = server.link->listen_port();
    for (int round = 0; round < 3; ++round) {
        RawPeer bad(peer_id);
        CHECK(bad.connect(env.io, port, server.id->fingerprint()));
        bad.frame(codec::msg::kKeepalive, 0, std::string(8, '\0'), 0, 99);  // broken sequence
        CHECK_STR_EQ(bad.error_check(), "format.sequence");
        bad.close();
    }
    // A well-behaved peer is still served.
    RawPeer good(peer_id);
    CHECK(good.connect(env.io, port, server.id->fingerprint()));
    CHECK(good.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    CHECK(server.link->status().state == LinkState::up);
    good.close();
    server.stop();
}

TEST_CASE("peer.fuzz_frames_over_tls") {
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    const std::uint16_t port = server.link->listen_port();
    std::mt19937 rng(static_cast<unsigned>(GetTickCount64()));
    // Valid frames to start from.
    std::vector<std::pair<std::uint16_t, std::string>> seeds = {
        {codec::msg::kKeepalive, std::string(8, '\x01')},
        {codec::msg::kCredit, u32(65536)},
        {codec::msg::kDataChange, std::string(300, 'd')},
        {codec::msg::kWrite, u32(7) + std::string(20, 'w')},
        {codec::msg::kWriteResult, u32(9)},
        {static_cast<std::uint16_t>(0x7777), "?"},
    };
    auto memory = []() {
        PROCESS_MEMORY_COUNTERS pmc = {};
        pmc.cb = sizeof pmc;
        GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
        return static_cast<long long>(pmc.PagefileUsage);
    };
    const std::uint64_t start = TimerService::now_ms();
    const std::uint64_t end = start + 20000;
    long long baseline = 0;
    long long highest = 0;
    int connections = 0;
    while (TimerService::now_ms() < end) {
        RawPeer p(peer_id);
        if (!p.connect(env.io, port, server.id->fingerprint())) {
            continue;
        }
        ++connections;
        if (rng() % 2 == 0) {
            p.handshake();
        }
        const int n = 1 + static_cast<int>(rng() % 5);
        for (int i = 0; i < n && !p.closed; ++i) {
            const auto& s = seeds[rng() % seeds.size()];
            std::uint32_t seq = p.seq;
            std::string bytes;
            for (const std::string& f : codec::encode_message(s.first, 3, s.second, &seq, 1024)) {
                bytes += f;
            }
            p.seq = seq;
            // A few mutations of the raw frame bytes.
            const int muts = static_cast<int>(rng() % 4);
            for (int k = 0; k < muts && !bytes.empty(); ++k) {
                bytes[rng() % bytes.size()] = static_cast<char>(rng());
            }
            p.raw(bytes);
        }
        spancom::test::wait_for([&] { return p.closed.load(); }, 100);
        p.close();
        if (TimerService::now_ms() > start + 5000) {  // after a warm-up
            const long long m = memory();
            if (baseline == 0) {
                baseline = m;
            }
            highest = m > highest ? m : highest;
        }
    }
    const long long grown_kib = (highest - baseline) / 1024;
    std::printf("    %d connections with mutated frames; memory growth after warm-up %lld KiB\n",
                connections, grown_kib);
    CHECK(connections > 50);
    CHECK(grown_kib < 16 * 1024);
    // Still serving a well-behaved peer.
    RawPeer good(peer_id);
    CHECK(good.connect(env.io, port, server.id->fingerprint()));
    CHECK(good.handshake());
    CHECK(spancom::test::wait_for([&] { return server.link->status().state == LinkState::up; }));
    good.close();
    server.stop();
}

TEST_CASE("peer.r02_silent_peer_is_released") {
    // Review finding R-02: after the link closed a connection with ERROR, it
    // waited for the peer's own close without a time limit. A peer that
    // neither reads nor closes kept the connection (socket, buffers, TLS
    // state) alive for good.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    CHECK(spancom::test::wait_for([&] { return env.io.outstanding() > 0; }));
    const int baseline = env.io.outstanding();  // the listener's accepts
    RawPeer peer(peer_id);
    const bool connected = peer.connect(env.io, server.link->listen_port(), server.id->fingerprint());
    CHECK(connected);
    if (!connected) {  // fails cleanly (see expect)
        server.stop();
        return;
    }
    peer.conn->set_reading(false);  // from now on the peer neither reads nor closes
    peer.frame(codec::msg::kKeepalive, 0, std::string(8, '\0'), 0, 5);  // bad sequence
    const unsigned long long t0 = GetTickCount64();
    CHECK(spancom::test::wait_for([&] { return env.io.outstanding() <= baseline; }, 5000));
    const unsigned long long took = GetTickCount64() - t0;
    std::printf("    released after %llu ms (outstanding %d, baseline %d)\n", took,
                env.io.outstanding(), baseline);
    CHECK(took < 4000);
    peer.close();
    server.stop();
}

TEST_CASE("peer.r03_replacement_keeps_order") {
    // Review finding R-03: when the peer reconnected while its old connection
    // was still sending, a message from the old connection could reach the
    // layer above after "down", and "down" for the old connection could be
    // reported after "up" for the new one. Stress: the old connection sends
    // without pause while the new one comes up.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    int violations = 0;
    int rounds_up = 0;
    const int kRounds = 25;
    for (int round = 0; round < kRounds; ++round) {
        {
            std::lock_guard<std::mutex> lock(server.event_mutex);
            server.events.clear();
        }
        RawPeer a(peer_id);
        if (!a.connect(env.io, server.link->listen_port(), server.id->fingerprint()) ||
            !a.handshake()) {
            continue;
        }
        const int ups_before = server.ups.load();
        std::atomic<bool> stop_spam(false);
        std::thread spam([&] {
            int n = 0;
            while (!stop_spam.load() && !a.closed.load()) {
                a.message(codec::msg::kDataChange, 1, "A");
                if (++n % 32 == 0) {
                    Sleep(1);
                }
            }
        });
        Sleep(20);
        RawPeer b(peer_id);
        const bool b_up = b.connect(env.io, server.link->listen_port(),
                                    server.id->fingerprint()) &&
                          b.handshake() &&
                          spancom::test::wait_for(
                              [&] { return server.ups.load() > ups_before; }, 3000);
        Sleep(50);
        stop_spam = true;
        spam.join();
        Sleep(50);
        if (b_up) {
            ++rounds_up;
            std::lock_guard<std::mutex> lock(server.event_mutex);
            bool seen_down = false;
            std::string last_state;
            for (const std::string& e : server.events) {
                if (e == "down") {
                    seen_down = true;
                }
                if (e == "up" || e == "down") {
                    last_state = e;
                }
                if (seen_down && e == "msg:A") {
                    ++violations;  // a message from the old connection after "down"
                }
            }
            if (last_state != "up") {
                ++violations;  // the layer above believes the link is down
            }
            if (server.link->status().state != LinkState::up) {
                ++violations;
            }
        }
        a.close();
        b.close();
        spancom::test::wait_for(
            [&] { return server.link->status().state != LinkState::up; }, 3000);
    }
    char line[128];
    std::snprintf(line, sizeof line, "    %d of %d rounds replaced the connection; %d violations",
                  rounds_up, kRounds, violations);
    std::puts(line);
    CHECK(rounds_up >= kRounds / 2);
    CHECK(violations == 0);
    server.stop();
}

namespace {

// Events after the first "down" of a round, and the last state reported.
struct Order {
    int messages_after_down = 0;
    std::string last_state;
};

Order order_of(Server& server, const std::string& tag) {
    Order o;
    bool seen_down = false;
    std::lock_guard<std::mutex> lock(server.event_mutex);
    for (const std::string& e : server.events) {
        if (e == "down") {
            seen_down = true;
        }
        if (e == "up" || e == "down") {
            o.last_state = e;
        }
        if (seen_down && e == "msg:" + tag) {
            ++o.messages_after_down;
        }
    }
    return o;
}

}  // namespace

TEST_CASE("peer.r03_no_message_from_replaced_connection") {
    // Review finding R-03 (3): a message from a connection that has just been
    // replaced must not reach the layer above. The hook holds the old
    // connection's message until the new connection has been reported up.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    std::atomic<bool> armed(false);
    server.hooks.before_deliver = [&](const codec::Message& m) {
        if (m.payload == "A" && armed.exchange(false)) {
            spancom::test::wait_for([&] { return server.ups.load() >= 2; }, 3000);
            Sleep(50);
        }
    };
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer a(peer_id);
    CHECK(a.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(a.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    armed = true;
    a.message(codec::msg::kDataChange, 1, "A");
    RawPeer b(peer_id);
    CHECK(b.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(b.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() >= 2; }));
    Sleep(300);
    const Order o = order_of(server, "A");
    CHECK(o.messages_after_down == 0);
    CHECK_STR_EQ(o.last_state, "up");
    CHECK(server.link->status().state == LinkState::up);
    a.close();
    b.close();
    server.stop();
}

TEST_CASE("peer.r03_old_loss_not_reported_after_new_up") {
    // Review finding R-03 (1): the old connection fails, and before its loss
    // is reported the peer's new connection comes up. The layer above must
    // end with "up", not with the old connection's "down".
    Env env;
    auto peer_id = identity("peer");
    Server server;
    std::atomic<bool> armed(false);
    server.hooks.before_lost = [&] {
        if (armed.exchange(false)) {
            spancom::test::wait_for([&] { return server.ups.load() >= 2; }, 3000);
            Sleep(50);
        }
    };
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer a(peer_id);
    CHECK(a.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(a.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    armed = true;
    a.frame(codec::msg::kKeepalive, 0, std::string(8, 'k'), 0, 99);  // bad sequence
    RawPeer b(peer_id);
    CHECK(b.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(b.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() >= 2; }));
    Sleep(300);
    const Order o = order_of(server, "A");
    CHECK_STR_EQ(o.last_state, "up");
    CHECK(server.link->status().state == LinkState::up);
    a.close();
    b.close();
    server.stop();
}

TEST_CASE("peer.r05_stop_from_a_handler") {
    // Review finding R-05: stop() is allowed from inside a handler, but it
    // waited for the timer thread while holding the callback lock, and the
    // timer thread was itself waiting for that lock to report the loss.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    server.keepalive_ms = 250;  // the silent peer is declared lost after ~750 ms
    std::atomic<bool> timer_reporting(false);
    std::atomic<bool> stop_returned(false);
    std::atomic<unsigned long long> stop_ms(0);
    server.hooks.before_lost = [&] {
        timer_reporting = true;  // on the timer thread, about to report the loss
        Sleep(100);
    };
    server.on_payload = [&](const std::string& payload) {
        if (payload != "S") {
            return;
        }
        // Inside the handler (callback lock held): wait until the timer thread
        // is blocked on that lock, then stop the link.
        spancom::test::wait_for([&] { return timer_reporting.load(); }, 5000);
        Sleep(300);
        const unsigned long long t0 = GetTickCount64();
        server.link->stop();
        stop_ms = GetTickCount64() - t0;
        stop_returned = true;
    };
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer a(peer_id);
    CHECK(a.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(a.handshake());
    a.message(codec::msg::kDataChange, 1, "S");  // then silent: no keep-alives
    const bool returned = spancom::test::wait_for([&] { return stop_returned.load(); }, 8000);
    CHECK(timer_reporting.load());
    CHECK(returned);
    if (!returned) {
        // Deadlocked threads cannot be joined: report and end the process.
        std::puts("  stop() did not return: deadlock");
        std::fflush(stdout);
        std::_Exit(1);
    }
    char line[96];
    std::snprintf(line, sizeof line, "    stop() from the handler returned after %llu ms",
                  stop_ms.load());
    std::puts(line);
    CHECK(stop_ms.load() < 2000);
    a.close();
    server.stop();
}

TEST_CASE("peer.r08_idle_connections_do_not_lock_out") {
    // Review finding R-08: eight connections that never start TLS filled the
    // handshake table, and the real peer's connection was the one refused.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    std::vector<SOCKET> idle;
    for (int i = 0; i < 10; ++i) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(server.link->listen_port());
        if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
            idle.push_back(s);
        } else {
            closesocket(s);
        }
    }
    CHECK(idle.size() == 10);
    Sleep(300);  // all accepted and waiting for TLS
    RawPeer a(peer_id);
    CHECK(a.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(a.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    for (SOCKET s : idle) {
        closesocket(s);
    }
    a.close();
    server.stop();
}

TEST_CASE("peer.r11_channel_checks") {
    // Review finding R-11: the channel layer created an entry for any channel
    // number the peer used, without a limit or an ownership check.
    // A channel of the listening side's parity that it never opened:
    expect("state.unknown_channel", [](RawPeer& p) {
        p.handshake();
        p.message(codec::msg::kDataChange, 2, "x");
    });
    // More channels than the limit (4 096): one message on each.
    expect("limit.channels", [](RawPeer& p) {
        p.handshake();
        for (std::uint32_t ch = 1; ch < 2 * 5000; ch += 2) {
            p.message(codec::msg::kDataChange, ch, "x");
        }
    });
}

TEST_CASE("peer.r14_extreme_hello_clock") {
    // Review finding R-14: the clock offset subtracted a peer-chosen 64-bit
    // value as a signed number, which can overflow. A clock at the far end
    // of the range must give a large positive offset, capped at ten years.
    Env env;
    auto peer_id = identity("peer");
    Server server;
    CHECK(server.start(env, peer_id->fingerprint()));
    RawPeer a(peer_id);
    a.hello_clock = 0xFFFFFFFFFFFFFFFFull;
    CHECK(a.connect(env.io, server.link->listen_port(), server.id->fingerprint()));
    CHECK(a.handshake());
    CHECK(spancom::test::wait_for([&] { return server.ups.load() == 1; }));
    const long long offset = static_cast<long long>(server.link->status().clock_offset_ms);
    std::printf("    clock offset reported: %lld ms\n", offset);
    CHECK(offset == 10LL * 36525LL * 24LL * 3600LL * 1000LL / 100LL);
    a.close();
    server.stop();
}
