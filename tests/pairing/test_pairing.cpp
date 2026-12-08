// WP-1.6: pairing on the link; TC-203 to TC-206 (Part 3, 4.3).
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/log.h"
#include "link/link.h"
#include "link/timer.h"
#include "security/identity.h"
#include "security/pairing.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace link = spancom::link;
namespace transport = spancom::transport;
namespace sec = spancom::security;
using link::LinkState;
using link::TimerService;

namespace {

const std::uint64_t kSecond = 1000ull * sec::kHundredNsPerMs;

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

// A node with its identity, stores, authority, one link and its events.
struct Node {
    std::string name;
    std::shared_ptr<const sec::NodeIdentity> id;
    sec::PeerStore peers{std::wstring(), std::string()};
    sec::EnrolmentStore enrolments{std::wstring(), std::string()};
    std::shared_ptr<sec::NodeAuthority> authority;
    std::shared_ptr<link::Link> link;
    std::mutex m;
    int ups = 0;
    int downs = 0;
    std::string last_down;
    std::vector<std::string> refused;  // fingerprints

    explicit Node(const char* n) : name(n) {
        auto r = sec::NodeIdentity::create(n);
        id = r.ok() ? r.take() : nullptr;
        authority = std::make_shared<sec::NodeAuthority>(
            peers, enrolments,
            [this](const std::string&, const std::string& fp, const std::string&) {
                std::lock_guard<std::mutex> lock(m);
                refused.push_back(fp);
            });
    }
    link::Link::Handlers handlers() {
        link::Link::Handlers h;
        h.on_state = [this](LinkState s, const std::string& reason) {
            std::lock_guard<std::mutex> lock(m);
            if (s == LinkState::up) {
                ++ups;
            } else if (s == LinkState::down) {
                ++downs;
                last_down = reason;
            }
        };
        h.on_message = [](const spancom::codec::Message&) {};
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
        return last_down;
    }
    int refused_count() {
        std::lock_guard<std::mutex> lock(m);
        return static_cast<int>(refused.size());
    }
};

link::LinkSettings settings(const Node& n, const char* link_name) {
    link::LinkSettings s;
    s.name = link_name;
    s.node_id = n.name;
    s.build = "test build";
    s.reconnect_first_ms = 500;
    s.reconnect_max_ms = 10000;
    s.authority = n.authority;
    return s;
}

// Node A listens on link "importers" and exports a pairing file for it.
bool start_exporter(Env& env, Node& a) {
    link::LinkSettings s = settings(a, "importers");
    s.mode = spancom::config::LinkMode::listen;
    std::string why_allow;  // an empty allow-list admits nobody
    spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &s.allow, &why_allow);
    s.port = 0;
    a.link = link::Link::create(env.io, env.timers, a.id, s, a.handlers());
    return a.link->start().ok();
}

std::string export_file(Node& a, std::uint64_t validity) {
    const std::uint64_t now = spancom::current_time_utc();
    auto token = a.enrolments.create("importers", now, validity);
    sec::PairingFile f;
    f.node_name = a.name;
    f.link = "to-exporter";
    f.address = "127.0.0.1";
    f.port = a.link->listen_port();
    f.fingerprint = a.id->fingerprint();
    f.token = token.ok() ? token.value() : std::string();
    f.expires_utc = now + validity;
    return sec::write_pairing_file(f);
}

// Node n imports the file and dials; returns false if the import is refused.
bool import_and_dial(Env& env, Node& n, const std::string& file_text, std::string* reason) {
    sec::PairingFile f;
    if (!sec::read_pairing_file(file_text, spancom::current_time_utc(), &f, reason)) {
        return false;
    }
    link::LinkSettings s = settings(n, f.link.c_str());
    s.mode = spancom::config::LinkMode::dial;
    s.address = f.address;
    s.port = f.port;
    s.peer_check = transport::pin_fingerprint(f.fingerprint);
    s.enrol_token = f.token;
    n.link = link::Link::create(env.io, env.timers, n.id, s, n.handlers());
    return n.link->start().ok();
}

}  // namespace

