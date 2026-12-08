// WP-1.2: addresses, ranges, host names, allow-list. Text forms from
// RFC 4291, 2.2; RFC 4632, 3.1; RFC 1123, 2.1.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstring>
#include <string>

#include "core/net_address.h"
#include "testrunner.h"

namespace net = spancom::net;

namespace {

std::string norm(const char* text) {
    net::IpAddress a;
    if (!net::parse_ip(text, &a)) {
        return "(refused)";
    }
    return a.to_string();
}

bool range_ok(const char* text) {
    net::IpRange r;
    std::string why;
    return net::parse_range(text, &r, &why);
}

bool in(const char* range, const char* address) {
    net::IpRange r;
    std::string why;
    net::IpAddress a;
    return net::parse_range(range, &r, &why) && net::parse_ip(address, &a) && r.contains(a);
}

}  // namespace

TEST_CASE("core.net_address_parse") {
    CHECK_STR_EQ(norm("192.0.2.1"), "192.0.2.1");
    CHECK_STR_EQ(norm("0.0.0.0"), "0.0.0.0");
    CHECK_STR_EQ(norm("255.255.255.255"), "255.255.255.255");
    CHECK_STR_EQ(norm("2001:DB8:0:0:0:0:0:1"), "2001:db8::1");
    CHECK_STR_EQ(norm("::1"), "::1");
    CHECK_STR_EQ(norm("::"), "::");
    CHECK_STR_EQ(norm("fe80::1:2"), "fe80::1:2");
    CHECK_STR_EQ(norm("::ffff:192.0.2.1"), "::ffff:192.0.2.1");
    for (const char* bad : {"", "256.0.0.1", "1.2.3", "1.2.3.4.5", "01.2.3.4", "1.2.3.4 ",
                            "a.b.c.d", "2001:db8::1::2", "[::1]", "fe80::1%3", "12345::",
                            "localhost", "1.2.3.4/24"}) {
        if (norm(bad) != "(refused)") {
            std::printf("    accepted: '%s'\n", bad);
            CHECK(false);
        }
    }
    net::IpAddress a;
    CHECK(net::parse_ip("10.1.2.3", &a) && a.family() == net::IpAddress::Family::v4);
    CHECK(a.bytes()[0] == 10 && a.bytes()[3] == 3 && a.bytes()[4] == 0);
    CHECK(net::parse_ip("::1", &a) && a.family() == net::IpAddress::Family::v6);
    CHECK(a.bytes()[15] == 1);
}

TEST_CASE("core.net_address_mapped") {
    net::IpAddress a;
    CHECK(net::parse_ip("::ffff:10.1.2.3", &a));
    const net::IpAddress u = a.unmapped();
    CHECK(u.family() == net::IpAddress::Family::v4);
    CHECK_STR_EQ(u.to_string(), "10.1.2.3");
    // Other IPv6 addresses stay as they are.
    CHECK(net::parse_ip("2001:db8::1", &a));
    CHECK(a.unmapped() == a);
    // An IPv4 peer on a dual-stack socket matches IPv4 ranges.
    CHECK(in("10.1.2.0/24", "::ffff:10.1.2.3"));
    CHECK(!in("10.1.3.0/24", "::ffff:10.1.2.3"));
}

TEST_CASE("core.net_address_sockaddr") {
    sockaddr_in v4 = {};
    v4.sin_family = AF_INET;
    v4.sin_port = htons(4855);
    v4.sin_addr.s_addr = htonl(0xC0000201);  // 192.0.2.1
    CHECK_STR_EQ(net::endpoint_to_string(reinterpret_cast<sockaddr*>(&v4)), "192.0.2.1:4855");
    CHECK_STR_EQ(net::from_sockaddr(reinterpret_cast<sockaddr*>(&v4)).to_string(), "192.0.2.1");
    sockaddr_in6 v6 = {};
    v6.sin6_family = AF_INET6;
    v6.sin6_port = htons(50000);
    v6.sin6_addr.s6_addr[15] = 1;
    CHECK_STR_EQ(net::endpoint_to_string(reinterpret_cast<sockaddr*>(&v6)), "[::1]:50000");
    // Mapped IPv4 is shown as IPv4.
    std::memset(&v6.sin6_addr, 0, sizeof v6.sin6_addr);
    v6.sin6_addr.s6_addr[10] = 0xFF;
    v6.sin6_addr.s6_addr[11] = 0xFF;
    v6.sin6_addr.s6_addr[12] = 127;
    v6.sin6_addr.s6_addr[15] = 1;
    CHECK_STR_EQ(net::endpoint_to_string(reinterpret_cast<sockaddr*>(&v6)), "127.0.0.1:50000");
}

