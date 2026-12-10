// The audit log (M-09; SEC-008, WP-3.2; Part 2, 5.9): append-only, one line
// per record, UTF-8 with CRLF:
//
//   2026-12-11T10:00:00.123Z<TAB>kind<TAB>key=value<TAB>key=value...
//
// Tab, CR, LF and backslash in a value are written as \t, \r, \n and \\, so
// a record is always one line. The file is opened for appending only, for
// each call, and closed again: a file that cannot be written shows at once,
// and nothing can truncate it. Thread-safe.
#pragma once

#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace spancom {
namespace security {

class AuditLog {
public:
    typedef std::vector<std::pair<std::string, std::string>> Fields;

    explicit AuditLog(std::wstring path) : path_(std::move(path)) {}
    AuditLog(const AuditLog&) = delete;
    AuditLog& operator=(const AuditLog&) = delete;

    // One record, with the current time (UTC).
    static std::string line(const std::string& kind, const Fields& fields);

    // Whether the file can be opened for appending now (a write is refused
    // when it cannot, Part 2, 5.9).
    bool ready() const;

    // Appends the records in one go; false when the file could not be
    // opened or written.
    bool append(const std::vector<std::string>& lines);

    const std::wstring& path() const { return path_; }

private:
    std::wstring path_;
    mutable std::mutex mutex_;
};

}  // namespace security
}  // namespace spancom
