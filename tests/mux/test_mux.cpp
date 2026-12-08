// WP-1.7: channels, requests, credit, merge rule, bounded queues,
// compression; TC-109, TC-110 (read under ADR-0014), TC-113.
#include "../link/fault_relay.h"

#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "codec/messages.h"
#include "codec/tunnel_errors.h"
#include "codec/wire.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace link = spancom::link;
namespace transport = spancom::transport;
namespace sec = spancom::security;
namespace codec = spancom::codec;
using link::LinkState;
using link::TimerService;

namespace {

bool wait_for(const std::function<bool()>& pred, unsigned ms = 10000) {
    const std::uint64_t end = TimerService::now_ms() + ms;
    while (!pred()) {
        if (TimerService::now_ms() > end) {
            return pred();
        }
        Sleep(2);
    }
    return true;
}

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

// One side: identity, mux, link, and what arrived.
struct Side {
    std::shared_ptr<const sec::NodeIdentity> id;
    std::shared_ptr<link::Mux> mux;
    std::shared_ptr<link::Link> link;
    std::mutex m;
    std::vector<codec::Message> messages;  // non-request messages
    std::atomic<int> ups{0};
    std::atomic<int> downs{0};
    std::function<void(std::uint32_t, std::uint16_t, std::uint32_t, const std::string&)>
        request_handler;

    explicit Side(const char* name) {
        auto r = sec::NodeIdentity::create(name);
        id = r.ok() ? r.take() : nullptr;
    }

    void make_mux(TimerService& timers, link::Mux::Settings s = link::Mux::Settings()) {
        link::Mux::Handlers h;
        h.on_request = [this](std::uint32_t ch, std::uint16_t type, std::uint32_t rid,
                              const std::string& body) {
            if (request_handler) {
                request_handler(ch, type, rid, body);
            }
        };
        h.on_message = [this](std::uint32_t ch, std::uint16_t type, const std::string& p) {
            std::lock_guard<std::mutex> lock(m);
            codec::Message msg;
            msg.channel = ch;
            msg.type = type;
            msg.payload = p;
            messages.push_back(msg);
        };
        h.on_link = [this](bool up) {
            if (up) {
                ++ups;
            } else {
                ++downs;
            }
        };
        mux = link::Mux::create(timers, s, h);
    }
    std::size_t message_count() {
        std::lock_guard<std::mutex> lock(m);
        return messages.size();
    }
};

// A listening and a dialing side, through a relay when asked.
struct Pair {
    Side server{"server"};
    Side client{"client"};
    std::unique_ptr<spancom::test::FaultRelay> relay;

    bool start(Env& env, bool use_relay, bool compression_server = true,
               bool compression_client = true, link::Mux::Settings ms = link::Mux::Settings()) {
        server.make_mux(env.timers, ms);
        client.make_mux(env.timers, ms);
        link::LinkSettings ls;
        ls.name = "server";
        ls.node_id = "server";
        ls.mode = spancom::config::LinkMode::listen;
        std::string why_allow;  // an empty allow-list admits nobody
        spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &ls.allow, &why_allow);
        ls.peer_check = transport::pin_fingerprint(client.id->fingerprint());
        ls.capabilities = compression_server ? link::kCapabilityCompression : 0;
        ls.keepalive_ms = 250;
        server.link = link::Link::create(env.io, env.timers, server.id, ls,
                                         server.mux->link_handlers());
        server.mux->attach(server.link, false);
        if (!server.link->start().ok()) {
            return false;
        }
        std::uint16_t port = server.link->listen_port();
        if (use_relay) {
            relay.reset(new spancom::test::FaultRelay(port));
            port = relay->port();
        }
        link::LinkSettings ds;
        ds.name = "client";
        ds.node_id = "client";
        ds.mode = spancom::config::LinkMode::dial;
        ds.address = "127.0.0.1";
        ds.port = port;
        ds.peer_check = transport::pin_fingerprint(server.id->fingerprint());
        ds.capabilities = compression_client ? link::kCapabilityCompression : 0;
        ds.keepalive_ms = 250;
        ds.reconnect_first_ms = 20;
        ds.reconnect_max_ms = 100;
        client.link = link::Link::create(env.io, env.timers, client.id, ds,
                                         client.mux->link_handlers());
        client.mux->attach(client.link, true);
        return client.link->start().ok();
    }
    bool up() {
        return wait_for([this] { return server.ups >= 1 && client.ups >= 1; });
    }
    void stop() {
        if (client.link) client.link->stop();
        if (server.link) server.link->stop();
        if (relay) relay->stop();
        client.mux->detach();
        server.mux->detach();
    }
};

