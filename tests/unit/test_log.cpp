// WP-1.1: logging base.
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/text.h"
#include "test_files.h"
#include "testrunner.h"

using spancom::LogLevel;
using spancom::LogRecord;

TEST_CASE("core.log_level_names") {
    LogLevel l = LogLevel::error;
    CHECK(spancom::parse_log_level("trace", &l) && l == LogLevel::trace);
    CHECK(spancom::parse_log_level("warning", &l) && l == LogLevel::warning);
    CHECK(spancom::parse_log_level("info", &l) && l == LogLevel::info);
    CHECK(!spancom::parse_log_level("INFO", &l));
    CHECK(!spancom::parse_log_level("warn", &l));
    CHECK(!spancom::parse_log_level("", &l));
    CHECK_STR_EQ(spancom::log_level_name(LogLevel::debug), "debug");
}

TEST_CASE("core.log_format") {
    // 2026-12-08 10:15:30.123 UTC as FILETIME.
    SYSTEMTIME st = {};
    st.wYear = 2026;
    st.wMonth = 12;
    st.wDay = 8;
    st.wHour = 10;
    st.wMinute = 15;
    st.wSecond = 30;
    st.wMilliseconds = 123;
    FILETIME ft = {};
    CHECK(SystemTimeToFileTime(&st, &ft) != 0);
    LogRecord r;
    r.time_utc = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    r.level = LogLevel::warning;
    r.thread_id = 4321;
    r.component = "config";
    r.message = "loaded";
    CHECK_STR_EQ(spancom::format_log_record(r),
                 "2026-12-08T10:15:30.123Z WARNING [  4321] config: loaded");
    r.level = LogLevel::info;
    r.thread_id = 7;
    CHECK_STR_EQ(spancom::format_log_record(r),
                 "2026-12-08T10:15:30.123Z INFO    [     7] config: loaded");
}

TEST_CASE("core.log_escapes_control_characters") {
    CHECK_STR_EQ(spancom::escape_log_text("a\r\nb\tc"), "a\\r\\nb\\tc");
    CHECK_STR_EQ(spancom::escape_log_text(std::string("x\x01y\x7Fz", 5)), "x\\x01y\\x7Fz");
    CHECK_STR_EQ(spancom::escape_log_text("back\\slash"), "back\\\\slash");
    // UTF-8 passes unchanged (U+00E9, U+20AC).
    CHECK_STR_EQ(spancom::escape_log_text("caf\xC3\xA9 \xE2\x82\xAC"), "caf\xC3\xA9 \xE2\x82\xAC");
    // A forged second record cannot appear: the whole line stays one line.
    LogRecord r;
    r.component = "peer";
    r.message = "x\n2026-01-01T00:00:00.000Z ERROR   [     1] fake: y";
    const std::string line = spancom::format_log_record(r);
    CHECK(line.find('\n') == std::string::npos);
    CHECK(line.find('\r') == std::string::npos);
}

TEST_CASE("core.log_level_filter") {
    spancom::Logger logger;
    auto sink = std::make_shared<spancom::MemoryLogSink>();
    logger.add_sink(sink);
    CHECK(logger.level() == LogLevel::info);
    logger.debug("t", "hidden");
    logger.info("t", "shown");
    logger.error("t", "also shown");
    logger.set_level(LogLevel::trace);
    CHECK(logger.enabled(LogLevel::trace));
    logger.debug("t", "now shown");
    const auto lines = sink->lines();
    CHECK(lines.size() == 3);
    if (lines.size() == 3) {
        CHECK(lines[0].find("INFO    [") != std::string::npos);
        CHECK(lines[0].find("t: shown") != std::string::npos);
        CHECK(lines[1].find("ERROR   [") != std::string::npos);
        CHECK(lines[2].find("DEBUG   [") != std::string::npos);
    }
}

TEST_CASE("core.log_file_rotation") {
    spancom::test::TempDir dir;
    const std::wstring path = dir.path() + L"\\service.log";
    {
        spancom::Logger logger;
        auto sink = std::make_shared<spancom::FileLogSink>(path, 1000, 2);
        CHECK(sink->open().ok());
        logger.add_sink(sink);
        // Each line is about 100 bytes: 40 lines need several rotations.
        for (int i = 0; i < 40; ++i) {
            logger.info("rot", "line " + std::to_string(i) + " " + std::string(40, 'x'));
        }
    }
    const std::string current = spancom::test::read_all(path);
    const std::string old1 = spancom::test::read_all(path + L".1");
    const std::string old2 = spancom::test::read_all(path + L".2");
    CHECK(!current.empty());
    CHECK(!old1.empty());
    CHECK(!old2.empty());
    CHECK(!spancom::test::exists(path + L".3"));
    CHECK(current.size() <= 1000);
    CHECK(old1.size() <= 1000);
    // The newest line is in the current file; lines end in CRLF.
    CHECK(current.find("line 39 ") != std::string::npos);
    CHECK(current.size() >= 2 && current.substr(current.size() - 2) == "\r\n");
    // No line is split between files.
    CHECK(old1.substr(old1.size() - 2) == "\r\n");
}