TEST_CASE("core.net_address_ranges") {
    CHECK(range_ok("10.1.2.0/24"));
    CHECK(range_ok("10.1.2.3"));
    CHECK(range_ok("0.0.0.0/0"));
    CHECK(range_ok("fd00::/8"));
    CHECK(range_ok("::1"));
    CHECK(range_ok("::/0"));
    CHECK(range_ok("10.1.2.3/32"));
    CHECK(range_ok("2001:db8::/32"));
    net::IpRange r;
    std::string why;
    CHECK(!net::parse_range("10.1.2.3/24", &r, &why));
    CHECK(why.find("host bits") != std::string::npos);
    CHECK(!net::parse_range("10.1.2.0/33", &r, &why));
    CHECK(why.find("prefix") != std::string::npos);
    CHECK(!net::parse_range("fd00::/129", &r, &why));
    CHECK(!net::parse_range("10.1.2.0/", &r, &why));
    CHECK(!net::parse_range("10.1.2.0/x", &r, &why));
    CHECK(!net::parse_range("/24", &r, &why));
    CHECK(!net::parse_range("plant-host", &r, &why));
    CHECK(!net::parse_range("10.1.2.0/024", &r, &why));

    CHECK(in("10.1.2.0/24", "10.1.2.0"));
    CHECK(in("10.1.2.0/24", "10.1.2.255"));
    CHECK(!in("10.1.2.0/24", "10.1.3.0"));
    CHECK(in("10.0.0.0/8", "10.255.1.1"));
    CHECK(in("10.1.2.3", "10.1.2.3"));
    CHECK(!in("10.1.2.3", "10.1.2.4"));
    CHECK(in("0.0.0.0/0", "203.0.113.9"));
    CHECK(!in("0.0.0.0/0", "::1"));          // IPv4 range never matches IPv6
    CHECK(in("fd00::/8", "fd12:3456::1"));
    CHECK(!in("fd00::/8", "fe80::1"));
    CHECK(in("10.1.2.128/25", "10.1.2.200"));
    CHECK(!in("10.1.2.128/25", "10.1.2.100"));
    CHECK(in("2001:db8:aa00::/40", "2001:db8:aaff::1"));
    CHECK(!in("2001:db8:aa00::/40", "2001:db8:ab00::1"));
    CHECK(net::parse_range("10.1.2.0/24", &r, &why));
    CHECK_STR_EQ(r.to_string(), "10.1.2.0/24");
}

TEST_CASE("core.net_address_host_names") {
    for (const char* good : {"plant-host", "scada01.site.example", "a", "A1-b2.C3",
                             "xn--nxasmq6b.example", "localhost"}) {
        if (!net::is_host_name(good)) {
            std::printf("    refused: '%s'\n", good);
            CHECK(false);
        }
    }
    const std::string label63(63, 'a');
    CHECK(net::is_host_name(label63 + ".example"));
    CHECK(!net::is_host_name(std::string(64, 'a') + ".example"));
    std::string long_name;
    while (long_name.size() < 250) {
        long_name += "abcdefghi.";
    }
    long_name += "abcd";  // 254 characters
    CHECK(!net::is_host_name(long_name));
    for (const char* bad : {"", "-plant", "plant-", "plant..host", ".plant", "plant host",
                            "plant_host", "plänt", "10.1.2.3", "::1", "host:4855"}) {
        if (net::is_host_name(bad)) {
            std::printf("    accepted: '%s'\n", bad);
            CHECK(false);
        }
    }
    CHECK(net::is_valid_address("10.1.2.3"));
    CHECK(net::is_valid_address("2001:db8::1"));
    CHECK(net::is_valid_address("plant-host"));
    CHECK(!net::is_valid_address(""));
    CHECK(!net::is_valid_address("plant host"));
    CHECK(!net::is_valid_address("10.1.2.0/24"));
}

TEST_CASE("core.net_allow_list") {
    net::AllowList list;
    std::string why;
    CHECK(net::AllowList::parse({"10.1.2.0/24", "192.0.2.7", "fd00::/8"}, &list, &why));
    net::IpAddress a;
    CHECK(net::parse_ip("10.1.2.9", &a) && list.admits(a));
    CHECK(net::parse_ip("192.0.2.7", &a) && list.admits(a));
    CHECK(net::parse_ip("192.0.2.8", &a) && !list.admits(a));
    CHECK(net::parse_ip("fd00::5", &a) && list.admits(a));
    CHECK(net::parse_ip("::ffff:10.1.2.9", &a) && list.admits(a));
    CHECK(net::parse_ip("127.0.0.1", &a) && !list.admits(a));
    // Empty list: nobody admitted. Changed by the owner's decision of
    // 8 December 2026 (docs/adr/OWNER-REPLY-2026-12-08.md, item 3); it was
    // "everything admitted" (provisional, WP-1.2).
    net::AllowList empty;
    CHECK(empty.empty() && !empty.admits(a));
    CHECK(net::parse_ip("::1", &a) && !empty.admits(a));
    // A bad entry is named.
    CHECK(!net::AllowList::parse({"10.1.2.0/24", "10.1.2.3/24"}, &list, &why));
    CHECK(why.find("10.1.2.3/24") != std::string::npos);
}
