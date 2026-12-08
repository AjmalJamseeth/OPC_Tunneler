// WP-1.5: link state machine; TC-105 to TC-108 (Part 3, 4.2).
#include "fault_relay.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "codec/frame.h"
#include "link/link.h"
#include "link/reconnect.h"
#include "link/timer.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace link = spancom::link;
namespace transport = spancom::transport;
namespace security = spancom::security;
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
        Sleep(5);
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

// One node: its identity, its link and what the link reported.
struct Node {
    std::shared_ptr<const security::NodeIdentity> id;
    std::shared_ptr<link::Link> link;
    std::mutex m;
    std::vector<std::string> events;  // "up", "down: reason", ...
    std::vector<std::uint64_t> down_times;
    std::vector<codec::Message> messages;
    int ups = 0;
    int downs = 0;
    std::string last_down_reason;

    explicit Node(const char* name) {
        auto r = security::NodeIdentity::create(name);
        id = r.ok() ? r.take() : nullptr;
    }

    link::Link::Handlers handlers() {
        link::Link::Handlers h;
        h.on_state = [this](LinkState s, const std::string& reason) {
            std::lock_guard<std::mutex> lock(m);
            events.push_back(std::string(link::link_state_name(s)) +
                             (reason.empty() ? "" : ": " + reason));
            if (s == LinkState::up) {
                ++ups;
            } else if (s == LinkState::down) {
                ++downs;
                down_times.push_back(TimerService::now_ms());
                last_down_reason = reason;
            }
        };
        h.on_message = [this](const codec::Message& msg) {
            std::lock_guard<std::mutex> lock(m);
            messages.push_back(msg);
        };
        return h;
    }
    int up_count() {
        std::lock_guard<std::mutex> lock(m);
        return ups;
    }
    int down_count() {
        std::lock_guard<std::mutex> lock(m);
        return downs;
    }
    std::string down_reason() {
        std::lock_guard<std::mutex> lock(m);
        return last_down_reason;
    }
    void print_events(const char* who) {
        std::lock_guard<std::mutex> lock(m);
        for (const std::string& e : events) {
            std::printf("    %s: %s\n", who, e.c_str());
        }
    }
};

link::LinkSettings base_settings(const char* name, spancom::config::LinkMode mode) {
    link::LinkSettings s;
    s.name = name;
    s.mode = mode;
    s.node_id = name;
    s.build = "test build";
    s.reconnect_first_ms = 500;
    s.reconnect_max_ms = 5000;
    // An empty allow-list admits nobody (owner decision, 8 December 2026).
    std::string why;
    spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &s.allow, &why);
    return s;
}

// A listening node and a dialing node that pin each other; the dialer goes
// through a fault relay when one is given.
struct Pair {
    Node listener{"listener"};
    Node dialer{"dialer"};
    std::unique_ptr<spancom::test::FaultRelay> relay;

    bool start(Env& env, link::LinkSettings ls, link::LinkSettings ds, bool use_relay) {
        if (!listener.id || !dialer.id) {
            return false;
        }
        ls.mode = spancom::config::LinkMode::listen;
        ls.port = 0;
        ls.peer_check = transport::pin_fingerprint(dialer.id->fingerprint());
        listener.link = link::Link::create(env.io, env.timers, listener.id, ls,
                                           listener.handlers());
        if (!listener.link->start().ok()) {
            return false;
        }
        std::uint16_t port = listener.link->listen_port();
        if (use_relay) {
            relay.reset(new spancom::test::FaultRelay(port));
            port = relay->port();
        }
        ds.mode = spancom::config::LinkMode::dial;
        ds.address = "127.0.0.1";
        ds.port = port;
        ds.peer_check = transport::pin_fingerprint(listener.id->fingerprint());
        dialer.link = link::Link::create(env.io, env.timers, dialer.id, ds, dialer.handlers());
        return dialer.link->start().ok();
    }
    bool both_up(unsigned ms = 10000) {
        return wait_for([this] { return listener.up_count() >= 1 && dialer.up_count() >= 1; },
                        ms);
    }
    void stop() {
        if (dialer.link) dialer.link->stop();
        if (listener.link) listener.link->stop();
        if (relay) relay->stop();
    }
};

}  // namespace

