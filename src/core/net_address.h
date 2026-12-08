// IP addresses, address ranges, host names and the allow-list (M-03 rules,
// kept in the core library because the configuration validation needs them).
// Text forms: RFC 4291, 2.2 (IPv6); RFC 4632, 3.1 (prefix notation);
// RFC 1123, 2.1 (host names).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct sockaddr;

namespace spancom {
namespace net {

class IpAddress {
public:
    enum class Family { none, v4, v6 };

    IpAddress() = default;
    static IpAddress v4(const std::uint8_t (&bytes)[4]);
    static IpAddress v6(const std::uint8_t (&bytes)[16]);

    Family family() const { return family_; }
    // 4 or 16 bytes in network order; the rest is zero.
    const std::array<std::uint8_t, 16>& bytes() const { return bytes_; }

    // An IPv6 address of the form ::ffff:a.b.c.d (how an IPv4 peer appears on
    // a dual-stack socket) becomes the IPv4 address a.b.c.d; others unchanged.
    IpAddress unmapped() const;

    // "192.0.2.1", "2001:db8::1" (lower case, shortest form).
    std::string to_string() const;

    bool operator==(const IpAddress& o) const {
        return family_ == o.family_ && bytes_ == o.bytes_;
    }

private:
    Family family_ = Family::none;
    std::array<std::uint8_t, 16> bytes_{};
};

// Parses a literal IPv4 or IPv6 address. IPv6 zone identifiers ("%3") and
// brackets are not accepted.
bool parse_ip(const std::string& text, IpAddress* out);

// From a socket address (AF_INET or AF_INET6); family none otherwise.
IpAddress from_sockaddr(const sockaddr* sa);

// "192.0.2.1:4855", "[2001:db8::1]:4855".
std::string endpoint_to_string(const sockaddr* sa);

class IpRange {
public:
    IpRange() = default;
    IpRange(const IpAddress& base, unsigned prefix_bits);

    // True when the address (after unmapped()) is inside the range.
    bool contains(const IpAddress& address) const;
    // "10.1.2.0/24"
    std::string to_string() const;

private:
    IpAddress base_;
    unsigned prefix_ = 0;
};

// "10.1.2.0/24", "10.1.2.3" (= /32), "fd00::/8", "::1" (= /128). Host bits
// below the prefix must be zero ("10.1.2.3/24" is refused: it is usually a
// typing mistake). On failure *reason says why.
bool parse_range(const std::string& text, IpRange* out, std::string* reason);

// Host name syntax (RFC 1123, 2.1): labels of letters, digits and hyphens,
// 1 to 63 characters, not starting or ending with a hyphen, separated by
// dots, 253 characters at most. A literal IP address is not a host name.
bool is_host_name(const std::string& text);

// A link address in the configuration: a literal IP address or a host name.
bool is_valid_address(const std::string& text);

// Source addresses allowed to connect to a listening link (SEC-004).
class AllowList {
public:
    AllowList() = default;
    explicit AllowList(std::vector<IpRange> ranges) : ranges_(std::move(ranges)) {}

    // Builds the list from configuration text. On failure *reason names the
    // entry and the problem.
    static bool parse(const std::vector<std::string>& entries, AllowList* out,
                      std::string* reason);

    // An empty list admits nobody: every partner address must be listed
    // (owner decision, 8 December 2026).
    bool empty() const { return ranges_.empty(); }
    bool admits(const IpAddress& address) const;

private:
    std::vector<IpRange> ranges_;
};

}  // namespace net
}  // namespace spancom
