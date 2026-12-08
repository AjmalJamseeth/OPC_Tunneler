// WP-1.1: errors and results.
#include <string>

#include "core/error.h"
#include "testrunner.h"

using spancom::Error;
using spancom::ErrorCode;
using spancom::Result;

TEST_CASE("core.error_names") {
    CHECK_STR_EQ(spancom::error_code_name(ErrorCode::ok), "ok");
    CHECK_STR_EQ(spancom::error_code_name(ErrorCode::parse_error), "parse_error");
    CHECK_STR_EQ(spancom::error_code_name(ErrorCode::validation_error), "validation_error");
    CHECK_STR_EQ(spancom::error_code_name(ErrorCode::too_large), "too_large");
    CHECK_STR_EQ(spancom::error_code_name(ErrorCode::unsupported_version),
                 "unsupported_version");
    CHECK_STR_EQ(spancom::error_code_name(static_cast<ErrorCode>(9999)), "unknown");
}

TEST_CASE("core.error_to_string") {
    CHECK(Error().ok());
    CHECK_STR_EQ(Error().to_string(), "ok");
    const Error e(ErrorCode::io_error, "cannot open C:\\x.json", 2);
    CHECK(!e.ok());
    CHECK(e.os_error() == 2);
    const std::string text = e.to_string();
    CHECK(text.find("io_error: cannot open C:\\x.json") == 0);
    CHECK(text.find("(Windows error 2: ") != std::string::npos);
    CHECK_STR_EQ(Error(ErrorCode::parse_error, "line 1").to_string(), "parse_error: line 1");
}

TEST_CASE("core.error_os_text") {
    // ERROR_FILE_NOT_FOUND has a system text; it must not end in a line break.
    const std::string text = spancom::format_os_error(2);
    CHECK(!text.empty());
    CHECK(text.back() != '\n' && text.back() != '\r' && text.back() != ' ');
    CHECK_STR_EQ(spancom::format_os_error(0xDEADBEEF), "unknown error");
}

TEST_CASE("core.error_result") {
    Result<int> good(42);
    CHECK(good.ok());
    CHECK(good.value() == 42);
    Result<int> bad(Error(ErrorCode::not_found, "x"));
    CHECK(!bad.ok());
    CHECK(bad.error().code() == ErrorCode::not_found);
    // A success error is a defect: it must not look like a value.
    Result<int> odd{Error()};
    CHECK(!odd.ok());
    CHECK(odd.error().code() == ErrorCode::internal);
    Result<std::string> s(std::string("abc"));
    CHECK_STR_EQ(s.take(), "abc");
}
