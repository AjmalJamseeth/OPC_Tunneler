// WP-3.2: the audit log (SEC-008; Part 2, 5.9).
#include <windows.h>

#include <string>

#include "security/audit.h"
#include "test_files.h"
#include "testrunner.h"

namespace sec = spancom::security;
using spancom::test::TempDir;

TEST_CASE("security.audit_record_format") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\audit.log";
    sec::AuditLog log(path);
    CHECK(log.append({sec::AuditLog::line("write", {{"account", "SITE\\alice"}, {"item", "Tank\t1"},
                                                     {"value", "a\r\nb"}, {"result", "0x00000000"}})}));
    const std::string text = spancom::test::read_all(path);
    // Time first (UTC, ISO 8601 with a Z), then the kind, then key=value
    // fields; tab, CR, LF and backslash escaped, so a record is one line.
    CHECK(text.size() > 26 && text[4] == '-' && text[10] == 'T' && text[23] == 'Z');
    CHECK(text.find("\twrite\taccount=SITE\\\\alice\titem=Tank\\t1\tvalue=a\\r\\nb\tresult=0x00000000\r\n") !=
          std::string::npos);
    CHECK(text.find('\n') == text.size() - 1);  // exactly one line
}

TEST_CASE("security.audit_append_only") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\audit.log";
    sec::AuditLog log(path);
    CHECK(log.append({sec::AuditLog::line("link", {{"state", "up"}})}));
    CHECK(log.append({sec::AuditLog::line("write", {{"item", "A"}}), sec::AuditLog::line("write", {{"item", "B"}})}));
    const std::string text = spancom::test::read_all(path);
    const std::size_t up = text.find("state=up");
    const std::size_t a = text.find("item=A");
    const std::size_t bb = text.find("item=B");
    CHECK(up != std::string::npos && a != std::string::npos && bb != std::string::npos);
    CHECK(up < a && a < bb);
    // A second log object on the same file appends; it never truncates.
    sec::AuditLog again(path);
    CHECK(again.append({sec::AuditLog::line("link", {{"state", "down"}})}));
    CHECK(spancom::test::read_all(path).find("state=up") == up);
}

TEST_CASE("security.audit_unwritable_file_refuses") {
    // TC-212's condition: the audit file cannot be written.
    TempDir dir;
    const std::wstring path = dir.path() + L"\\audit.log";
    sec::AuditLog log(path);
    CHECK(log.ready());
    CHECK(log.append({sec::AuditLog::line("link", {{"state", "up"}})}));
    CHECK(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
    CHECK(!log.ready());
    CHECK(!log.append({sec::AuditLog::line("write", {{"item", "A"}})}));
    CHECK(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);
    CHECK(log.ready());
    CHECK(log.append({sec::AuditLog::line("write", {{"item", "B"}})}));
    const std::string text = spancom::test::read_all(path);
    CHECK(text.find("item=A") == std::string::npos);
    CHECK(text.find("item=B") != std::string::npos);
}