std::string u64_body(std::uint64_t v) {
    codec::Writer w;
    w.u64(v);
    return w.take();
}

std::uint64_t read_u64(const std::string& s) {
    codec::Reader r(s.data(), s.size(), codec::Limits());
    std::uint64_t v = 0;
    r.u64(&v);
    return v;
}

}  // namespace

TEST_CASE("mux.channels_independent") {
    Env env;
    Pair p;
    CHECK(p.start(env, false));
    CHECK(p.up());
    const std::uint32_t a = p.client.mux->open_channel();
    const std::uint32_t b = p.client.mux->open_channel();
    CHECK(a % 2 == 1 && b % 2 == 1 && a != b);  // the dialing side opens odd ids
    CHECK(p.server.mux->open_channel() % 2 == 0);
    // The server stops reading channel a; a large flow on a must not block b.
    p.server.mux->set_consuming(a, false);
    const std::string chunk(64 * 1024, 'x');
    int accepted = 0;
    for (int i = 0; i < 12; ++i) {  // 768 KiB: more than the 256 KiB window
        if (p.client.mux->send(a, codec::msg::kDataChange, chunk).ok()) {
            ++accepted;
        }
    }
    CHECK(accepted == 12);  // within the 1 MiB queue
    CHECK(wait_for([&] { return p.client.mux->queued_bytes(a) > 0; }, 2000));
    CHECK(p.client.mux->send(b, codec::msg::kDataChange, "on b").ok());
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> lock(p.server.m);
        for (const codec::Message& m : p.server.messages) {
            if (m.channel == b) return true;
        }
        return false;
    }));
    std::printf("    channel a waiting: %u bytes queued at the sender\n",
                static_cast<unsigned>(p.client.mux->queued_bytes(a)));
    // Resume: everything on a arrives.
    p.server.mux->set_consuming(a, true);
    CHECK(wait_for([&] { return p.server.message_count() >= 13; }));
    CHECK(p.client.mux->queued_bytes(a) == 0);
    p.stop();
}

TEST_CASE("mux.request_response_and_timeout") {
    Env env;
    Pair p;
    CHECK(p.start(env, false));
    CHECK(p.up());
    std::shared_ptr<link::Mux> server_mux = p.server.mux;
    p.server.request_handler = [server_mux, &env](std::uint32_t ch, std::uint16_t type,
                                                  std::uint32_t rid, const std::string& body) {
        const std::uint64_t v = read_u64(body);
        if (v == 999) {
            // Answer late, after the client's time-out.
            env.timers.schedule(600, [server_mux, ch, rid]() {
                server_mux->respond(ch, codec::msg::kWriteResult, rid, u64_body(999));
            });
            return;
        }
        server_mux->respond(ch, type == codec::msg::kWrite ? codec::msg::kWriteResult
                                                           : codec::msg::kReadResult,
                            rid, u64_body(v * 2));
    };
    const std::uint32_t ch = p.client.mux->open_channel();
    std::atomic<int> done(0);
    std::atomic<std::uint32_t> result(1);
    std::string answer;
    p.client.mux->request(ch, codec::msg::kWrite, u64_body(21),
                          [&](std::uint32_t r, const std::string& b) {
                              result = r;
                              answer = b;
                              ++done;
                          });
    CHECK(wait_for([&] { return done.load() == 1; }));
    CHECK(result.load() == 0 && read_u64(answer) == 42);
    // Time-out: completes with TUNNEL_E_TIMEOUT, the link stays up.
    std::atomic<int> late_done(0);
    std::atomic<std::uint32_t> late_result(0);
    p.client.mux->request(ch, codec::msg::kWrite, u64_body(999),
                          [&](std::uint32_t r, const std::string&) {
                              late_result = r;
                              ++late_done;
                          },
                          300);
    CHECK(wait_for([&] { return late_done.load() == 1; }));
    CHECK(late_result.load() == codec::TUNNEL_E_TIMEOUT);
    // The late answer is ignored (counted), not a protocol error.
    CHECK(wait_for([&] { return p.client.mux->stats().late_responses == 1; }));
    Sleep(200);
    CHECK(late_done.load() == 1);
    CHECK(p.client.link->status().state == LinkState::up);
    CHECK(p.client.downs.load() == 0);
    p.stop();
}

