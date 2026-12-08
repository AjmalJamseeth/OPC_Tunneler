#include "core/net_address.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstring>

namespace spancom {
namespace net {

namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Strict dotted decimal: four parts 0..255, no leading zeros, digits only.
bool parse_v4(const std::string& text, std::uint8_t (&out)[4]) {
    std::size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (part > 0) {
            if (pos >= text.size() || text[pos] != '.') {
                return false;
            }
            ++pos;
        }
        const std::size_t start = pos;
        unsigned value = 0;
        while (pos < text.size() && is_digit(text[pos]) && pos - start < 3) {
            value = value * 10 + static_cast<unsigned>(text[pos] - '0');
            ++pos;
        }
        const std::size_t len = pos - start;
        if (len == 0 || value > 255 || (len > 1 && text[start] == '0')) {
            return false;
        }
        out[part] = static_cast<std::uint8_t>(value);
    }
    return pos == text.size();
}

bool parse_v6(const std::string& text, std::uint8_t (&out)[16]) {
    if (text.empty() || text.size() > 45) {
        return false;
    }
    // Only hexadecimal digits, colons and the dots of an embedded IPv4 part:
    // no zone identifiers, brackets, prefixes or spaces.
    bool has_colon = false;
    for (char c : text) {
        const bool ok = is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') ||
                        c == ':' || c == '.';
        if (!ok) {
            return false;
        }
        has_colon = has_colon || c == ':';
    }
    if (!has_colon) {
        return false;
    }
    in6_addr a;
    if (inet_pton(AF_INET6, text.c_str(), &a) != 1) {
        return false;
    }
    std::memcpy(out, &a, 16);
    return true;
}

bool parse_prefix(const std::string& text, unsigned max, unsigned* out) {
    if (text.empty() || text.size() > 3 || (text.size() > 1 && text[0] == '0')) {
        return false;
    }
    unsigned v = 0;
    for (char c : text) {
        if (!is_digit(c)) {
            return false;
        }
        v = v * 10 + static_cast<unsigned>(c - '0');
    }
    if (v > max) {
        return false;
    }
    *out = v;
    return true;
}

unsigned width(IpAddress::Family f) { return f == IpAddress::Family::v4 ? 32u : 128u; }

}  // namespace

IpAddress IpAddress::v4(const std::uint8_t (&bytes)[4]) {
    IpAddress a;
    a.family_ = Family::v4;
    std::memcpy(a.bytes_.data(), bytes, 4);
    return a;
}

IpAddress IpAddress::v6(const std::uint8_t (&bytes)[16]) {
    IpAddress a;
    a.family_ = Family::v6;
    std::memcpy(a.bytes_.data(), bytes, 16);
    return a;
}

IpAddress IpAddress::unmapped() const {
    if (family_ != Family::v6) {
        return *this;
    }
    for (int i = 0; i < 10; ++i) {
        if (bytes_[i] != 0) {
            return *this;
        }
    }
    if (bytes_[10] != 0xFF || bytes_[11] != 0xFF) {
        return *this;
    }
    const std::uint8_t v4b[4] = {bytes_[12], bytes_[13], bytes_[14], bytes_[15]};
    return v4(v4b);
}

std::string IpAddress::to_string() const {
    if (family_ == Family::v4) {
        return std::to_string(bytes_[0]) + "." + std::to_string(bytes_[1]) + "." +
               std::to_string(bytes_[2]) + "." + std::to_string(bytes_[3]);
    }
    if (family_ == Family::v6) {
        in6_addr a;
        std::memcpy(&a, bytes_.data(), 16);
        char buf[INET6_ADDRSTRLEN] = {};
        if (inet_ntop(AF_INET6, &a, buf, sizeof buf) != nullptr) {
            return buf;
        }
    }
    return std::string();
}

bool parse_ip(const std::string& text, IpAddress* out) {
    std::uint8_t b4[4];
    if (parse_v4(text, b4)) {
        *out = IpAddress::v4(b4);
        return true;
    }
    std::uint8_t b16[16];
    if (parse_v6(text, b16)) {
        *out = IpAddress::v6(b16);
        return true;
    }
    return false;
}

IpAddress from_sockaddr(const sockaddr* sa) {
    if (sa == nullptr) {
        return IpAddress();
    }
    if (sa->sa_family == AF_INET) {
        const sockaddr_in* in = reinterpret_cast<const sockaddr_in*>(sa);
        std::uint8_t b[4];
        std::memcpy(b, &in->sin_addr, 4);
        return IpAddress::v4(b);
    }
    if (sa->sa_family == AF_INET6) {
        const sockaddr_in6* in6 = reinterpret_cast<const sockaddr_in6*>(sa);
        std::uint8_t b[16];
        std::memcpy(b, &in6->sin6_addr, 16);
        return IpAddress::v6(b);
    }
    return IpAddress();
}

