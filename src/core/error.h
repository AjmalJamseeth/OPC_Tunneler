// Errors and results (M-02). Modules return Error or Result<T> across their
// boundaries; exceptions never leave a module and never cross COM.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace spancom {

enum class ErrorCode : std::uint32_t {
    ok = 0,
    invalid_argument,     // caller passed something unusable
    not_found,            // file, item or name does not exist
    access_denied,        // the operating system refused access
    io_error,             // reading or writing failed
    too_large,            // a size or count limit was exceeded
    parse_error,          // text is not well formed (for example JSON)
    validation_error,     // well formed, but breaks a rule
    unsupported_version,  // written by a newer version of the product
    internal,             // a defect in this program
};

// Stable lower-case name, for logs: "parse_error".
const char* error_code_name(ErrorCode code);

class Error {
public:
    Error() : code_(ErrorCode::ok), os_error_(0) {}
    Error(ErrorCode code, std::string message, std::uint32_t os_error = 0)
        : code_(code), message_(std::move(message)), os_error_(os_error) {}

    static Error success() { return Error(); }

    bool ok() const { return code_ == ErrorCode::ok; }
    ErrorCode code() const { return code_; }
    const std::string& message() const { return message_; }
    // Windows error number (GetLastError), 0 when none.
    std::uint32_t os_error() const { return os_error_; }

    // "parse_error: line 3, column 7: ..." and, with a Windows error number,
    // " (Windows error 5: Access is denied.)".
    std::string to_string() const;

private:
    ErrorCode code_;
    std::string message_;
    std::uint32_t os_error_;
};

// Text of a Windows error number in English where the system has it, without
// the trailing line break. Never empty: unknown numbers give "unknown error".
std::string format_os_error(std::uint32_t os_error);

// Error from GetLastError() with the given code and context message.
Error last_os_error(ErrorCode code, const std::string& context);

// A value or an error. T must be default-constructible and movable.
template <typename T>
class Result {
public:
    Result(T value) : value_(std::move(value)) {}  // NOLINT: implicit by design
    Result(Error error) : error_(std::move(error)) {
        if (error_.ok()) {
            error_ = Error(ErrorCode::internal, "Result built from a success error");
        }
    }

    bool ok() const { return error_.ok(); }
    const Error& error() const { return error_; }
    const T& value() const { return value_; }
    T& value() { return value_; }
    T take() { return std::move(value_); }

private:
    T value_{};
    Error error_;
};

}  // namespace spancom
