#include "link/timer.h"

namespace spancom {
namespace link {

TimerService::TimerService() = default;

TimerService::~TimerService() { stop(); }

void TimerService::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (thread_.joinable()) {
        return;
    }
    stop_ = false;
    thread_ = std::thread([this]() { run(); });
    thread_id_ = thread_.get_id();
}

void TimerService::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!thread_.joinable()) {
            return;
        }
        stop_ = true;
        due_.clear();
        index_.clear();
    }
    cv_.notify_all();
    thread_.join();
}

TimerService::TimerId TimerService::schedule(std::uint32_t delay_ms, std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    const TimerId id = next_id_++;
    const Clock::time_point when = Clock::now() + std::chrono::milliseconds(delay_ms);
    Entry e;
    e.id = id;
    e.fn = std::move(fn);
    due_.insert(std::make_pair(when, std::move(e)));
    index_[id] = when;
    cv_.notify_all();
    return id;
}

bool TimerService::cancel_without_wait(TimerId id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return remove_locked(id);
}

bool TimerService::remove_locked(TimerId id) {
    auto it = index_.find(id);
    if (it == index_.end()) {
        return false;
    }
    auto range = due_.equal_range(it->second);
    for (auto d = range.first; d != range.second; ++d) {
        if (d->second.id == id) {
            due_.erase(d);
            break;
        }
    }
    index_.erase(it);
    return true;
}

bool TimerService::cancel(TimerId id) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto it = index_.find(id);
    if (it != index_.end()) {
        auto range = due_.equal_range(it->second);
        for (auto d = range.first; d != range.second; ++d) {
            if (d->second.id == id) {
                due_.erase(d);
                break;
            }
        }
        index_.erase(it);
        return true;
    }
    // Running now: wait for the end, unless this is the callback itself.
    if (running_ == id && std::this_thread::get_id() != thread_id_) {
        cv_.wait(lock, [this, id] { return running_ != id; });
    }
    return false;
}

std::uint64_t TimerService::now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
            .count());
}

void TimerService::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        if (due_.empty()) {
            cv_.wait(lock);
            continue;
        }
        const Clock::time_point when = due_.begin()->first;
        if (Clock::now() < when) {
            cv_.wait_until(lock, when);
            continue;
        }
        Entry e = std::move(due_.begin()->second);
        due_.erase(due_.begin());
        index_.erase(e.id);
        running_ = e.id;
        lock.unlock();
        e.fn();  // no lock held while the callback runs
        e.fn = nullptr;  // release what it captured before reporting the end
        lock.lock();
        running_ = 0;
        cv_.notify_all();
    }
}

}  // namespace link
}  // namespace spancom
