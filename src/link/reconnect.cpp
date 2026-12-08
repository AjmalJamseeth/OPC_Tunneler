#include "link/reconnect.h"

namespace spancom {
namespace link {

std::uint32_t nominal_delay_ms(std::uint32_t first_ms, std::uint32_t max_ms, unsigned n) {
    std::uint64_t d = first_ms;
    for (unsigned i = 0; i < n && d < max_ms; ++i) {
        d *= 2;
    }
    return static_cast<std::uint32_t>(d < max_ms ? d : max_ms);
}

ReconnectPolicy::ReconnectPolicy(std::uint32_t first_ms, std::uint32_t max_ms, std::uint32_t seed)
    : first_ms_(first_ms), max_ms_(max_ms < first_ms ? first_ms : max_ms), rng_(seed) {}

std::uint32_t ReconnectPolicy::next_delay_ms(bool authentication_failure) {
    const std::uint32_t base =
        authentication_failure ? max_ms_ : nominal_delay_ms(first_ms_, max_ms_, attempt_);
    ++attempt_;
    // ±20 % spread, so that many nodes do not reconnect at the same moment.
    std::uniform_real_distribution<double> spread(0.8, 1.2);
    return static_cast<std::uint32_t>(base * spread(rng_));
}

}  // namespace link
}  // namespace spancom