// ---------------------------------------------------------------- WP-4.6

namespace {

// A sink that holds its first write until released, to fill the queue.
class GateSink : public spancom::LogSink {
public:
    void write(const LogRecord&, const std::string& line) override {
        std::unique_lock<std::mutex> lock(m_);
        entered_ = true;
        cv_.notify_all();
        cv_.wait(lock, [this] { return open_; });
        lines_.push_back(line);
    }
    void wait_entered() {
        std::unique_lock<std::mutex> lock(m_);
        cv_.wait_for(lock, std::chrono::seconds(5), [this] { return entered_; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(m_);
        open_ = true;
        cv_.notify_all();
    }
    std::vector<std::string> lines() {
        std::lock_guard<std::mutex> lock(m_);
        return lines_;
    }

private:
    std::mutex m_;
    std::condition_variable cv_;
    bool entered_ = false;
    bool open_ = false;
    std::vector<std::string> lines_;
};

LogRecord record(const std::string& text, LogLevel level = LogLevel::info) {
    LogRecord r;
    r.time_utc = spancom::current_time_utc();
    r.level = level;
    r.thread_id = GetCurrentThreadId();
    r.component = "test";
    r.message = text;
    return r;
}

}  // namespace

TEST_CASE("core.log_async_sink_order_and_overflow") {
    auto gate = std::make_shared<GateSink>();
    {
        spancom::AsyncLogSink sink(gate, 10);
        const LogRecord first = record("line 0");
        sink.write(first, spancom::format_log_record(first));
        gate->wait_entered();  // the writer holds line 0; the queue is empty
        for (int i = 1; i <= 14; ++i) {
            const LogRecord r = record("line " + std::to_string(i));
            sink.write(r, spancom::format_log_record(r));
        }
        std::printf("    dropped while the writer was held: %llu\n",
                    static_cast<unsigned long long>(sink.dropped()));
        CHECK(sink.dropped() == 4);
        gate->release();
        sink.flush();  // the queue empties; the next line has room for the report
        const LogRecord last = record("after");
        sink.write(last, spancom::format_log_record(last));
        sink.flush();
        const std::vector<std::string> lines = gate->lines();
        CHECK(lines.size() == 13);  // lines 0 to 10, the report, "after"
        if (lines.size() == 13) {
            for (int i = 0; i <= 10; ++i) CHECK(lines[i].find("line " + std::to_string(i)) != std::string::npos);
            std::printf("    report: %s\n", lines[11].c_str());
            CHECK(lines[11].find("4 log lines were dropped") != std::string::npos);
            CHECK(lines[12].find("after") != std::string::npos);
        }
    }
}

TEST_CASE("core.log_event_log_sink") {
    // Written to the Application log and read back.
    char unique[64];
    std::snprintf(unique, sizeof unique, "spancom test %lu-%llu", GetCurrentProcessId(),
                  static_cast<unsigned long long>(GetTickCount64()));
    {
        spancom::EventLogSink sink(L"SpanCOM OPC Tunneler");
        const LogRecord r = record(unique, LogLevel::warning);
        sink.write(r, spancom::format_log_record(r));
        const LogRecord quiet = record(std::string(unique) + " info", LogLevel::info);
        sink.write(quiet, spancom::format_log_record(quiet));  // not an event: info outside "service"
    }
    bool found = false;
    bool found_info = false;
    HANDLE h = OpenEventLogW(nullptr, L"Application");
    CHECK(h != nullptr);
    std::vector<BYTE> buf(64 * 1024);
    int records = 0;
    while (h != nullptr && records < 500) {
        DWORD read = 0;
        DWORD needed = 0;
        if (!ReadEventLogW(h, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ, 0, buf.data(),
                           static_cast<DWORD>(buf.size()), &read, &needed)) {
            break;
        }
        for (DWORD off = 0; off < read;) {
            const EVENTLOGRECORD* e = reinterpret_cast<const EVENTLOGRECORD*>(buf.data() + off);
            const wchar_t* text = reinterpret_cast<const wchar_t*>(buf.data() + off + e->StringOffset);
            if (e->NumStrings > 0) {
                const std::string t = spancom::to_utf8(text);
                if (t.find(std::string(unique) + " info") != std::string::npos) {
                    found_info = true;
                } else if (t.find(unique) != std::string::npos) {
                    found = true;
                    std::printf("    found: event %lu, type %u\n", e->EventID & 0xFFFF, e->EventType);
                    CHECK((e->EventID & 0xFFFF) == 2);
                    CHECK(e->EventType == EVENTLOG_WARNING_TYPE);
                }
            }
            ++records;
            off += e->Length;
        }
        if (found) break;
    }
    if (h != nullptr) CloseEventLog(h);
    CHECK(found);
    CHECK(!found_info);
}
