// WP-2.11: service host (M-01; TUN-001, TUN-002, REL-009).
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <string>

#include "service/host.h"
#include "service_test_util.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace svc = spancom::service;
using spancom::test::DataRoot;
using spancom::test::status_field;

namespace {

bool wait_for(const std::function<bool()>& pred, unsigned ms) {
    const unsigned long long end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        if (pred()) {
            return true;
        }
        Sleep(20);
    }
    return pred();
}

svc::HostOptions options(const DataRoot& root) {
    svc::HostOptions o;
    o.data_root = root.path();
    o.status_interval_ms = 200;
    o.install_crash_handler = false;  // the test program keeps its own
    return o;
}

}  // namespace

TEST_CASE("service.host_two_nodes_link_up") {
    // Two hosts in one process: one listening (server side), one dialing
    // (client side), each pinning the other's identity.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    DataRoot b;
    const std::string fa = spancom::test::make_identity(a, "node-a");
    const std::string fb = spancom::test::make_identity(b, "node-b");
    CHECK(!fa.empty() && !fb.empty());
    const std::uint16_t port = spancom::test::free_port();
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("node-a", port, fb)));
    CHECK(spancom::test::write_config(b, spancom::test::dial_config("node-b", port, fa)));
    svc::Host ha(options(a));
    svc::Host hb(options(b));
    const spancom::Error ea = ha.start();
    const spancom::Error eb = hb.start();
    CHECK(ea.ok());
    CHECK(eb.ok());
    if (!ea.ok() || !eb.ok()) {
        std::printf("    start: %s / %s\n", ea.to_string().c_str(), eb.to_string().c_str());
        return;
    }
    CHECK(wait_for([&] {
        return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
    }, 10000));
    std::printf("    node-a: role %s, link %s, peer %s\n", status_field(a, "role").c_str(),
                status_field(a, "links.0.state").c_str(),
                status_field(a, "links.0.peer_node").c_str());
    std::printf("    node-b: role %s, link %s, peer %s\n", status_field(b, "role").c_str(),
                status_field(b, "links.0.state").c_str(),
                status_field(b, "links.0.peer_node").c_str());
    CHECK_STR_EQ(status_field(a, "role"), "server-side");
    CHECK_STR_EQ(status_field(b, "role"), "client-side");
    CHECK_STR_EQ(status_field(a, "fingerprint"), fa);
    CHECK_STR_EQ(status_field(a, "links.0.peer_fingerprint"), fb);
    hb.stop();
    ha.stop();
    CHECK_STR_EQ(status_field(a, "state"), "stopped");
    CHECK_STR_EQ(status_field(b, "state"), "stopped");
}

TEST_CASE("service.host_first_start_creates_identity") {
    // No identity yet: the host creates one, saves it, and keeps it.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    spancom::config::Config c = spancom::test::listen_config(
        "fresh-node", spancom::test::free_port(), std::string(64, 'a'));
    CHECK(spancom::test::write_config(a, c));
    std::string first;
    {
        svc::Host h(options(a));
        CHECK(h.start().ok());
        CHECK(wait_for([&] { return !status_field(a, "fingerprint").empty(); }, 5000));
        first = status_field(a, "fingerprint");
        h.stop();
    }
    CHECK(first.size() == 64);
    CHECK(spancom::test::exists(a.path() + L"\\identity\\node.key"));
    svc::Host h2(options(a));
    CHECK(h2.start().ok());
    CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 5000));
    CHECK_STR_EQ(status_field(a, "fingerprint"), first);
    h2.stop();
}

TEST_CASE("service.host_refuses_to_start_without_configuration") {
    DataRoot a;
    svc::Host h(options(a));
    const spancom::Error e = h.start();
    std::printf("    %s\n", e.to_string().c_str());
    CHECK(!e.ok());
    CHECK(e.message().find("no usable configuration") != std::string::npos);
}
