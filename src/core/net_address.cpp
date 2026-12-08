// Stub (WP-1.2 sub-task 2): tests must fail until sub-task 3.
#include "core/net_address.h"

namespace spancom {
namespace net {

IpAddress IpAddress::v4(const std::uint8_t (&)[4]) { return IpAddress(); }
IpAddress IpAddress::v6(const std::uint8_t (&)[16]) { return IpAddress(); }
IpAddress IpAddress::unmapped() const { return *this; }
std::string IpAddress::to_string() const { return std::string(); }
bool parse_ip(const std::string&, IpAddress*) { return false; }
IpAddress from_sockaddr(const sockaddr*) { return IpAddress(); }
std::string endpoint_to_string(const sockaddr*) { return std::string(); }
IpRange::IpRange(const IpAddress& base, unsigned prefix_bits) : base_(base), prefix_(prefix_bits) {}
bool IpRange::contains(const IpAddress&) const { return false; }
std::string IpRange::to_string() const { return std::string(); }
bool parse_range(const std::string&, IpRange*, std::string*) { return false; }
bool is_host_name(const std::string&) { return false; }
bool is_valid_address(const std::string&) { return false; }
bool AllowList::parse(const std::vector<std::string>&, AllowList*, std::string*) { return false; }
bool AllowList::admits(const IpAddress&) const { return false; }

}  // namespace net
}  // namespace spancom