TEST_CASE("mux.unknown_response_is_protocol_error") {
    Env env;
    Pair p;
    CHECK(p.start(env, false));
    CHECK(p.up());
    const std::uint32_t ch = p.client.mux->open_channel();
    // A response for a request the server never sent.
    CHECK(p.client.mux->respond(ch, codec::msg::kReadResult, 123456, "x").ok());
    CHECK(wait_for([&] { return p.server.downs.load() >= 1 && p.client.downs.load() >= 1; }));
    const std::string reason = p.server.link->status().last_error;
    std::printf("    server: %s\n", reason.c_str());
    CHECK(reason.find("state.unknown_request") != std::string::npos);
    p.stop();
}

TEST_CASE("mux.queue_limits") {
    Env env;
    Pair p;
    link::Mux::Settings ms;
    ms.initial_credit = 1024;
    ms.channel_queue_limit = 64 * 1024;
    CHECK(p.start(env, false, true, true, ms));
    CHECK(p.up());
    const std::uint32_t ch = p.client.mux->open_channel();
    p.server.mux->set_consuming(ch, false);
    // Merged: 10 000 updates of the same key keep one message waiting.
    for (int i = 0; i < 10000; ++i) {
        CHECK(p.client.mux->send(ch, codec::msg::kDataChange, u64_body(i), 7).ok());
    }
    std::printf("    after 10 000 merged updates: %u bytes queued\n",
                static_cast<unsigned>(p.client.mux->queued_bytes(ch)));
    CHECK(p.client.mux->queued_bytes(ch) <= 64);
    // Without a merge key the queue fills and then refuses.
    int refused = 0;
    for (int i = 0; i < 100 && refused == 0; ++i) {
        const spancom::Error e =
            p.client.mux->send(ch, codec::msg::kDataChange, std::string(4096, 'q'));
        if (e.code() == spancom::ErrorCode::too_large) {
            ++refused;
        }
    }
    CHECK(refused == 1);
    CHECK(p.client.mux->queued_bytes(ch) <= 64 * 1024);
    p.stop();
}

TEST_CASE("mux.tc109_flow_control") {
    Env env;
    Pair p;
    // A small window, so that the sender runs out of credit quickly in every
    // build (the AddressSanitizer build is slow) and flow control must act.
    link::Mux::Settings ms;
    ms.initial_credit = 16 * 1024;
    CHECK(p.start(env, false, true, true, ms));
    CHECK(p.up());
    const std::uint32_t ch = p.client.mux->open_channel();
    p.server.mux->set_consuming(ch, false);  // the receiver stops reading
    PROCESS_MEMORY_COUNTERS before = {};
    before.cb = sizeof before;
    GetProcessMemoryInfo(GetCurrentProcess(), &before, sizeof before);
    const int kItems = 1000;
    std::vector<std::uint64_t> last(kItems, 0);
    std::size_t max_queued = 0;
    std::uint64_t counter = 0;
    const std::uint64_t end = TimerService::now_ms() + 3000;
    while (TimerService::now_ms() < end) {
        for (int item = 0; item < kItems; ++item) {
            codec::Writer w;
            w.u32(static_cast<std::uint32_t>(item));
            w.u64(++counter);
            last[item] = counter;
            CHECK(p.client.mux->send(ch, codec::msg::kDataChange, w.take(),
                                     static_cast<std::uint64_t>(item) + 1)
                      .ok());
        }
        max_queued = std::max(max_queued, p.client.mux->queued_bytes(ch));
    }
    PROCESS_MEMORY_COUNTERS after = {};
    after.cb = sizeof after;
    GetProcessMemoryInfo(GetCurrentProcess(), &after, sizeof after);
    const long long grown = static_cast<long long>(after.PeakPagefileUsage) -
                            static_cast<long long>(before.PeakPagefileUsage);
    std::printf("    %llu updates sent; sender queue at most %u bytes; peak memory grew %lld KiB\n",
                static_cast<unsigned long long>(counter), static_cast<unsigned>(max_queued),
                grown / 1024);
    CHECK(max_queued > 0);              // the sender really had to wait
    CHECK(max_queued <= 1024u * 1024u);
    CHECK(grown < 64LL * 1024 * 1024);
    // Reading resumes: the newest value of every item arrives.
    p.server.mux->set_consuming(ch, true);
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> lock(p.server.m);
        std::vector<std::uint64_t> seen(kItems, 0);
        for (const codec::Message& m : p.server.messages) {
            codec::Reader r(m.payload.data(), m.payload.size(), codec::Limits());
            std::uint32_t item = 0;
            std::uint64_t value = 0;
            if (r.u32(&item) && r.u64(&value) && item < static_cast<std::uint32_t>(kItems)) {
                seen[item] = std::max(seen[item], value);
            }
        }
        for (int i = 0; i < kItems; ++i) {
            if (seen[i] != last[i]) return false;
        }
        return true;
    }, 20000));
    p.stop();
}

