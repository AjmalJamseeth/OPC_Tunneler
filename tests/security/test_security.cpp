// WP-1.3: secrets at rest (SEC-010, TC-207) and the node identity.
#include <windows.h>

#include <cstdio>
#include <string>

#include "security/crypto.h"
#include "security/identity.h"
#include "security/secret_store.h"
#include "test_files.h"
#include "testrunner.h"

namespace sec = spancom::security;
using spancom::test::TempDir;

namespace {

bool process_is_elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION e = {};
    DWORD len = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &e, sizeof e, &len);
    CloseHandle(token);
    return ok && e.TokenIsElevated != 0;
}

int count(const std::string& s, const std::string& part) {
    int n = 0;
    for (std::size_t p = s.find(part); p != std::string::npos; p = s.find(part, p + 1)) {
        ++n;
    }
    return n;
}

}  // namespace

TEST_CASE("security.secret_round_trip") {
    const std::string secret("node private key \x01\x02\x00\xFF end", 25);  // 25 characters, one of them a NUL
    auto blob = sec::protect(secret);
    CHECK(blob.ok());
    auto back = sec::unprotect(blob.value());
    CHECK(back.ok() && back.value() == secret);

    TempDir dir;
    const std::wstring path = dir.path() + L"\\node.key";
    auto me = sec::current_account_sid();
    CHECK(me.ok() && me.value().compare(0, 4, "S-1-") == 0);
    CHECK(sec::write_secret_file(path, secret, me.value()).ok());
    auto read = sec::read_secret_file(path);
    if (!read.ok()) {
        std::printf("    %s\n", read.error().to_string().c_str());
    }
    CHECK(read.ok() && read.value() == secret);
    CHECK(!spancom::test::exists(path + L".tmp"));
}

TEST_CASE("security.secret_not_plaintext") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\node.key";
    const std::string secret = "THIS-IS-THE-SECRET-KEY-MATERIAL-0123456789";
    CHECK(sec::write_secret_file(path, secret, sec::current_account_sid().value()).ok());
    const std::string raw = spancom::test::read_all(path);
    CHECK(!raw.empty());
    CHECK(raw.find("THIS-IS-THE-SECRET") == std::string::npos);
}

TEST_CASE("security.secret_tamper_detected") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\node.key";
    CHECK(sec::write_secret_file(path, "secret value", sec::current_account_sid().value()).ok());
    std::string raw = spancom::test::read_all(path);
    CHECK(raw.size() > 40);
    raw[raw.size() / 2] = static_cast<char>(raw[raw.size() / 2] ^ 0x5A);
    // Rewrite in place (the reader has write access through Administrators
    // only when elevated, so write through a fresh file with the same name).
    DeleteFileW(path.c_str());
    CHECK(spancom::test::write_all(path, raw));
    auto r = sec::read_secret_file(path);
    CHECK(!r.ok());
    std::printf("    %s\n", r.error().to_string().c_str());
    // Not a secret file at all.
    CHECK(!sec::unprotect("not a protected blob").ok());
}

TEST_CASE("security.key_file_access_list") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\node.key";
    const std::string me = sec::current_account_sid().value();
    CHECK(sec::write_secret_file(path, "k", me).ok());
    auto acl = sec::file_access_list(path);
    CHECK(acl.ok());
    const std::string a = acl.value();
    std::printf("    access list: %s\n", a.c_str());
    CHECK(a.find("D:P") != std::string::npos);  // protected: nothing inherited
    CHECK(count(a, "(A;") == 3);                 // exactly three entries
    CHECK(a.find(";;;SY)") != std::string::npos);
    CHECK(a.find(";;;BA)") != std::string::npos);
    CHECK(a.find(";;;" + me + ")") != std::string::npos);
    for (const char* broad : {";;;WD)", ";;;AU)", ";;;BU)", ";;;IU)", ";;;S-1-1-0)"}) {
        CHECK(a.find(broad) == std::string::npos);
    }
}

