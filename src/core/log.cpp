#include "core/log.h"
#include "core/text.h"

#include <windows.h>

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <thread>
#include <utility>

namespace spancom {

const char* log_level_name(LogLevel level) {
    switch (level) {
    case LogLevel::error: return "error";
    case LogLevel::warning: return "warning";
    case LogLevel::info: return "info";
    case LogLevel::debug: return "debug";
    case LogLevel::trace: return "trace";
    }
    return "unknown";
}

bool parse_log_level(const std::string& text, LogLevel* level) {
    static const LogLevel all[] = {LogLevel::error, LogLevel::warning, LogLevel::info,
                                   LogLevel::debug, LogLevel::trace};
    for (LogLevel l : all) {
        if (text == log_level_name(l)) {
            *level = l;
            return true;
        }
    }
    return false;
}

std::uint64_t current_time_utc() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::string escape_log_text(const std::string& text) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\\': out += "\\\\"; break;
        default:
            if (c < 0x20 || c == 0x7F) {
                out += "\\x";
                out += hex[c >> 4];
                out += hex[c & 0x0F];
            } else {
                out += ch;
            }
        }
    }
    return out;
}

std::string format_log_record(const LogRecord& record) {
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(record.time_utc & 0xFFFFFFFFu);
    ft.dwHighDateTime = static_cast<DWORD>(record.time_utc >> 32);
    SYSTEMTIME st = {};
    FileTimeToSystemTime(&ft, &st);
    static const char* const names[] = {"ERROR", "WARNING", "INFO", "DEBUG", "TRACE"};
    const int index = static_cast<int>(record.level);
    const char* name = (index >= 0 && index <= 4) ? names[index] : "?";
    char head[96];
    std::snprintf(head, sizeof head, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ %-7s [%6lu] ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                  st.wMilliseconds, name, static_cast<unsigned long>(record.thread_id));
    std::string line = head;
    line += escape_log_text(record.component);
    line += ": ";
    line += escape_log_text(record.message);
    return line;
}

void MemoryLogSink::write(const LogRecord&, const std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.push_back(line);
}

std::vector<std::string> MemoryLogSink::lines() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_;
}

FileLogSink::FileLogSink(std::wstring path, std::uint64_t max_bytes, unsigned keep)
    : path_(std::move(path)), max_bytes_(max_bytes), keep_(keep), size_(0) {}

namespace {

UniqueHandle open_for_append(const std::wstring& path) {
    // FILE_SHARE_DELETE lets the sink rename the file while a reader has it open.
    return UniqueHandle(CreateFileW(path.c_str(), FILE_APPEND_DATA,
                                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr));
}

std::wstring numbered(const std::wstring& path, unsigned n) {
    return path + L"." + std::to_wstring(n);
}

}  // namespace

Error FileLogSink::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    file_ = open_for_append(path_);
    if (!file_.valid()) {
        return last_os_error(ErrorCode::io_error, "cannot open the log file");
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file_.get(), &size)) {
        return last_os_error(ErrorCode::io_error, "cannot read the size of the log file");
    }
    size_ = static_cast<std::uint64_t>(size.QuadPart);
    return Error::success();
}

void FileLogSink::rotate() {
    file_.reset();
    if (keep_ == 0) {
        DeleteFileW(path_.c_str());
    } else {
        DeleteFileW(numbered(path_, keep_).c_str());
        for (unsigned n = keep_ - 1; n >= 1; --n) {
            MoveFileExW(numbered(path_, n).c_str(), numbered(path_, n + 1).c_str(),
                        MOVEFILE_REPLACE_EXISTING);
        }
        MoveFileExW(path_.c_str(), numbered(path_, 1).c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    file_ = open_for_append(path_);
    size_ = 0;
    if (file_.valid()) {
        LARGE_INTEGER size = {};
        if (GetFileSizeEx(file_.get(), &size)) {
            size_ = static_cast<std::uint64_t>(size.QuadPart);  // non-zero if a rename failed
        }
    }
}

void FileLogSink::write(const LogRecord&, const std::string& line) {
    const std::string bytes = line + "\r\n";
    std::lock_guard<std::mutex> lock(mutex_);
    if (size_ > 0 && size_ + bytes.size() > max_bytes_) {
        rotate();
    }
    if (!file_.valid()) {
        return;  // nowhere to write; logging must never stop the service
    }
    DWORD put = 0;
    if (WriteFile(file_.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &put, nullptr)) {
        size_ += put;
    }
}

Logger::Logger() : level_(LogLevel::info) {}

void Logger::set_level(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    level_ = level;
}

LogLevel Logger::level() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return level_;
}

bool Logger::enabled(LogLevel level) const {
    return static_cast<int>(level) <= static_cast<int>(this->level());
}

void Logger::add_sink(std::shared_ptr<LogSink> sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    sinks_.push_back(std::move(sink));
}

void Logger::clear_sinks() {
    std::lock_guard<std::mutex> lock(mutex_);
    sinks_.clear();
}

void Logger::log(LogLevel level, const std::string& component, const std::string& message) {
    std::vector<std::shared_ptr<LogSink>> sinks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (static_cast<int>(level) > static_cast<int>(level_)) {
            return;
        }
        sinks = sinks_;
    }
    LogRecord record;
    record.time_utc = current_time_utc();
    record.level = level;
    record.thread_id = GetCurrentThreadId();
    record.component = component;
    record.message = message;
    const std::string line = format_log_record(record);
    // Sinks lock themselves; the logger's lock is not held while they write.
    for (const auto& sink : sinks) {
        sink->write(record, line);
    }
}

