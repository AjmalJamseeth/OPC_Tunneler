// WP-4.8: support bundle (DGN-005, ADR-0040). Acceptance: the bundle contains
// no key, token or licence secret, scanned here.
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cli/cli.h"
#include "core/config.h"
#include "core/json.h"
#include "core/text.h"
#include "diag/support_bundle.h"
#include "security/secret_store.h"
#include "service_test_util.h"
#include "testrunner.h"

namespace dg = spancom::diag;
using spancom::test::DataRoot;

namespace {

// A reader of stored ZIP entries, independent of the writer: name -> bytes;
// false when a header, size or CRC-32 does not match.
bool read_zip(const std::string& z, std::map<std::string, std::string>* out) {
    auto u16 = [&](std::size_t at) {
        return static_cast<std::uint32_t>(static_cast<unsigned char>(z[at])) |
               static_cast<std::uint32_t>(static_cast<unsigned char>(z[at + 1])) << 8;
    };
    auto u32 = [&](std::size_t at) { return u16(at) | u16(at + 2) << 16; };
    std::size_t at = 0;
    while (at + 30 <= z.size() && u32(at) == 0x04034b50u) {
        const std::uint32_t method = u16(at + 8);
        const std::uint32_t crc = u32(at + 14);
        const std::uint32_t csize = u32(at + 18);
        const std::uint32_t usize = u32(at + 22);
        const std::uint32_t nlen = u16(at + 26);
        const std::uint32_t xlen = u16(at + 28);
        if (method != 0 || csize != usize || at + 30 + nlen + xlen + csize > z.size()) return false;
        const std::string name = z.substr(at + 30, nlen);
        const std::string data = z.substr(at + 30 + nlen + xlen, csize);
        if (dg::crc32(data) != crc) return false;
        (*out)[name] = data;
        at += 30 + nlen + xlen + csize;
    }
    // The central directory follows, then its end record.
    return at + 4 <= z.size() && u32(at) == 0x02014b50u && z.rfind(std::string("PK\x05\x06", 4)) != std::string::npos;
}

int run_cli(const DataRoot& root, std::string* out, std::vector<std::wstring> args) {
    args.push_back(L"--data");
    args.push_back(root.path());
    const int code = spancom::cli::run(args, out);
    std::printf("    cli -> %d\n%s", code, out->c_str());
    return code;
}

std::string token_like(char c) { return std::string(64, c); }

}  // namespace

TEST_CASE("support.zip_round_trip") {
    CHECK(dg::crc32("123456789") == 0xCBF43926u);  // the standard check value of CRC-32
    CHECK(dg::crc32("") == 0);
    DataRoot root;
    const std::wstring path = root.path() + L"\\t.zip";
    std::string big;
    for (int i = 0; i < 100000; ++i) big += static_cast<char>(i * 7);
    {
        dg::ZipWriter w;
        CHECK(w.open(path).ok());
        CHECK(w.add("about.txt", "hello\r\n").ok());
        CHECK(w.add("logs/spancom.log", big).ok());
        CHECK(w.add("empty.txt", "").ok());
        CHECK(w.close().ok());
    }
    const std::string z = spancom::test::read_all(path);
    std::map<std::string, std::string> entries;
    CHECK(read_zip(z, &entries));
    CHECK(entries.size() == 3);
    CHECK(entries["about.txt"] == "hello\r\n");
    CHECK(entries["logs/spancom.log"] == big);
    CHECK(entries.count("empty.txt") == 1 && entries["empty.txt"].empty());
    // Windows' own ZIP reader takes it too: tar.exe, part of Windows 10 and
    // 11 (a separate implementation from the writer and from read_zip).
    const std::wstring dest = root.path() + L"\\out";
    CreateDirectoryW(dest.c_str(), nullptr);
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + path + L"\" -C \"" + dest + L"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    CHECK(CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) !=
          FALSE);
    DWORD code = 1;
    if (pi.hProcess != nullptr) {
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    std::printf("    tar.exe exit code: %lu\n", code);
    CHECK(code == 0);
    CHECK(spancom::test::read_all(dest + L"\\about.txt") == "hello\r\n");
    CHECK(spancom::test::read_all(dest + L"\\logs\\spancom.log") == big);
}

TEST_CASE("support.redaction") {
    const std::string keep = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::string token = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    const std::string text = "fp " + keep + "\ntoken=" + token + " end\nupper " +
                             std::string("0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF") +
                             "\nshort " + std::string(63, 'a') + " long " + std::string(65, 'b') + "\n";
    const std::string r = dg::redact(text, {keep});
    std::printf("%s", r.c_str());
    CHECK(r.find(token) == std::string::npos);
    CHECK(r.find("token=<removed> end") != std::string::npos);
    CHECK(r.find("fp " + keep) != std::string::npos);  // a known fingerprint stays
    // The same fingerprint in capitals is compared in lower case: it stays.
    CHECK(r.find("upper 0123456789ABCDEF") != std::string::npos);
    CHECK(r.find(std::string(63, 'a')) != std::string::npos);  // not 64 digits: left alone
    CHECK(r.find(std::string(65, 'b')) != std::string::npos);
}