TEST_CASE("security.tc207_key_file_denied_to_standard_user") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\node.key";
    // As installed: readable by the service account (here LocalSystem),
    // SYSTEM and Administrators only.
    const spancom::Error written = sec::write_secret_file(path, "private key", sec::kSidLocalSystem);
    if (!written.ok()) {
        std::printf("    write: %s\n", written.to_string().c_str());
    }
    CHECK(written.ok());
    auto acl = sec::file_access_list(path);
    CHECK(acl.ok());
    std::printf("    access list: %s\n", acl.ok() ? acl.value().c_str() : "?");
    CHECK(acl.ok() && count(acl.value(), "(A;") == 2 &&
          acl.value().find(";;;SY)") != std::string::npos &&
          acl.value().find(";;;BA)") != std::string::npos);
    if (process_is_elevated()) {
        std::printf("    NOTE: this test runs elevated, so Administrators may read the file;\n"
                    "    the access list above is the evidence. Run it from a normal prompt\n"
                    "    to see 'access denied'.\n");
        return;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    const DWORD err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
    }
    std::printf("    standard user opening the key file: error %lu\n", err);
    CHECK(err == ERROR_ACCESS_DENIED);
    CHECK(!sec::read_secret_file(path).ok());
}

TEST_CASE("security.identity_create_save_load") {
    auto created = sec::NodeIdentity::create("plant-gw-1");
    CHECK(created.ok());
    if (!created.ok()) {
        std::printf("    %s\n", created.error().to_string().c_str());
        return;
    }
    auto id = created.take();
    CHECK(id->fingerprint().size() == 64);
    CHECK(id->subject().find("plant-gw-1") != std::string::npos);
    CHECK(sec::sha256_hex(id->certificate_der().data(), id->certificate_der().size()) ==
          id->fingerprint());

    TempDir dir;
    CHECK(id->save(dir.path(), sec::current_account_sid().value()).ok());
    CHECK(spancom::test::exists(dir.path() + L"\\node.key"));
    CHECK(spancom::test::exists(dir.path() + L"\\node.crt"));
    auto loaded = sec::NodeIdentity::load(dir.path());
    if (!loaded.ok()) {
        std::printf("    %s\n", loaded.error().to_string().c_str());
    }
    CHECK(loaded.ok() && loaded.value()->fingerprint() == id->fingerprint());
    CHECK(loaded.ok() && loaded.value()->certificate_der() == id->certificate_der());

    // A certificate that does not belong to the key is refused.
    auto other = sec::NodeIdentity::create("other").take();
    const std::string der(other->certificate_der().begin(), other->certificate_der().end());
    CHECK(spancom::test::write_all(dir.path() + L"\\node.crt", der));
    auto mismatched = sec::NodeIdentity::load(dir.path());
    CHECK(!mismatched.ok());
    if (!mismatched.ok()) {
        std::printf("    %s\n", mismatched.error().to_string().c_str());
        CHECK(mismatched.error().message().find("does not belong") != std::string::npos);
    }
    // Two identities never share a fingerprint.
    CHECK(other->fingerprint() != id->fingerprint());
}

TEST_CASE("security.fingerprint_forms") {
    const std::string plain(64, 'a');
    CHECK(sec::normalise_fingerprint(plain) == plain);
    std::string colon;
    for (int i = 0; i < 32; ++i) {
        colon += (i ? ":" : "");
        colon += "AA";
    }
    CHECK(sec::normalise_fingerprint(colon) == plain);
    CHECK(sec::normalise_fingerprint("abc").empty());
    CHECK(sec::normalise_fingerprint(std::string(63, 'a') + "g").empty());
    // SHA-256 of "abc" (FIPS 180-2, appendix B.1 example).
    const std::string abc = "abc";
    CHECK(sec::sha256_hex(reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}