TEST_CASE("mux.tc110_exactly_once") {
    Env env;
    Pair p;
    link::Mux::Settings ms;
    ms.call_timeout_ms = 5000;
    CHECK(p.start(env, true, true, true, ms));
    CHECK(p.up());
    // The server executes each write once and records it.
    std::mutex em;
    std::map<std::size_t, int> executed;  // write number -> times executed
    std::shared_ptr<link::Mux> server_mux = p.server.mux;
    p.server.request_handler = [&](std::uint32_t ch, std::uint16_t, std::uint32_t rid,
                                   const std::string& body) {
        {
            std::lock_guard<std::mutex> lock(em);
            ++executed[static_cast<std::size_t>(read_u64(body))];
        }
        server_mux->respond(ch, codec::msg::kWriteResult, rid, std::string());
    };
#if defined(SPANCOM_ASAN)
    // The AddressSanitizer build is several times slower; it runs a smaller
    // version for memory errors. The full TC-110 runs in the legacy and
    // modern builds.
    const std::size_t kWrites = 20000;
    const int kCuts = 10;
#else
    const std::size_t kWrites = 100000;
    const int kCuts = 50;
#endif
    std::mutex rm;
    std::vector<std::uint32_t> result(kWrites + 1, 0xFFFFFFFFu);
    std::vector<int> completions(kWrites + 1, 0);
    std::atomic<std::size_t> completed(0);
    std::atomic<int> in_flight(0);
    // Cuts at random moments while the writes run.
    std::atomic<bool> writing(true);
    std::atomic<int> cuts(0);
    std::thread cutter([&]() {
        std::mt19937 rng(12345);
        std::uniform_int_distribution<int> pause(20, 160);
        while (writing && cuts < kCuts) {
            Sleep(static_cast<DWORD>(pause(rng)));
            if (!writing) break;
            p.relay->reset();
            ++cuts;
        }
    });
    std::uint32_t ch = p.client.mux->open_channel();
    std::size_t next = 1;
    const std::uint64_t deadline = TimerService::now_ms() + 100000;
    while (completed < kWrites && TimerService::now_ms() < deadline) {
        // Writes are issued while the link is up, as an operator would; a cut
        // can still catch requests in any state.
        if (next <= kWrites && p.client.link->status().state != LinkState::up) {
            Sleep(1);
            continue;
        }
        if (next <= kWrites && in_flight < 200) {
            const std::size_t n = next++;
            ++in_flight;
            p.client.mux->request(ch, codec::msg::kWrite, u64_body(n),
                                  [&, n](std::uint32_t r, const std::string&) {
                                      std::lock_guard<std::mutex> lock(rm);
                                      result[n] = r;
                                      ++completions[n];
                                      ++completed;
                                      --in_flight;
                                  });
        } else {
            Sleep(0);
        }
    }
    writing = false;
    cutter.join();
    CHECK(wait_for([&] { return completed.load() == kWrites; }, 20000));
    Sleep(500);  // any stray completion would show up now
    std::uint64_t done = 0, link_down = 0, interrupted = 0, other = 0, twice = 0;
    std::uint64_t executed_count = 0, executed_twice = 0, executed_link_down = 0,
                  executed_failed_other = 0;
    {
        std::lock_guard<std::mutex> lock(rm);
        std::lock_guard<std::mutex> lock2(em);
        for (std::size_t n = 1; n <= kWrites; ++n) {
            if (completions[n] != 1) ++twice;
            if (result[n] == 0) ++done;
            else if (result[n] == codec::TUNNEL_E_LINK_DOWN) ++link_down;
            else if (result[n] == codec::TUNNEL_E_INTERRUPTED) ++interrupted;
            else ++other;
            auto it = executed.find(n);
            if (it != executed.end()) {
                ++executed_count;
                if (it->second > 1) ++executed_twice;
                if (result[n] == codec::TUNNEL_E_LINK_DOWN) ++executed_link_down;
                if (result[n] != 0 && result[n] != codec::TUNNEL_E_INTERRUPTED) {
                    ++executed_failed_other;
                }
            }
        }
    }
    std::printf("    %d cuts; %llu writes: %llu done, %llu link down, %llu interrupted, %llu other\n",
                cuts.load(), static_cast<unsigned long long>(kWrites),
                static_cast<unsigned long long>(done), static_cast<unsigned long long>(link_down),
                static_cast<unsigned long long>(interrupted),
                static_cast<unsigned long long>(other));
    std::printf("    executed by the server: %llu (done %llu + at most %llu interrupted)\n",
                static_cast<unsigned long long>(executed_count),
                static_cast<unsigned long long>(done),
                static_cast<unsigned long long>(interrupted));
    CHECK(cuts.load() == kCuts);
    CHECK(twice == 0);                       // every write completed exactly once
    CHECK(done + link_down + interrupted == kWrites);
    CHECK(other == 0);
    CHECK(executed_twice == 0);              // nothing executed twice
    CHECK(executed_link_down == 0);          // never sent means never executed
    CHECK(executed_failed_other == 0);
    CHECK(executed_count >= done);           // every write reported done was executed
    CHECK(executed_count - done <= interrupted);
    p.stop();
}

