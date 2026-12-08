#include "core/error.h"

#include <windows.h>

namespace spancom {

const char* error_code_name(ErrorCode code) {
    switch (code) {
    case ErrorCode::ok: return "ok";
    case ErrorCode::invalid_argument: return "invalid_argument";
    case ErrorCode::not_found: return "not_found";
    case ErrorCode::access_denied: return "access_denied";
    case ErrorCode::io_error: return "io_error";
    case ErrorCode::too_large: return "too_large";
    case ErrorCode::parse_error: return "parse_error";
    case ErrorCode::validation_error: return "validation_error";
    case ErrorCode::unsupported_version: return "unsupported_version";
    case ErrorCode::internal: return "internal";
    }
    return "unknown";
}

std::string Error::to_string() const {
    if (ok()) {
        return "ok";
    }
    std::string s = error_code_name(code_);
    if (!message_.empty()) {
        s += ": ";
        s += message_;
    }
    if (os_error_ != 0) {
        s += " (Windows error " + std::to_string(os_error_) + ": " + format_os_error(os_error_) +
             ")";
    }
    return s;
}

std::string format_os_error(std::uint32_t os_error) {
    // English (United States) first, then the system's own language.
    const DWORD flags = FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    wchar_t buf[512];
    DWORD n = FormatMessageW(flags, nullptr, os_error, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                             buf, 512, nullptr);
    if (n == 0) {
        n = FormatMessageW(flags, nullptr, os_error, 0, buf, 512, nullptr);
    }
    while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' || buf[n - 1] == L' ')) {
        --n;
    }
    if (n == 0) {
        return "unknown error";
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0,
                                          nullptr, nullptr);
    if (bytes <= 0) {
        return "unknown error";
    }
    std::string out(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), &out[0], bytes, nullptr, nullptr);
    return out;
}

Error last_os_error(ErrorCode code, const std::string& context) {
    const DWORD e = GetLastError();
    return Error(code, context, e);
}

}  // namespace spancom
