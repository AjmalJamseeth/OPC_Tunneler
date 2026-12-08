// Timer service (M-05): one thread runs callbacks at their due time. Used for
// keep-alives, link-loss detection and reconnect delays. Callbacks must be
// short and must not wait for the network or COM.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace spancom {
namespace link {

class TimerService {
public:
    typedef std::uint64_t TimerId;

    TimerService();
    ~TimerService();  // stops; pending timers are dropped
    TimerService(const TimerService&) = delete;
    TimerService& operator=(const TimerService&) = delete;

    void start();
    void stop();

    // Runs fn once, delay_ms from now. Returns an identifier for cancel().
    TimerId schedule(std::uint32_t delay_ms, std::function<void()> fn);

    // After cancel() returns, the callback will not start. If it is running
    // at that moment on the timer thread, cancel() waits for it to finish,
    // unless cancel() is called from that callback. Returns true when the
    // timer was still pending.
    bool cancel(TimerId id);
    // As cancel(), but never waits: a callback running at that moment may
    // still finish after this returns.
    bool cancel_without_wait(TimerId id);

    // Milliseconds of a steady clock, for measuring.
    static std::uint64_t now_ms();

private:
    void run();
    bool remove_locked(TimerId id);

    typedef std::chrono::steady_clock Clock;
    struct Entry {
        TimerId id;
        std::function<void()> fn;
    };

    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> due_;
    std::map<TimerId, Clock::time_point> index_;
    TimerId next_id_ = 1;
    TimerId running_ = 0;
    std::thread::id thread_id_;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace link
}  // namespace spancom
