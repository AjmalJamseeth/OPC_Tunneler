#include "security/audit.h"

#include <windows.h>

#include <cstdio>

namespace spancom {
namespace security {

namespace {

std::string escape(const std::string& v) {
    std::string out;
    out.reserve(v.size());
    for (char ch : v) {
        switch (ch) {
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        case '\n': out += "\\n"; break;
        case '\\': out += "\\\\"; break;
        default: out += ch; break;
        }
    }
    return out;
}

HANDLE open_append(const std::wstring& path) {
    // FILE_APPEND_DATA only: every write goes to the end; the file cannot be
    // truncated or overwritten through this handle.
    return CreateFileW(path.c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

}  // namespace

std::string AuditLog::line(const std::string& kind, const Fields& fields) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", t.wYear, t.wMonth, t.wDay, t.wHour,
                  t.wMinute, t.wSecond, t.wMilliseconds);
    std::string out = stamp;
    out += '\t';
    out += escape(kind);
    for (const auto& f : fields) {
        out += '\t';
        out += escape(f.first);
        out += '=';
        out += escape(f.second);
    }
    out += "\r\n";
    return out;
}

bool AuditLog::ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    HANDLE h = open_append(path_);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

bool AuditLog::append(const std::vector<std::string>& lines) {
    std::string all;
    for (const std::string& l : lines) all += l;
    std::lock_guard<std::mutex> lock(mutex_);
    HANDLE h = open_append(path_);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const BOOL ok = WriteFile(h, all.data(), static_cast<DWORD>(all.size()), &put, nullptr);
    const BOOL flushed = ok ? FlushFileBuffers(h) : FALSE;
    CloseHandle(h);
    return ok && flushed && put == all.size();
}

}  // namespace security
}  // namespace spancom
