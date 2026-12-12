// Logging base (M-02; DGN-002 groundwork). One line per record:
//
//   2026-12-08T10:15:30.123Z INFO    [  4321] config: loaded C:\...\config.json
//
// Messages may contain text from a peer or an OPC server, so control
// characters are escaped (\n, \r, \t, \xNN; a backslash becomes \\) and a record can never look like
// two lines. The Windows event log and the trace follow in Phase 4.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.h"
#include "core/unique_handle.h"

namespace spancom {

enum class LogLevel : int { error = 0, warning = 1, info = 2, debug = 3, trace = 4 };

// "error", "warning", "info", "debug", "trace".
const char* log_level_name(LogLevel level);
// Accepts exactly the names above. Returns false for anything else.
bool parse_log_level(const std::string& text, LogLevel* level);

struct LogRecord {
    std::uint64_t time_utc = 0;   // Windows FILETIME: 100 ns since 1601-01-01 UTC
    LogLevel level = LogLevel::info;
    std::uint32_t thread_id = 0;
    std::string component;        // short module name, for example "config"
    std::string message;          // UTF-8
};

// The current time as a FILETIME value.
std::uint64_t current_time_utc();

// The record as one line without a line break, in the format shown above.
std::string format_log_record(const LogRecord& record);

// Escapes control characters (below 0x20, and 0x7F) so that the text stays on
// one line. Printable ASCII and UTF-8 sequences pass unchanged.
std::string escape_log_text(const std::string& text);

class LogSink {
public:
    virtual ~LogSink() = default;
    // line is format_log_record(record), without a line break.
    virtual void write(const LogRecord& record, const std::string& line) = 0;
};

// Keeps lines in memory; for tests and for the support bundle.
class MemoryLogSink : public LogSink {
public:
    void write(const LogRecord& record, const std::string& line) override;
    std::vector<std::string> lines() const;

private:
    mutable std::mutex mutex_;
    std::vector<std::string> lines_;
};

// Appends lines (UTF-8, CRLF) to a file. When the next line would take the
// file over max_bytes, the file is rotated: name.<keep> is deleted,
// name.N becomes name.N+1, name becomes name.1, and a new file is started.
// keep is the number of old files kept (0: the file is simply restarted).
class FileLogSink : public LogSink {
public:
    FileLogSink(std::wstring path, std::uint64_t max_bytes, unsigned keep);
    FileLogSink(const FileLogSink&) = delete;
    FileLogSink& operator=(const FileLogSink&) = delete;

    // Opens (or creates) the file for appending.
    Error open();
    void write(const LogRecord& record, const std::string& line) override;

private:
    void rotate();

    std::mutex mutex_;
    std::wstring path_;
    std::uint64_t max_bytes_;
    unsigned keep_;
    UniqueHandle file_;
    std::uint64_t size_;
};

// Hands lines to one writer thread (Part 2, 5.2; WP-4.6, ADR-0038), so that
// no caller waits for the disk. At most max_lines wait; beyond that lines
// are dropped and counted, and the next line written to the target is
// preceded by a record saying how many were lost.
class AsyncLogSink : public LogSink {
public:
    AsyncLogSink(std::shared_ptr<LogSink> target, std::size_t max_lines = 10000);
    ~AsyncLogSink() override;  // writes what is waiting, then stops
    AsyncLogSink(const AsyncLogSink&) = delete;
    AsyncLogSink& operator=(const AsyncLogSink&) = delete;
    void write(const LogRecord& record, const std::string& line) override;
    // Waits until every line handed over so far has been written.
    void flush();
    std::uint64_t dropped() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

// The Windows Application event log (DGN-002, ADR-0038): records of level
// warning and error, and records of the component "service" (start and
// stop). Event IDs: 1 error, 2 warning, 3 information.
class EventLogSink : public LogSink {
public:
    explicit EventLogSink(const std::wstring& source);
    ~EventLogSink() override;
    EventLogSink(const EventLogSink&) = delete;
    EventLogSink& operator=(const EventLogSink&) = delete;
    void write(const LogRecord& record, const std::string& line) override;

private:
    void* handle_;  // HANDLE from RegisterEventSourceW; null when unavailable
};

// Thread-safe. Records below the level are dropped before formatting.
class Logger {
public:
    Logger();

    void set_level(LogLevel level);
    LogLevel level() const;
    bool enabled(LogLevel level) const;

    void add_sink(std::shared_ptr<LogSink> sink);
    void clear_sinks();

    void log(LogLevel level, const std::string& component, const std::string& message);
    void error(const std::string& component, const std::string& message) {
        log(LogLevel::error, component, message);
    }
    void warning(const std::string& component, const std::string& message) {
        log(LogLevel::warning, component, message);
    }
    void info(const std::string& component, const std::string& message) {
        log(LogLevel::info, component, message);
    }
    void debug(const std::string& component, const std::string& message) {
        log(LogLevel::debug, component, message);
    }

private:
    mutable std::mutex mutex_;
    LogLevel level_;
    std::vector<std::shared_ptr<LogSink>> sinks_;
};

}  // namespace spancom
