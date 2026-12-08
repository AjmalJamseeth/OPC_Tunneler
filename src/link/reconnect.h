// Reconnect delays (M-05; Part 2, 5.6 and 6.6): the first delay, doubling up
// to the maximum, each with ±20 % random spread. Back to the first delay after
// the link has been up. After an authentication failure the next delay is the
// maximum ("never retry authentication failures faster than the maximum
// delay", Part 2, 6.6).
#pragma once

#include <cstdint>
#include <random>

namespace spancom {
namespace link {

// The delay before attempt n (0 = after the first failure) without spread:
// min(first × 2^n, max).
std::uint32_t nominal_delay_ms(std::uint32_t first_ms, std::uint32_t max_ms, unsigned n);

class ReconnectPolicy {
public:
    ReconnectPolicy(std::uint32_t first_ms, std::uint32_t max_ms, std::uint32_t seed);

    // The next delay; advances the sequence.
    std::uint32_t next_delay_ms(bool authentication_failure = false);
    // The link was up: start again from the first delay.
    void reset() { attempt_ = 0; }
    unsigned attempt() const { return attempt_; }

private:
    std::uint32_t first_ms_;
    std::uint32_t max_ms_;
    unsigned attempt_ = 0;
    std::mt19937 rng_;
};

}  // namespace link
}  // namespace spancom
