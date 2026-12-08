// Stub (WP-1.1 sub-task 2): tests must fail until sub-task 3.
#include "core/log.h"

namespace spancom {

const char* log_level_name(LogLevel) { return ""; }
bool parse_log_level(const std::string&, LogLevel*) { return false; }
std::uint64_t current_time_utc() { return 0; }
std::string format_log_record(const LogRecord&) { return std::string(); }
std::string escape_log_text(const std::string&) { return std::string(); }
void MemoryLogSink::write(const LogRecord&, const std::string&) {}
std::vector<std::string> MemoryLogSink::lines() const { return lines_; }
FileLogSink::FileLogSink(std::wstring path, std::uint64_t max_bytes, unsigned keep)
    : path_(std::move(path)), max_bytes_(max_bytes), keep_(keep), size_(0) {}
Error FileLogSink::open() { return Error(ErrorCode::internal, "stub"); }
void FileLogSink::write(const LogRecord&, const std::string&) {}
void FileLogSink::rotate() {}
Logger::Logger() : level_(LogLevel::error) {}
void Logger::set_level(LogLevel) {}
LogLevel Logger::level() const { return level_; }
bool Logger::enabled(LogLevel) const { return false; }
void Logger::add_sink(std::shared_ptr<LogSink>) {}
void Logger::clear_sinks() {}
void Logger::log(LogLevel, const std::string&, const std::string&) {}

}  // namespace spancom
