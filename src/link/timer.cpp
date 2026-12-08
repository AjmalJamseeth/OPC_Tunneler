// Stub (WP-1.5 sub-task 2): tests must fail until sub-task 3.
#include "link/timer.h"

namespace spancom {
namespace link {

TimerService::TimerService() {}
TimerService::~TimerService() {}
void TimerService::start() {}
void TimerService::stop() {}
TimerService::TimerId TimerService::schedule(std::uint32_t, std::function<void()>) { return 0; }
bool TimerService::cancel(TimerId) { return false; }
std::uint64_t TimerService::now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          Clock::now().time_since_epoch())
                                          .count());
}
void TimerService::run() {}

}  // namespace link
}  // namespace spancom