TEST_CASE("link.timer_order_and_cancel") {
    TimerService t;
    t.start();
    std::mutex m;
    std::vector<int> order;
    const std::uint64_t t0 = TimerService::now_ms();
    std::vector<std::uint64_t> at(3);
    t.schedule(150, [&] { std::lock_guard<std::mutex> l(m); order.push_back(3); at[2] = TimerService::now_ms(); });
    t.schedule(50, [&] { std::lock_guard<std::mutex> l(m); order.push_back(1); at[0] = TimerService::now_ms(); });
    t.schedule(100, [&] { std::lock_guard<std::mutex> l(m); order.push_back(2); at[1] = TimerService::now_ms(); });
    const TimerService::TimerId never = t.schedule(120, [&] { std::lock_guard<std::mutex> l(m); order.push_back(99); });
    CHECK(t.cancel(never));
    CHECK(wait_for([&] { std::lock_guard<std::mutex> l(m); return order.size() == 3; }, 2000));
    Sleep(100);
    {
        std::lock_guard<std::mutex> l(m);
        CHECK(order.size() == 3 && order[0] == 1 && order[1] == 2 && order[2] == 3);
        for (int i = 0; i < 3; ++i) {
            const long long late = static_cast<long long>(at[i] - t0) - 50 * (i + 1);
            std::printf("    timer %d ran %lld ms after its due time\n", i + 1, late);
            CHECK(late >= -1 && late < 100);
        }
    }
    // A timer cancelled while its callback runs: cancel waits for the end.
    std::atomic<bool> inside(false);
    std::atomic<bool> finished(false);
    const TimerService::TimerId slow = t.schedule(0, [&] {
        inside = true;
        Sleep(200);
        finished = true;
    });
    CHECK(wait_for([&] { return inside.load(); }, 2000));
    CHECK(!t.cancel(slow));
    CHECK(finished.load());
    t.stop();
}

TEST_CASE("link.tc108_policy_bands") {
    // Part 2, 5.6 defaults: 1 s doubling to 30 s, ±20 %.
    const double nominal[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000, 30000, 30000};
    for (unsigned i = 0; i < 10; ++i) {
        CHECK(link::nominal_delay_ms(1000, 30000, i) == static_cast<std::uint32_t>(nominal[i]));
    }
    std::uint32_t lowest_first = 0xFFFFFFFFu;
    std::uint32_t highest_first = 0;
    for (std::uint32_t seed = 1; seed <= 1000; ++seed) {
        link::ReconnectPolicy p(1000, 30000, seed);
        for (unsigned i = 0; i < 10; ++i) {
            const std::uint32_t d = p.next_delay_ms();
            if (d < nominal[i] * 0.8 || d > nominal[i] * 1.2) {
                std::printf("    seed %u, delay %u: %u ms outside %g ms +/- 20 %%\n", seed, i + 1,
                            d, nominal[i]);
                CHECK(false);
            }
            if (i == 0) {
                lowest_first = std::min(lowest_first, d);
                highest_first = std::max(highest_first, d);
            }
        }
    }
    // The spread is real: over 1 000 seeds the first delay covers most of the band.
    std::printf("    first delay over 1000 seeds: %u to %u ms\n", lowest_first, highest_first);
    CHECK(lowest_first < 850 && highest_first > 1150);
    // Back to the first delay after the link was up.
    link::ReconnectPolicy p(1000, 30000, 7);
    p.next_delay_ms();
    p.next_delay_ms();
    p.reset();
    const std::uint32_t again = p.next_delay_ms();
    CHECK(again >= 800 && again <= 1200);
    // After an authentication failure: the maximum, with spread.
    const std::uint32_t auth = p.next_delay_ms(true);
    CHECK(auth >= 24000 && auth <= 36000);
}

TEST_CASE("link.handshake_up_both_modes") {
    Env env;
    Pair pair;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ls.keepalive_ms = ds.keepalive_ms = 250;
    CHECK(pair.start(env, ls, ds, false));
    CHECK(pair.both_up());
    Sleep(800);  // a few keep-alives
    const link::LinkStatus a = pair.dialer.link->status();
    const link::LinkStatus b = pair.listener.link->status();
    std::printf("    dialer: %s, version %u, peer %s, rtt %u ms, clock offset %lld ms\n",
                link::link_state_name(a.state), a.version, a.peer_node_id.c_str(), a.rtt_avg_ms,
                static_cast<long long>(a.clock_offset_ms));
    CHECK(a.state == LinkState::up && b.state == LinkState::up);
    CHECK(a.version == 1 && b.version == 1);
    CHECK(a.peer_node_id == "listener" && b.peer_node_id == "dialer");
    CHECK(a.peer_build == "test build");
    CHECK(a.peer_fingerprint == pair.listener.id->fingerprint());
    CHECK(a.clock_offset_ms > -2000 && a.clock_offset_ms < 2000);
    CHECK(a.rtt_avg_ms < 1000);
    // Messages pass both ways on a data channel.
    CHECK(pair.dialer.link->send(0x0601, 5, "to listener").ok());
    CHECK(pair.listener.link->send(0x0602, 5, "to dialer").ok());
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> l(pair.listener.m);
        return !pair.listener.messages.empty();
    }));
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> l(pair.dialer.m);
        return !pair.dialer.messages.empty();
    }));
    {
        std::lock_guard<std::mutex> l(pair.listener.m);
        CHECK(pair.listener.messages.size() == 1 &&
              pair.listener.messages[0].payload == "to listener" &&
              pair.listener.messages[0].channel == 5 && pair.listener.messages[0].type == 0x0601);
    }
    pair.stop();
    // Sending on a stopped link is refused.
    CHECK(!pair.dialer.link->send(0x0601, 5, "late").ok());
}