// ---------------------------------------------------------------- WP-4.6

struct AsyncLogSink::State {
    std::shared_ptr<LogSink> target;
    std::size_t max_lines = 10000;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::pair<LogRecord, std::string>> queue;
    std::uint64_t dropped = 0;  // in total
    std::uint64_t pending = 0;  // since the last report
    bool busy = false;          // the writer is writing a line
    bool stop = false;
    std::thread thread;

    void run() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            cv.wait(lock, [this] { return stop || !queue.empty(); });
            if (queue.empty()) return;  // stopping, and everything is written
            std::pair<LogRecord, std::string> next = std::move(queue.front());
            queue.pop_front();
            busy = true;
            lock.unlock();
            target->write(next.first, next.second);  // the disk, outside the lock
            lock.lock();
            busy = false;
            cv.notify_all();
        }
    }
};

AsyncLogSink::AsyncLogSink(std::shared_ptr<LogSink> target, std::size_t max_lines)
    : state_(std::make_shared<State>()) {
    state_->target = std::move(target);
    state_->max_lines = max_lines < 2 ? 2 : max_lines;
    std::shared_ptr<State> st = state_;
    state_->thread = std::thread([st] { st->run(); });
}

AsyncLogSink::~AsyncLogSink() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop = true;
    }
    state_->cv.notify_all();
    if (state_->thread.joinable()) state_->thread.join();
}

void AsyncLogSink::write(const LogRecord& record, const std::string& line) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    State& st = *state_;
    if (st.stop) return;
    const std::size_t need = st.pending > 0 ? 2 : 1;
    if (st.queue.size() + need > st.max_lines) {
        ++st.dropped;
        ++st.pending;
        return;
    }
    if (st.pending > 0) {
        LogRecord r;
        r.time_utc = current_time_utc();
        r.level = LogLevel::warning;
        r.thread_id = GetCurrentThreadId();
        r.component = "log";
        r.message = std::to_string(st.pending) + " log lines were dropped (the log writer could not keep up)";
        st.queue.emplace_back(r, format_log_record(r));
        st.pending = 0;
    }
    st.queue.emplace_back(record, line);
    st.cv.notify_all();
}

void AsyncLogSink::flush() {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->cv.wait(lock, [this] { return state_->queue.empty() && !state_->busy; });
}

std::uint64_t AsyncLogSink::dropped() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->dropped;
}

EventLogSink::EventLogSink(const std::wstring& source)
    : handle_(RegisterEventSourceW(nullptr, source.c_str())) {}

EventLogSink::~EventLogSink() {
    if (handle_ != nullptr) DeregisterEventSource(static_cast<HANDLE>(handle_));
}

void EventLogSink::write(const LogRecord& record, const std::string& line) {
    (void)line;
    if (handle_ == nullptr) return;
    WORD type = EVENTLOG_INFORMATION_TYPE;
    DWORD id = 3;
    if (record.level == LogLevel::error) {
        type = EVENTLOG_ERROR_TYPE;
        id = 1;
    } else if (record.level == LogLevel::warning) {
        type = EVENTLOG_WARNING_TYPE;
        id = 2;
    } else if (record.component != "service") {
        return;  // only warnings, errors, and the service's start and stop (ADR-0038)
    }
    const std::wstring text = from_utf8(record.component + ": " + escape_log_text(record.message));
    LPCWSTR strings[1] = {text.c_str()};
    ReportEventW(static_cast<HANDLE>(handle_), type, 0, id, nullptr, 1, 0, strings, nullptr);
}

}  // namespace spancom