TEST_CASE("mux.tc113_compression") {
    std::string text;
    for (int i = 0; i < 8000; ++i) {
        text += "Area1.Tank" + std::to_string(i % 20) + ".Level=" + std::to_string(i % 100) + ";";
    }
    std::string noise(200000, '\0');
    unsigned x = 99;
    for (char& c : noise) {
        x = x * 1664525u + 1013904223u;
        c = static_cast<char>(x >> 24);
    }
    for (int variant = 0; variant < 3; ++variant) {
        const bool server_on = variant != 1;
        const bool client_on = variant != 2;
        Env env;
        Pair p;
        CHECK(p.start(env, false, server_on, client_on));
        CHECK(p.up());
        const bool agreed = server_on && client_on;
        CHECK(p.client.link->status().compression == agreed);
        const std::uint32_t ch = p.client.mux->open_channel();
        const std::uint64_t before = p.client.link->status().compressed_frames_sent;
        CHECK(p.client.mux->send(ch, codec::msg::kDataChange, text).ok());
        CHECK(wait_for([&] { return p.server.message_count() == 1; }));
        const std::uint64_t after_text = p.client.link->status().compressed_frames_sent;
        CHECK(p.client.mux->send(ch, codec::msg::kDataChange, noise).ok());
        CHECK(wait_for([&] { return p.server.message_count() == 2; }));
        const std::uint64_t after_noise = p.client.link->status().compressed_frames_sent;
        {
            std::lock_guard<std::mutex> lock(p.server.m);
            CHECK(p.server.messages[0].payload == text);
            CHECK(p.server.messages[1].payload == noise);
        }
        std::printf("    compression %s: text %llu compressed frames, noise %llu\n",
                    agreed ? "agreed" : "off", static_cast<unsigned long long>(after_text - before),
                    static_cast<unsigned long long>(after_noise - after_text));
        if (agreed) {
            CHECK(after_text - before >= 1);
            CHECK(p.server.link->status().compressed_frames_received >= 1);
        } else {
            CHECK(after_text == before);
        }
        CHECK(after_noise == after_text);  // incompressible: sent uncompressed
        p.stop();
    }
}

