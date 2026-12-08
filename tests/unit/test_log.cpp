// WP-1.1: logging base.
#include <windows.h>

#include <memory>
#include <string>

#include "core/log.h"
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