TEST_CASE("link.tc105_common_version") {
    Env env;
    Pair pair;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ls.versions = {1, 2};
    ds.versions = {2, 3};
    CHECK(pair.start(env, ls, ds, false));
    CHECK(pair.both_up());
    CHECK(pair.dialer.link->status().version == 2);
    CHECK(pair.listener.link->status().version == 2);
    pair.stop();
}

TEST_CASE("link.tc105_no_common_version") {
    Env env;
    Pair pair;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ls.versions = {1};
    ds.versions = {2};
    ds.reconnect_first_ms = 10000;  // one attempt during the test
    ds.reconnect_max_ms = 10000;
    CHECK(pair.start(env, ls, ds, false));
    CHECK(wait_for([&] { return pair.dialer.down_count() >= 1 && pair.listener.down_count() >= 1; }));
    const std::string a = pair.dialer.down_reason();
    const std::string b = pair.listener.down_reason();
    std::printf("    dialer: %s\n    listener: %s\n", a.c_str(), b.c_str());
    for (const std::string& r : {a, b}) {
        CHECK(r.find("version.none") != std::string::npos);
        CHECK(r.find("1") != std::string::npos && r.find("2") != std::string::npos);
    }
    CHECK(pair.dialer.up_count() == 0 && pair.listener.up_count() == 0);
    pair.stop();
}

namespace {

// TC-106 / TC-107: n pairs through relays; cut all; every node must report
// "down" inside [lo, hi] ms after the cut.
void detection_run(std::uint32_t keepalive_ms, std::uint32_t missed, long long lo, long long hi) {
    Env env;
    const int kPairs = 20;
    std::vector<std::unique_ptr<Pair>> pairs;
    for (int i = 0; i < kPairs; ++i) {
        pairs.push_back(std::unique_ptr<Pair>(new Pair));
        link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
        link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
        ls.keepalive_ms = ds.keepalive_ms = keepalive_ms;
        ls.missed = ds.missed = missed;
        CHECK(pairs.back()->start(env, ls, ds, true));
    }
    for (auto& p : pairs) {
        CHECK(p->both_up());
    }
    Sleep(keepalive_ms * 2);  // keep-alives flowing at their normal pace
    std::vector<int> downs_before;
    for (auto& p : pairs) {
        downs_before.push_back(p->dialer.down_count() + p->listener.down_count());
    }
    const std::uint64_t cut_at = TimerService::now_ms();
    for (auto& p : pairs) {
        p->relay->cut();
    }
    for (auto& p : pairs) {
        CHECK(wait_for([&] { return p->dialer.down_count() >= 1 && p->listener.down_count() >= 1; },
                       static_cast<unsigned>(hi + 3000)));
    }
    long long min_ms = 1 << 30;
    long long max_ms = 0;
    int samples = 0;
    for (auto& p : pairs) {
        for (Node* n : {&p->dialer, &p->listener}) {
            std::lock_guard<std::mutex> l(n->m);
            if (n->down_times.empty()) {
                continue;
            }
            const long long d = static_cast<long long>(n->down_times[0] - cut_at);
            min_ms = std::min(min_ms, d);
            max_ms = std::max(max_ms, d);
            ++samples;
            if (d < lo || d > hi) {
                std::printf("    down after %lld ms: outside %lld..%lld (%s)\n", d, lo, hi,
                            n->last_down_reason.c_str());
                CHECK(false);
            }
        }
    }
    std::printf("    %d nodes: down between %lld and %lld ms after the cut (window %lld..%lld)\n",
                samples, min_ms, max_ms, lo, hi);
    CHECK(samples == 2 * kPairs);
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        CHECK(downs_before[i] == 0);  // nothing went down before the cut
        pairs[i]->stop();
    }
}

}  // namespace