TEST_CASE("mux.r01_credit_gap_does_not_stall") {
    // Review finding R-01: less than a quarter window consumed but not yet
    // granted, followed by a message larger than the remaining credit, used
    // to stall the channel for good.
    Env env;
    Pair p;
    CHECK(p.start(env, false));
    CHECK(p.up());
    const std::uint32_t ch = p.client.mux->open_channel();
    CHECK(p.client.mux->send(ch, codec::msg::kDataChange, std::string(60 * 1024, 'a')).ok());
    CHECK(wait_for([&] { return p.server.message_count() == 1; }));
    CHECK(p.client.mux->send(ch, codec::msg::kDataChange, std::string(200 * 1024, 'b')).ok());
    CHECK(wait_for([&] { return p.server.message_count() == 2; }, 2000));
    const std::uint32_t ch2 = p.client.mux->open_channel();
    CHECK(p.client.mux->send(ch2, codec::msg::kDataChange, std::string(10, 'c')).ok());
    CHECK(wait_for([&] { return p.server.message_count() == 3; }));
    CHECK(p.client.mux->send(ch2, codec::msg::kDataChange, std::string(300 * 1024, 'd')).ok());
    CHECK(wait_for([&] { return p.server.message_count() == 4; }, 2000));
    CHECK(p.client.mux->queued_total() == 0);
    p.stop();
}

TEST_CASE("mux.r06_large_requests") {
    // Review finding R-06: a request between 8 and 16 MiB could never be sent
    // (the connection queue held 8 MiB) and was dropped silently, ending as a
    // time-out; a request above the 16 MiB maximum was sent anyway and the
    // peer closed the link.
    Env env;
    Pair p;
    CHECK(p.start(env, false));
    CHECK(p.up());
    std::atomic<std::size_t> got_size(0);
    p.server.request_handler = [&](std::uint32_t ch, std::uint16_t, std::uint32_t rid,
                                   const std::string& body) {
        got_size = body.size();
        p.server.mux->respond(ch, codec::msg::kWriteResult, rid, u64_body(1));
    };
    const std::uint32_t ch = p.client.mux->open_channel();
    std::atomic<int> done(0);
    std::atomic<std::uint32_t> result(1);
    const std::size_t nine_mib = 9u * 1024u * 1024u;
    std::string noise(nine_mib, 'z');  // incompressible, so compression cannot hide it
    std::mt19937 rng(1234);
    for (char& ch_byte : noise) {
        ch_byte = static_cast<char>(rng() & 0xFF);
    }
    p.client.mux->request(ch, codec::msg::kWrite, noise,
                          [&](std::uint32_t r, const std::string&) {
                              result = r;
                              ++done;
                          },
                          10000);
    CHECK(wait_for([&] { return done.load() == 1; }, 12000));
    CHECK(result.load() == 0);
    CHECK(got_size.load() == nine_mib);
    // Above the maximum: refused at once, and the link stays up.
    std::atomic<int> big_done(0);
    std::atomic<std::uint32_t> big_result(0);
    const unsigned long long t0 = GetTickCount64();
    p.client.mux->request(ch, codec::msg::kWrite, std::string(17u * 1024u * 1024u, 'x'),
                          [&](std::uint32_t r, const std::string&) {
                              big_result = r;
                              ++big_done;
                          },
                          10000);
    CHECK(wait_for([&] { return big_done.load() == 1; }, 12000));
    CHECK(big_result.load() == codec::TUNNEL_E_TOO_LARGE);
    CHECK(GetTickCount64() - t0 < 1000);
    CHECK(!p.client.mux->send(ch, codec::msg::kDataChange, std::string(17u * 1024u * 1024u, 'y'))
               .ok());
    Sleep(300);
    CHECK(p.client.link->status().state == LinkState::up);
    p.stop();
}

TEST_CASE("mux.r11_keyed_messages_count_against_queue_limits") {
    // Review finding R-11: messages with a merge key were queued beyond the
    // per-channel limit, so with one key per item the queue was unbounded.
    Env env;
    Pair p;
    link::Mux::Settings ms;
    ms.initial_credit = 16 * 1024;
    ms.channel_queue_limit = 64 * 1024;
    CHECK(p.start(env, false, true, true, ms));
    CHECK(p.up());
    const std::uint32_t ch = p.client.mux->open_channel();
    p.server.mux->set_consuming(ch, false);  // nothing is granted back
    int refused = 0;
    for (std::uint64_t key = 1; key <= 400; ++key) {
        if (!p.client.mux->send(ch, codec::msg::kDataChange, std::string(1024, 'k'), key).ok()) {
            ++refused;
        }
    }
    std::printf("    queued %zu bytes, refused %d of 400\n", p.client.mux->queued_total(), refused);
    CHECK(p.client.mux->queued_total() <= ms.channel_queue_limit);
    CHECK(refused > 0);
    p.stop();
}
