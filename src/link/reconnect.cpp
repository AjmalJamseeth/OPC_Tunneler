// Stub (WP-1.5 sub-task 2): tests must fail until sub-task 3.
#include "link/reconnect.h"

namespace spancom {
namespace link {

std::uint32_t nominal_delay_ms(std::uint32_t, std::uint32_t, unsigned) { return 0; }
ReconnectPolicy::ReconnectPolicy(std::uint32_t first_ms, std::uint32_t max_ms, std::uint32_t seed)
    : first_ms_(first_ms), max_ms_(max_ms), rng_(seed) {}
std::uint32_t ReconnectPolicy::next_delay_ms(bool) { return 0; }

}  // namespace link
}  // namespace spancom
