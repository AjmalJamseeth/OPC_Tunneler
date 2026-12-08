// WP-1.1: configuration store (CFG-001 acceptance: "An invalid file is refused
// with line and reason and the last good one stays active; a kill during save
// leaves a valid file").
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "config_kill_shared.h"
#include "core/config_store.h"
#include "test_files.h"
#include "testrunner.h"

namespace cfg = spancom::config;
using spancom::test::TempDir;

namespace {

const char* const kGood =
    "{\n  \"schema\": 1,\n  \"node\": { \"name\": \"first\", \"role\": \"server-side\" }\n}\n";
const char* const kGood2 =
    "{\n  \"schema\": 1,\n  \"node\": { \"name\": \"second\", \"role\": \"server-side\" }\n}\n";
const char* const kBad =
    "{\n  \"schema\": 1,\n  \"node\": { \"name\": \"third\", \"role\": \"server-side\" },\n"
    "  \"links\": [ { \"name\": \"a\", \"mode\": \"listen\", \"keepalive_ms\": 100 } ]\n}\n";

}  // namespace

TEST_CASE("core.store_load_valid") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, kGood));
    cfg::Store store(path);
    CHECK(!store.has_active());
    const cfg::LoadReport r = store.load();
    CHECK(r.error.ok() && r.changed && !r.used_backup);
    CHECK(store.has_active());
    CHECK(store.active().node_name == "first");
}

TEST_CASE("core.store_missing_file") {
    TempDir dir;
    cfg::Store store(dir.path() + L"\\config.json");
    const cfg::LoadReport r = store.load();
    CHECK(!r.error.ok() && !r.changed);
    CHECK(r.error.code() == spancom::ErrorCode::not_found);
    CHECK(!store.has_active());
}

TEST_CASE("core.store_invalid_keeps_last_good") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, kGood));
    cfg::Store store(path);
    CHECK(store.load().error.ok());

    CHECK(spancom::test::write_all(path, kBad));
    const cfg::LoadReport r = store.load();
    CHECK(!r.changed && !r.used_backup);
    CHECK(r.error.code() == spancom::ErrorCode::validation_error);
    // The message names the file, the line, the field and the reason.
    const std::string m = r.error.message();
    std::printf("    message: %s\n", m.c_str());
    CHECK(m.find("config.json") != std::string::npos);
    CHECK(m.find("line 4,") != std::string::npos);
    CHECK(m.find("links[0].keepalive_ms") != std::string::npos);
    CHECK(m.find("between 250 and 60000 (found 100)") != std::string::npos);
    // The last good configuration is still active.
    CHECK(store.active().node_name == "first");

    // A JSON syntax error is reported the same way.
    CHECK(spancom::test::write_all(path, "{\n  \"schema\": 1,\n}\n"));
    const cfg::LoadReport r2 = store.load();
    CHECK(r2.error.code() == spancom::ErrorCode::validation_error);
    CHECK(r2.error.message().find("line 3, column 1") != std::string::npos);
    CHECK(store.active().node_name == "first");

    // A newer schema has its own code.
    CHECK(spancom::test::write_all(path, "{\"schema\": 7}"));
    CHECK(store.load().error.code() == spancom::ErrorCode::unsupported_version);
    CHECK(store.active().node_name == "first");
}

TEST_CASE("core.store_too_large") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, std::string(4u * 1024u * 1024u + 1u, ' ')));
    cfg::Store store(path);
    const cfg::LoadReport r = store.load();
    CHECK(r.error.code() == spancom::ErrorCode::too_large);
}

TEST_CASE("core.store_save_and_backup") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    cfg::Store store(path);
    cfg::Config c;
    c.node_name = "first";
    CHECK(store.save(c).ok());
    CHECK(spancom::test::exists(path));
    CHECK(!spancom::test::exists(store.temp_path()));
    CHECK(store.active().node_name == "first");
    c.node_name = "second";
    CHECK(store.save(c).ok());
    // The previous file is kept as the backup.
    cfg::Config from_backup;
    cfg::ConfigError e;
    CHECK(cfg::parse(spancom::test::read_all(store.backup_path()), &from_backup, &e));
    CHECK(from_backup.node_name == "first");
    // A fresh store reads what was saved.
    cfg::Store again(path);
    CHECK(again.load().error.ok());
    CHECK(again.active().node_name == "second");
    CHECK(again.active() == c);
}

TEST_CASE("core.store_save_refuses_invalid") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    cfg::Store store(path);
    cfg::Config c;
    c.node_name = "first";
    CHECK(store.save(c).ok());
    const std::string before = spancom::test::read_all(path);
    c.node_name.clear();
    const spancom::Error err = store.save(c);
    CHECK(err.code() == spancom::ErrorCode::validation_error);
    CHECK(err.message().find("node.name") != std::string::npos);
    CHECK(spancom::test::read_all(path) == before);
    CHECK(store.active().node_name == "first");
}