TEST_CASE("support.bundle_has_no_secrets") {
    // WP-4.8 acceptance: no key, token or licence secret in the bundle.
    DataRoot root;
    const std::string fp = spancom::test::make_identity(root, "node-a");
    CHECK(!fp.empty());
    const std::string peer = "abcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcd";
    spancom::config::Config c = spancom::test::listen_config("node-a", 4855, peer);
    CHECK(spancom::test::write_config(root, c));
    // An open pairing token (exported).
    std::string out;
    const std::wstring pairing = root.path() + L"\\pairing.json";
    CHECK(run_cli(root, &out,
                  {L"pair", L"export", L"--link", L"to-client", L"--address", L"127.0.0.1", L"--file", pairing}) ==
          0);
    std::string token;
    {
        spancom::json::Value doc;
        spancom::json::ParseError pe;
        if (spancom::json::parse(spancom::test::read_all(pairing), &doc, &pe) && doc.find("token") != nullptr) {
            token = doc.find("token")->as_string();
        }
    }
    CHECK(token.size() == 64);
    // The token in the log and in a crash dump, as if by mistake.
    CreateDirectoryW((root.path() + L"\\data").c_str(), nullptr);
    CreateDirectoryW((root.path() + L"\\data\\logs").c_str(), nullptr);
    CreateDirectoryW((root.path() + L"\\data\\dumps").c_str(), nullptr);
    CHECK(spancom::test::write_all(root.path() + L"\\data\\logs\\spancom.log",
                                   "2026-12-12T10:00:00.000Z INFO    [    1] test: token " + token +
                                       "\r\n2026-12-12T10:00:01.000Z INFO    [    1] test: own " + fp + "\r\n"));
    CHECK(spancom::test::write_all(root.path() + L"\\data\\dumps\\crash.dmp", "MDMP" + token));
    // The key as stored and as loaded.
    const std::string key_file = spancom::test::read_all(root.path() + L"\\identity\\node.key");
    spancom::Result<std::string> key = spancom::security::read_secret_file(root.path() + L"\\identity\\node.key");
    CHECK(key_file.size() >= 64);
    CHECK(key.ok() && key.value().size() >= 64);

    // WP-5.1 (ADR-0040 point 6, ADR-0044 point 9): an installed licence. It
    // holds no secret; the signing key's private half never exists on a
    // node, and the test proves it is not in the bundle.
    const std::string licence = spancom::test::test_licence({fp, peer});
    const std::string signing_key = spancom::test::read_all(SPANCOM_TEST_LICENCE_KEY_FILE);
    const std::size_t priv_at = signing_key.find("private: ");
    if (!licence.empty()) CHECK(spancom::test::write_all(root.path() + L"\\licence.lic", licence));

    const std::wstring zip = root.path() + L"\\bundle.zip";
    CHECK(run_cli(root, &out, {L"support", L"bundle", L"--file", zip}) == 0);
    const std::string z = spancom::test::read_all(zip);
    std::map<std::string, std::string> entries;
    CHECK(read_zip(z, &entries));
    for (const auto& kv : entries) std::printf("    entry %s (%zu bytes)\n", kv.first.c_str(), kv.second.size());
    CHECK(entries.count("about.txt") == 1);
    CHECK(entries.count("config.json") == 1);
    CHECK(entries.count("logs/spancom.log") == 1);
    for (const auto& kv : entries) {
        CHECK(kv.first.find("identity") == std::string::npos);
        CHECK(kv.first.find(".dmp") == std::string::npos);
    }
    // Scanned, the whole file and every entry.
    auto absent = [&](const std::string& secret, const char* what) {
        bool clean = z.find(secret) == std::string::npos;
        for (const auto& kv : entries) clean = clean && kv.second.find(secret) == std::string::npos;
        std::printf("    %s: %s\n", what, clean ? "not in the bundle" : "FOUND");
        return clean;
    };
    CHECK(!token.empty() && absent(token, "pairing token"));
    CHECK(absent(key_file.substr(key_file.size() / 2 - 16, 32), "key file bytes"));
    if (key.ok()) CHECK(absent(key.value().substr(key.value().size() / 2 - 16, 32), "private key bytes"));
    CHECK(absent("MDMP", "crash dump"));
    CHECK(priv_at != std::string::npos);
    if (priv_at != std::string::npos) CHECK(absent(signing_key.substr(priv_at + 9, 64), "licence signing key"));
    CHECK(entries.count("licence.txt") == 1);
    std::printf("%s", entries["licence.txt"].c_str());
    if (!licence.empty()) CHECK(entries["licence.txt"].find("Example plant") != std::string::npos);
    // What support needs is there: the log line with the token removed, this
    // node's and the peer's fingerprints, the system.
    const std::string log = entries["logs/spancom.log"];
    CHECK(log.find("test: token <removed>") != std::string::npos);
    CHECK(log.find("own " + fp) != std::string::npos);
    CHECK(entries["config.json"].find(peer) != std::string::npos);
    const std::string about = entries["about.txt"];
    std::printf("%s", about.c_str());
    CHECK(about.find("Windows") != std::string::npos);
    CHECK(about.find("identity") != std::string::npos);   // listed as left out
    CHECK(about.find("crash.dmp") != std::string::npos);  // listed as left out
}

TEST_CASE("cli.support_bundle") {
    DataRoot root;
    CHECK(spancom::test::write_config(root, spancom::test::listen_config("node-a", 4855, std::string())));
    std::string out;
    CHECK(run_cli(root, &out, {L"support", L"bundle"}) == 0);
    CHECK(out.find("data\\support\\spancom-support-node-a-") != std::string::npos);
    CHECK(out.find(".zip") != std::string::npos);
}