std::string endpoint_to_string(const sockaddr* sa) {
    const IpAddress a = from_sockaddr(sa).unmapped();
    if (a.family() == IpAddress::Family::none) {
        return "(unknown)";
    }
    const unsigned port = ntohs(sa->sa_family == AF_INET
                                    ? reinterpret_cast<const sockaddr_in*>(sa)->sin_port
                                    : reinterpret_cast<const sockaddr_in6*>(sa)->sin6_port);
    if (a.family() == IpAddress::Family::v4) {
        return a.to_string() + ":" + std::to_string(port);
    }
    return "[" + a.to_string() + "]:" + std::to_string(port);
}

IpRange::IpRange(const IpAddress& base, unsigned prefix_bits) : base_(base), prefix_(prefix_bits) {}

bool IpRange::contains(const IpAddress& address) const {
    const IpAddress a = address.unmapped();
    if (a.family() != base_.family() || a.family() == IpAddress::Family::none) {
        return false;
    }
    unsigned bits = prefix_;
    for (std::size_t i = 0; bits > 0; ++i) {
        const unsigned take = bits >= 8 ? 8u : bits;
        const std::uint8_t mask = static_cast<std::uint8_t>(0xFFu << (8u - take));
        if ((a.bytes()[i] & mask) != (base_.bytes()[i] & mask)) {
            return false;
        }
        bits -= take;
    }
    return true;
}

std::string IpRange::to_string() const {
    return base_.to_string() + "/" + std::to_string(prefix_);
}

bool parse_range(const std::string& text, IpRange* out, std::string* reason) {
    const std::size_t slash = text.find('/');
    const std::string addr_text = text.substr(0, slash);
    IpAddress base;
    if (!parse_ip(addr_text, &base)) {
        *reason = "\"" + text + "\" is not an IP address or range (examples: 10.1.2.0/24, "
                  "10.1.2.3, fd00::/8)";
        return false;
    }
    const unsigned max = width(base.family());
    unsigned prefix = max;
    if (slash != std::string::npos && !parse_prefix(text.substr(slash + 1), max, &prefix)) {
        *reason = "\"" + text + "\": the prefix length after '/' must be a number from 0 to " +
                  std::to_string(max);
        return false;
    }
    // Host bits below the prefix must be zero.
    std::uint8_t cleared[16];
    std::memcpy(cleared, base.bytes().data(), 16);
    bool host_bits = false;
    for (unsigned bit = prefix; bit < max; ++bit) {
        const std::uint8_t m = static_cast<std::uint8_t>(0x80u >> (bit % 8));
        if (cleared[bit / 8] & m) {
            host_bits = true;
            cleared[bit / 8] = static_cast<std::uint8_t>(cleared[bit / 8] & ~m);
        }
    }
    if (host_bits) {
        IpAddress fixed;
        if (base.family() == IpAddress::Family::v4) {
            const std::uint8_t b4[4] = {cleared[0], cleared[1], cleared[2], cleared[3]};
            fixed = IpAddress::v4(b4);
        } else {
            fixed = IpAddress::v6(cleared);
        }
        *reason = "\"" + text + "\": the host bits below the prefix are not zero (did you mean " +
                  IpRange(fixed, prefix).to_string() + "?)";
        return false;
    }
    *out = IpRange(base, prefix);
    return true;
}

bool is_host_name(const std::string& text) {
    if (text.empty() || text.size() > 253) {
        return false;
    }
    IpAddress ignored;
    if (parse_ip(text, &ignored)) {
        return false;  // a literal address, not a name
    }
    std::size_t label = 0;
    char prev = '.';
    for (char c : text) {
        if (c == '.') {
            if (label == 0 || prev == '-') {
                return false;
            }
            label = 0;
        } else {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) ||
                            c == '-';
            if (!ok || (label == 0 && c == '-') || ++label > 63) {
                return false;
            }
        }
        prev = c;
    }
    return label > 0 && prev != '-';
}

bool is_valid_address(const std::string& text) {
    IpAddress a;
    return parse_ip(text, &a) || is_host_name(text);
}

bool AllowList::parse(const std::vector<std::string>& entries, AllowList* out,
                      std::string* reason) {
    std::vector<IpRange> ranges;
    for (const std::string& e : entries) {
        IpRange r;
        if (!parse_range(e, &r, reason)) {
            return false;
        }
        ranges.push_back(r);
    }
    *out = AllowList(std::move(ranges));
    return true;
}

bool AllowList::admits(const IpAddress& address) const {
    // Empty: nobody. Every partner address must be listed (owner decision,
    // 8 December 2026; replaces the provisional "empty admits any" of WP-1.2).
    for (const IpRange& r : ranges_) {
        if (r.contains(address)) {
            return true;
        }
    }
    return false;
}

}  // namespace net
}  // namespace spancom