TEST_CASE("pairing.tc203_export_import_connect") {
    Env env;
    Node a("exporter");
    Node b("importer");
    CHECK(start_exporter(env, a));
    const std::string file = export_file(a, 3600 * kSecond);
    std::string why;
    CHECK(import_and_dial(env, b, file, &why));
    CHECK(wait_for([&] { return a.up_count() == 1 && b.up_count() == 1; }));
    // Both nodes list each other.
    CHECK(a.peers.contains("importers", b.id->fingerprint()));
    CHECK(b.peers.contains("to-exporter", a.id->fingerprint()));
    // The token is void.
    sec::PairingFile f;
    CHECK(sec::read_pairing_file(file, spancom::current_time_utc(), &f, &why));
    CHECK(a.enrolments.consume("importers", f.token, spancom::current_time_utc()) ==
          sec::EnrolResult::used);
    CHECK(!a.enrolments.open_for("importers", spancom::current_time_utc()));
    // Afterwards the pair connects on the lists alone: no token, no pin.
    b.link->stop();
    Node b2("importer");
    b2.id = b.id;
    link::LinkSettings s = settings(b, "to-exporter");
    s.authority = b.authority;
    s.mode = spancom::config::LinkMode::dial;
    s.address = "127.0.0.1";
    s.port = a.link->listen_port();
    b2.link = link::Link::create(env.io, env.timers, b2.id, s, b2.handlers());
    CHECK(b2.link->start().ok());
    CHECK(wait_for([&] { return b2.up_count() == 1 && a.up_count() == 2; }));
    CHECK(a.refused_count() == 0);
    b2.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.tc204_token_reuse") {
    Env env;
    Node a("exporter");
    Node b("importer");
    Node c("third-node");
    CHECK(start_exporter(env, a));
    const std::string file = export_file(a, 3600 * kSecond);
    std::string why;
    CHECK(import_and_dial(env, b, file, &why));
    CHECK(wait_for([&] { return b.up_count() == 1; }));
    // No enrolment open on A: C is refused in TLS.
    CHECK(import_and_dial(env, c, file, &why));
    CHECK(wait_for([&] { return c.down_count() >= 1 && a.refused_count() >= 1; }));
    std::printf("    C, no enrolment open: %s\n", c.down_reason().c_str());
    CHECK(c.up_count() == 0);
    c.link->stop();
    // Another enrolment open on A: C gets through TLS and is refused as used.
    Node c2("third-node");
    c2.id = c.id;
    export_file(a, 3600 * kSecond);  // a different token
    CHECK(import_and_dial(env, c2, file, &why));
    CHECK(wait_for([&] { return c2.down_count() >= 1; }));
    std::printf("    C, another enrolment open: %s\n", c2.down_reason().c_str());
    CHECK(c2.down_reason().find("enrol.used") != std::string::npos);
    CHECK(c2.up_count() == 0);
    CHECK(!a.peers.contains("importers", c.id->fingerprint()));
    CHECK(a.enrolments.open_for("importers", spancom::current_time_utc()));  // the other one
    c2.link->stop();
    b.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.tc205_expired_at_exporter") {
    Env env;
    Node a("exporter");
    Node b("importer");
    CHECK(start_exporter(env, a));
    const std::string file = export_file(a, 1 * kSecond);
    // Imported while valid ...
    sec::PairingFile f;
    std::string why;
    CHECK(sec::read_pairing_file(file, spancom::current_time_utc(), &f, &why));
    // ... but the token has expired at the exporter when ENROL arrives.
    Sleep(1500);
    link::LinkSettings s = settings(b, f.link.c_str());
    s.mode = spancom::config::LinkMode::dial;
    s.address = f.address;
    s.port = f.port;
    s.peer_check = transport::pin_fingerprint(f.fingerprint);
    s.enrol_token = f.token;
    b.link = link::Link::create(env.io, env.timers, b.id, s, b.handlers());
    CHECK(b.link->start().ok());
    CHECK(wait_for([&] { return b.down_count() >= 1; }));
    std::printf("    importer: %s\n", b.down_reason().c_str());
    CHECK(b.down_reason().find("enrol.expired") != std::string::npos);
    CHECK(b.up_count() == 0);
    CHECK(!a.peers.contains("importers", b.id->fingerprint()));
    // Importing the expired file now is refused locally with the time.
    CHECK(!sec::read_pairing_file(file, spancom::current_time_utc(), &f, &why));
    std::printf("    import: %s\n", why.c_str());
    CHECK(why.find("expired") != std::string::npos);
    b.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.tc206_unknown_peer") {
    Env env;
    Node a("exporter");
    Node d("stranger");
    CHECK(start_exporter(env, a));
    // D has a valid certificate and knows A's fingerprint, but A has never
    // listed D and has no enrolment open.
    link::LinkSettings s = settings(d, "to-exporter");
    s.mode = spancom::config::LinkMode::dial;
    s.address = "127.0.0.1";
    s.port = a.link->listen_port();
    s.peer_check = transport::pin_fingerprint(a.id->fingerprint());
    d.link = link::Link::create(env.io, env.timers, d.id, s, d.handlers());
    CHECK(d.link->start().ok());
    CHECK(wait_for([&] { return d.down_count() >= 1 && a.refused_count() >= 1; }));
    Sleep(300);
    std::printf("    stranger: %s\n", d.down_reason().c_str());
    CHECK(a.refused_count() == 1);
    {
        std::lock_guard<std::mutex> lock(a.m);
        CHECK(!a.refused.empty() && a.refused[0] == d.id->fingerprint());
    }
    CHECK(a.up_count() == 0 && d.up_count() == 0);
    d.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.enrol_required_first") {
    Env env;
    Node a("exporter");
    Node b("importer");
    CHECK(start_exporter(env, a));
    export_file(a, 3600 * kSecond);  // an enrolment is open
    // B connects without the token: TLS is allowed for enrolment, but B
    // sends HELLO instead of ENROL.
    link::LinkSettings s = settings(b, "to-exporter");
    s.mode = spancom::config::LinkMode::dial;
    s.address = "127.0.0.1";
    s.port = a.link->listen_port();
    s.peer_check = transport::pin_fingerprint(a.id->fingerprint());
    b.link = link::Link::create(env.io, env.timers, b.id, s, b.handlers());
    CHECK(b.link->start().ok());
    CHECK(wait_for([&] { return b.down_count() >= 1 && a.down_count() >= 1; }));
    std::printf("    importer: %s\n    exporter: %s\n", b.down_reason().c_str(),
                a.down_reason().c_str());
    CHECK(b.down_reason().find("enrol.required") != std::string::npos);
    CHECK(a.down_reason().find("enrol.required") != std::string::npos);
    CHECK(b.up_count() == 0);
    b.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.revoke_closes_and_refuses") {
    Env env;
    Node a("exporter");
    Node b("importer");
    CHECK(start_exporter(env, a));
    std::string why;
    CHECK(import_and_dial(env, b, export_file(a, 3600 * kSecond), &why));
    CHECK(wait_for([&] { return a.up_count() == 1 && b.up_count() == 1; }));
    // Revoke B on A.
    CHECK(a.peers.remove(b.id->fingerprint()).ok());
    a.link->drop_peer(b.id->fingerprint(), "peer revoked");
    CHECK(wait_for([&] { return a.down_count() >= 1 && b.down_count() >= 1; }));
    std::printf("    exporter: %s\n", a.down_reason().c_str());
    CHECK(a.down_reason().find("revoked") != std::string::npos);
    // B tries again and is refused as unknown.
    CHECK(wait_for([&] { return a.refused_count() >= 1; }, 15000));
    Sleep(200);
    CHECK(a.up_count() == 1);
    CHECK(a.link->status().state != LinkState::up);
    b.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.r10_lost_enrol_ack_recovers") {
    // Review finding R-10: the exporter consumed the token and stored the
    // importer, but the link broke before ENROL_ACK arrived. Every later
    // attempt failed: the importer sent ENROL again and the exporter, which
    // now knew it, answered with a protocol error.
    Env env;
    Node a("exporter");
    Node b("importer");
    CHECK(start_exporter(env, a));
    const std::string file = export_file(a, 3600 * kSecond);
    sec::PairingFile f;
    std::string why;
    CHECK(sec::read_pairing_file(file, spancom::current_time_utc(), &f, &why));
    // The state the lost ACK leaves behind, at the exporter.
    CHECK(a.enrolments.consume("importers", f.token, spancom::current_time_utc()) ==
          sec::EnrolResult::ok);
    sec::AuthorisedPeer p;
    p.fingerprint = b.id->fingerprint();
    p.name = "importer";
    p.link = "importers";
    CHECK(a.peers.add(p).ok());
    // The importer still has its token and does not list the exporter.
    CHECK(import_and_dial(env, b, file, &why));
    CHECK(wait_for([&] { return a.up_count() == 1 && b.up_count() == 1; }));
    CHECK(b.peers.contains("to-exporter", a.id->fingerprint()));
    std::printf("    importer: up %d, last down: %s\n", b.up_count(), b.down_reason().c_str());
    b.link->stop();
    a.link->stop();
}

TEST_CASE("pairing.r13_failed_enrolment_is_reported") {
    // Review finding R-13 (TC-206 "refused; audit record"): while an
    // enrolment was open, an unknown certificate got through TLS and then
    // failed enrolment without any report to the authority.
    Env env;
    Node a("exporter");
    Node c("stranger");
    CHECK(start_exporter(env, a));
    const std::string file = export_file(a, 3600 * kSecond);
    // A pairing file with a wrong token: same exporter, different token.
    sec::PairingFile f;
    std::string why;
    CHECK(sec::read_pairing_file(file, spancom::current_time_utc(), &f, &why));
    f.token = std::string(f.token.size(), f.token[0] == 'a' ? 'b' : 'a');
    CHECK(import_and_dial(env, c, sec::write_pairing_file(f), &why));
    CHECK(wait_for([&] { return c.down_count() >= 1; }));
    std::printf("    stranger: %s\n", c.down_reason().c_str());
    CHECK(wait_for([&] { return a.refused_count() >= 1; }, 3000));
    c.link->stop();
    a.link->stop();
}