TEST_CASE("core.store_backup_at_startup") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, kBad));
    CHECK(spancom::test::write_all(path + L".bak", kGood2));
    cfg::Store store(path);
    const cfg::LoadReport r = store.load();
    CHECK(r.changed && r.used_backup);
    CHECK(r.error.code() == spancom::ErrorCode::validation_error);
    CHECK(store.active().node_name == "second");
    // Once a configuration is active, the backup is not used again.
    const cfg::LoadReport r2 = store.load();
    CHECK(!r2.changed && !r2.used_backup);
    // Both damaged: nothing active, the error of config.json is reported.
    TempDir dir2;
    const std::wstring p2 = dir2.path() + L"\\config.json";
    CHECK(spancom::test::write_all(p2, kBad));
    CHECK(spancom::test::write_all(p2 + L".bak", "nonsense"));
    cfg::Store s2(p2);
    const cfg::LoadReport r3 = s2.load();
    CHECK(!r3.changed && !r3.used_backup && !s2.has_active());
    CHECK(r3.error.message().find("keepalive_ms") != std::string::npos);
}

TEST_CASE("core.store_ignores_leftover_temp") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, kGood));
    CHECK(spancom::test::write_all(path + L".tmp", "{ half writ"));
    cfg::Store store(path);
    CHECK(store.load().error.ok());
    CHECK(store.active().node_name == "first");
    cfg::Config c = store.active();
    c.node_name = "second";
    CHECK(store.save(c).ok());
    CHECK(!spancom::test::exists(path + L".tmp"));
}

TEST_CASE("core.store_notifies_subscribers") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    CHECK(spancom::test::write_all(path, kGood));
    cfg::Store store(path);
    std::vector<std::string> seen;
    const int id = store.subscribe([&seen, &store](const cfg::Config& c) {
        seen.push_back(c.node_name);
        // The store's lock is not held: reading it again must not deadlock.
        (void)store.active();
    });
    CHECK(store.load().error.ok());
    CHECK(spancom::test::write_all(path, kBad));
    CHECK(!store.load().error.ok());  // refused: no notification
    cfg::Config c;
    c.node_name = "saved";
    CHECK(store.save(c).ok());
    store.unsubscribe(id);
    c.node_name = "unseen";
    CHECK(store.save(c).ok());
    CHECK(seen.size() == 2);
    if (seen.size() == 2) {
        CHECK(seen[0] == "first" && seen[1] == "saved");
    }
}

TEST_CASE("core.store_kill_during_save") {
    // A helper process saves configuration A and B alternately as fast as it
    // can. It is killed at a random moment kKillRounds times (25; 5 in the
    // AddressSanitizer build); after each kill the file must load and be
    // exactly A or B.
    TempDir dir;
    const std::wstring path = dir.path() + L"\\config.json";
    const std::wstring helper = SPANCOM_KILL_HELPER_PATH;
    const cfg::Config a = spancom::test::kill_config(0);
    const cfg::Config b = spancom::test::kill_config(1);
    std::srand(static_cast<unsigned>(GetTickCount64()));
    int saw_a = 0;
    int saw_b = 0;
    for (int round = 0; round < spancom::test::kKillRounds; ++round) {
        std::wstring cmd = L"\"" + helper + L"\" \"" + path + L"\"";
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi = {};
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                            &si, &pi)) {
            std::printf("    cannot start helper %ls (error %lu)\n", helper.c_str(),
                        GetLastError());
            CHECK(false);
            return;
        }
        // Wait until the helper has completed at least two saves, then a
        // random extra time so that the kill lands at a random point.
        const std::wstring ready = path + L".ready";
        for (int i = 0; i < 6000 && !spancom::test::exists(ready); ++i) {  // up to 30 s
            Sleep(5);
        }
        Sleep(static_cast<DWORD>(std::rand() % 400));  // about three save cycles
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(ready.c_str());

        cfg::Store store(path);
        const cfg::LoadReport r = store.load();
        if (!r.error.ok() || r.used_backup) {
            std::printf("    round %d: %s\n", round, r.error.to_string().c_str());
        }
        CHECK(r.error.ok() && !r.used_backup);
        const cfg::Config got = store.active();
        if (got == a) {
            ++saw_a;
        } else if (got == b) {
            ++saw_b;
        } else {
            std::printf("    round %d: file is neither A nor B\n", round);
            CHECK(false);
        }
    }
    std::printf("    %d kills: file was A %d times, B %d times\n", spancom::test::kKillRounds,
                saw_a, saw_b);
    CHECK(saw_a + saw_b == spancom::test::kKillRounds);
}