TEST_CASE("link.tc106_detection_2s") {
    detection_run(2000, 3, 4000, 6500);
}

TEST_CASE("link.tc107_detection_250ms") {
    detection_run(250, 3, 0, 1000);
}

TEST_CASE("link.tc108_reconnect_timing") {
    Env env;
    spancom::test::RefusingPeer peer;
    Node node("dialer");
    link::LinkSettings s = base_settings("dialer", spancom::config::LinkMode::dial);
    s.address = "127.0.0.1";
    s.port = peer.port();
    s.reconnect_first_ms = 200;
    s.reconnect_max_ms = 1600;
    s.peer_check = transport::pin_fingerprint(std::string(64, 'a'));
    node.link = link::Link::create(env.io, env.timers, node.id, s, node.handlers());
    CHECK(node.link->start().ok());
    CHECK(wait_for([&] { return peer.times().size() >= 8; }, 15000));
    node.link->stop();
    const std::vector<std::uint64_t> t = peer.times();
    for (std::size_t i = 1; i < t.size() && i <= 7; ++i) {
        const double d = link::nominal_delay_ms(200, 1600, static_cast<unsigned>(i - 1));
        const long long gap = static_cast<long long>(t[i] - t[i - 1]);
        const bool inside = gap >= d * 0.8 && gap <= d * 1.2 + 100;
        std::printf("    gap %u: %lld ms (nominal %.0f ms, band %.0f..%.0f)%s\n",
                    static_cast<unsigned>(i), gap, d, d * 0.8, d * 1.2 + 100,
                    inside ? "" : "  OUTSIDE");
        CHECK(inside);
    }
    CHECK(t.size() >= 8);
}

TEST_CASE("link.reconnect_after_loss") {
    Env env;
    Pair pair;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ls.keepalive_ms = ds.keepalive_ms = 250;
    ds.reconnect_first_ms = 500;
    ds.reconnect_max_ms = 1000;
    CHECK(pair.start(env, ls, ds, true));
    CHECK(pair.both_up());
    pair.relay->cut();
    CHECK(wait_for([&] { return pair.dialer.down_count() >= 1 && pair.listener.down_count() >= 1; }));
    pair.relay->restore();
    CHECK(wait_for([&] { return pair.dialer.up_count() >= 2 && pair.listener.up_count() >= 2; },
                   15000));
    CHECK(pair.dialer.link->status().state == LinkState::up);
    CHECK(pair.dialer.link->status().reconnects >= 1);
    if (pair.dialer.up_count() < 2) {
        pair.dialer.print_events("dialer");
        pair.listener.print_events("listener");
    }
    pair.stop();
}

TEST_CASE("link.protocol_error_closes") {
    Env env;
    Pair pair;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ds.reconnect_first_ms = 10000;
    ds.reconnect_max_ms = 10000;
    CHECK(pair.start(env, ls, ds, false));
    CHECK(pair.both_up());
    codec::FrameHeader h;
    h.type = 0x0003;
    h.sequence = 9999;  // out of order
    CHECK(pair.dialer.link->send_raw_for_tests(codec::encode_frame(h, std::string(8, '\0'))).ok());
    CHECK(wait_for([&] { return pair.listener.down_count() >= 1 && pair.dialer.down_count() >= 1; }));
    std::printf("    listener: %s\n    dialer: %s\n", pair.listener.down_reason().c_str(),
                pair.dialer.down_reason().c_str());
    CHECK(pair.listener.down_reason().find("format.sequence") != std::string::npos);
    CHECK(pair.dialer.down_reason().find("format.sequence") != std::string::npos);
    pair.stop();
}

TEST_CASE("link.replacement_connection") {
    Env env;
    Node listener("listener");
    Node peer_a("peer");
    // The same peer identity on two dialing links (the peer restarted, or
    // saw the loss first and dialled again).
    Node peer_b("peer");
    peer_b.id = peer_a.id;
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    ls.port = 0;
    ls.peer_check = transport::pin_fingerprint(peer_a.id->fingerprint());
    listener.link = link::Link::create(env.io, env.timers, listener.id, ls, listener.handlers());
    CHECK(listener.link->start().ok());
    link::LinkSettings ds = base_settings("peer", spancom::config::LinkMode::dial);
    ds.address = "127.0.0.1";
    ds.port = listener.link->listen_port();
    ds.peer_check = transport::pin_fingerprint(listener.id->fingerprint());
    ds.reconnect_first_ms = 10000;  // after being replaced, A stays away
    ds.reconnect_max_ms = 10000;
    peer_a.link = link::Link::create(env.io, env.timers, peer_a.id, ds, peer_a.handlers());
    CHECK(peer_a.link->start().ok());
    CHECK(wait_for([&] { return peer_a.up_count() == 1 && listener.up_count() == 1; }));
    peer_b.link = link::Link::create(env.io, env.timers, peer_b.id, ds, peer_b.handlers());
    CHECK(peer_b.link->start().ok());
    CHECK(wait_for([&] { return peer_b.up_count() == 1 && listener.up_count() == 2; }));
    CHECK(wait_for([&] { return peer_a.down_count() >= 1; }));
    Sleep(300);
    CHECK(listener.link->status().state == LinkState::up);
    CHECK(peer_b.link->status().state == LinkState::up);
    CHECK(peer_a.link->status().state != LinkState::up);
    std::printf("    peer A went down: %s\n", peer_a.down_reason().c_str());
    peer_a.link->stop();
    peer_b.link->stop();
    listener.link->stop();
}

TEST_CASE("link.r12_refused_by_peer_waits_the_maximum_delay") {
    // Review finding R-12: when the peer refused this node's certificate, the
    // dialer saw "fatal alert" or "record failed authentication" and retried
    // from the first delay. Part 2, 6.6: authentication failures are never
    // retried faster than the maximum delay.
    Env env;
    Node listener("listener");
    Node dialer("dialer");
    Node stranger("stranger");  // the listener expects this one, not the dialer
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    ls.port = 0;
    ls.peer_check = transport::pin_fingerprint(stranger.id->fingerprint());
    listener.link = link::Link::create(env.io, env.timers, listener.id, ls, listener.handlers());
    CHECK(listener.link->start().ok());
    link::LinkSettings ds = base_settings("dialer", spancom::config::LinkMode::dial);
    ds.address = "127.0.0.1";
    ds.port = listener.link->listen_port();
    ds.peer_check = transport::pin_fingerprint(listener.id->fingerprint());
    ds.reconnect_first_ms = 200;
    ds.reconnect_max_ms = 4000;
    dialer.link = link::Link::create(env.io, env.timers, dialer.id, ds, dialer.handlers());
    CHECK(dialer.link->start().ok());
    CHECK(wait_for([&] { return dialer.down_count() >= 1; }));
    std::printf("    dialer: %s\n", dialer.down_reason().c_str());
    Sleep(3000);  // first-delay retries would have made several attempts by now
    std::printf("    attempts within 3 s after the first refusal: %d\n", dialer.down_count() - 1);
    CHECK(dialer.down_count() == 1);
    dialer.link->stop();
    listener.link->stop();
}

TEST_CASE("link.r13_allow_list_refusal_is_reported") {
    // Review finding R-13 (TC-104 "one audit record"): an address refused by
    // the allow-list reached an empty handler in the link.
    Env env;
    Node listener("listener");
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    ls.port = 0;
    std::string why;
    CHECK(spancom::net::AllowList::parse(std::vector<std::string>(1, "10.0.0.0/8"), &ls.allow,
                                         &why));
    std::mutex m;
    std::vector<std::string> refused;
    link::Link::Handlers h = listener.handlers();
    h.on_refused = [&](const std::string& remote, const std::string& reason) {
        std::lock_guard<std::mutex> lock(m);
        refused.push_back(remote + ": " + reason);
    };
    listener.link = link::Link::create(env.io, env.timers, listener.id, ls, h);
    CHECK(listener.link->start().ok());
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(listener.link->listen_port());
    connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> lock(m);
        return refused.size() == 1;
    }));
    {
        std::lock_guard<std::mutex> lock(m);
        if (!refused.empty()) {
            std::printf("    refused: %s\n", refused[0].c_str());
        }
    }
    closesocket(s);
    listener.link->stop();
}

TEST_CASE("link.empty_allow_list_shown_in_status") {
    // Owner decision, 8 December 2026: the reason is visible in the link's
    // status, so that the overview can show it.
    Env env;
    Node listener("listener");
    link::LinkSettings ls = base_settings("listener", spancom::config::LinkMode::listen);
    ls.port = 0;
    ls.allow = spancom::net::AllowList();  // empty
    listener.link = link::Link::create(env.io, env.timers, listener.id, ls, listener.handlers());
    CHECK(listener.link->start().ok());
    const link::LinkStatus st = listener.link->status();
    std::printf("    state %s, last error: %s\n", link::link_state_name(st.state),
                st.last_error.c_str());
    CHECK(st.state == LinkState::waiting);
    CHECK_STR_EQ(st.last_error, "allow-list empty: no partner can connect");
    listener.link->stop();
}
