// WP-5.2 setup program tests (PLT-006, CFG-009, TC-603; ADR-0045). The real
// spancom-setup.exe is run silently in test mode: the "Programs and
// Features" entry under the current user (/TESTREG), the Start-menu entry in
// a test folder (/MENU=), no service (/NOSERVICE), its own data folder
// (/DATA=). The service steps run as administrator in manual.setup_* and in
// the lab run.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/config_store.h"
#include "core/text.h"
#include "core/version.h"
#include "setup/setup.h"
#include "test_files.h"
#include "testrunner.h"

namespace st = spancom::setup;
using spancom::test::exists;
using spancom::test::read_all;
using spancom::test::write_all;

namespace {

// A folder under %TEMP%, removed with everything in it afterwards.
class Folder {
public:
    explicit Folder(const wchar_t* name) {
        wchar_t base[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, base);
        path_ = std::wstring(base) + L"spancom-setup-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + name;
    }
    ~Folder() { remove_tree(path_); }
    const std::wstring& path() const { return path_; }
    static void remove_tree(const std::wstring& p) {
        std::wstring from = p;
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_NO_UI;
        SHFileOperationW(&op);
    }

private:
    std::wstring path_;
};

// The test's install: program folder, data folder, Start-menu folder, log.
struct Place {
    Folder dir{L"prog"};
    Folder data{L"data"};
    Folder menu{L"menu"};
    Folder logs{L"log"};
    Place() { CreateDirectoryW(logs.path().c_str(), nullptr); }
    std::wstring log() const { return logs.path() + L"\\setup.log"; }
    std::wstring switches() const {
        return L"/S /TESTREG /NOSERVICE /D=\"" + dir.path() + L"\" /DATA=\"" + data.path() + L"\" /MENU=\"" +
               menu.path() + L"\" /LOG=\"" + log() + L"\"";
    }
    ~Place() { RegDeleteTreeW(HKEY_CURRENT_USER, st::kUninstallKey); }
};

// Runs a program and returns its exit code; prints the setup log after it.
DWORD run(const std::wstring& exe, const std::wstring& args, const std::wstring& log = std::wstring()) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        std::printf("    cannot start %s (Windows error %lu)\n", spancom::to_utf8(exe).c_str(), GetLastError());
        return 0xFFFFFFFFu;
    }
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 0xFFFFFFFFu;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    std::printf("    %s %s -> %lu\n", spancom::to_utf8(exe.substr(exe.rfind(L'\\') + 1)).c_str(),
                spancom::to_utf8(args).c_str(), code);
    if (!log.empty()) {
        const std::string text = read_all(log);
        std::size_t s = 0;
        while (s < text.size()) {
            const std::size_t e = text.find('\n', s);
            std::printf("      | %s\n", text.substr(s, e == std::string::npos ? e : e - s).c_str());
            s = e == std::string::npos ? text.size() : e + 1;
        }
    }
    return code;
}

std::wstring reg_text(const wchar_t* name) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, st::kUninstallKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) !=
        ERROR_SUCCESS) {
        return std::wstring();
    }
    return buf;
}

bool reg_exists() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, st::kUninstallKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

// The files a setup program of this build carries.
std::vector<std::pair<std::wstring, std::wstring>> expected_files() {
    std::vector<std::pair<std::wstring, std::wstring>> f = {
        {L"spancom.exe", SPANCOM_EXE_PATH},
        {L"spancom-cfg.exe", SPANCOM_CFG_PATH},
        {L"licences\\mbedtls-LICENSE.txt", SPANCOM_SOURCE_DIR L"/third_party/mbedtls/LICENSE"},
        {L"licences\\tf-psa-crypto-LICENSE.txt", SPANCOM_SOURCE_DIR L"/third_party/mbedtls/tf-psa-crypto/LICENSE"},
    };
    if (std::string(spancom::version::variant()) == "modern") {
        f.push_back({L"spancom-com32.exe", SPANCOM_COM32_HELPER_PATH});
    }
    return f;
}

std::string valid_config() {
    spancom::config::Config c;
    c.node_name = "node-setup";
    c.role = spancom::config::Role::server_side;
    spancom::config::Link l;
    l.name = "to-client";
    l.mode = spancom::config::LinkMode::listen;
    l.allow = std::vector<std::string>{"127.0.0.0/8"};
    l.port = 4855;
    c.links.push_back(l);
    return spancom::config::to_json(c);
}

}  // namespace

TEST_CASE("setup.payload_round_trip") {
    // The payload built into the setup program lists every file of its build
    // and unpacks byte-identical.
    const std::string zip = read_all(SPANCOM_PAYLOAD_PATH);
    CHECK(!zip.empty());
    spancom::Result<std::vector<st::PackedFile>> files = st::read_zip(zip);
    CHECK(files.ok());
    if (!files.ok()) {
        std::printf("    %s\n", files.error().to_string().c_str());
        return;
    }
    for (const st::PackedFile& f : files.value()) std::printf("    %s (%zu bytes)\n", f.name.c_str(), f.data.size());
    const auto want = expected_files();
    CHECK(files.value().size() == want.size());
    for (const auto& w : want) {
        std::string name = spancom::to_utf8(w.first);
        for (char& c : name) {
            if (c == '\\') c = '/';
        }
        bool same = false;
        for (const st::PackedFile& f : files.value()) {
            if (f.name == name) same = f.data == read_all(w.second);
        }
        if (!same) std::printf("    missing or different: %s\n", name.c_str());
        CHECK(same);
    }
}

TEST_CASE("setup.zip_reader_refuses_damage") {
    const std::string zip = read_all(SPANCOM_PAYLOAD_PATH);
    CHECK(zip.size() > 1000);
    // One byte of the first file's data changed: its CRC no longer matches.
    std::string bad = zip;
    bad[200] = static_cast<char>(bad[200] ^ 0x55);
    spancom::Result<std::vector<st::PackedFile>> r = st::read_zip(bad);
    CHECK(!r.ok());
    if (!r.ok()) std::printf("    changed byte: %s\n", r.error().to_string().c_str());
    // Cut short.
    r = st::read_zip(zip.substr(0, zip.size() / 2));
    CHECK(!r.ok());
    if (!r.ok()) std::printf("    cut short: %s\n", r.error().to_string().c_str());
    CHECK(!st::read_zip(std::string()).ok());
    CHECK(st::crc32("123456789") == 0xCBF43926u);  // the standard check value
}

TEST_CASE("setup.switches") {
    st::Options o;
    std::string problem;
    CHECK(st::parse_switches({L"/S", L"/D=C:\\x y", L"/CONFIG=c.json", L"/NOSERVICE", L"/ACCOUNT=.\\svc"}, &o,
                             &problem));
    CHECK(o.silent && o.no_service && o.mode == st::Options::Mode::install);
    CHECK(o.dir == L"C:\\x y");
    CHECK(o.config == L"c.json");
    CHECK(o.account == L".\\svc");
    o = st::Options();
    CHECK(st::parse_switches({L"/uninstall", L"/s", L"/KEEPDATA"}, &o, &problem));
    CHECK(o.mode == st::Options::Mode::uninstall && o.silent && o.keep_data);
    o = st::Options();
    CHECK(st::parse_switches({L"/PORTABLE", L"/D=x"}, &o, &problem));
    CHECK(o.mode == st::Options::Mode::portable);
    CHECK(!st::parse_switches({L"/BOGUS"}, &o, &problem));
    std::printf("    /BOGUS: %s\n", problem.c_str());
    CHECK(problem.find("/BOGUS") != std::string::npos);
    CHECK(!st::parse_switches({L"/D="}, &o, &problem));
    CHECK(!st::parse_switches({L"/PORTABLE"}, &o, &problem));  // a portable unpack needs /D=
    CHECK(!st::parse_switches({L"/KEEPDATA"}, &o, &problem));  // only with /UNINSTALL
    CHECK(st::usage_text().find("/CONFIG=") != std::string::npos);
    Folder logs(L"log");
    CreateDirectoryW(logs.path().c_str(), nullptr);
    CHECK(run(SPANCOM_SETUP_PATH, L"/S /BOGUS /LOG=\"" + logs.path() + L"\\s.log\"", logs.path() + L"\\s.log") ==
          static_cast<DWORD>(st::kUsage));
    CHECK(st::default_folder().find(L"SpanCOM OPC Tunneler") != std::wstring::npos);
    CHECK(st::default_data_folder().find(L"SpanCOM OPC Tunneler") != std::wstring::npos);
}

TEST_CASE("setup.install_into_folder") {
    Place p;
    CHECK(run(SPANCOM_SETUP_PATH, p.switches(), p.log()) == static_cast<DWORD>(st::kOk));
    for (const auto& w : expected_files()) {
        const bool same = read_all(p.dir.path() + L"\\" + w.first) == read_all(w.second);
        if (!same) std::printf("    not installed as built: %s\n", spancom::to_utf8(w.first).c_str());
        CHECK(same);
    }
    CHECK(read_all(p.dir.path() + L"\\spancom-setup.exe") == read_all(SPANCOM_SETUP_PATH));  // the uninstaller
    CHECK(exists(p.dir.path() + L"\\install.lst"));
    std::printf("    entry: %ls %ls in %ls\n", reg_text(L"DisplayName").c_str(), reg_text(L"DisplayVersion").c_str(),
                reg_text(L"InstallLocation").c_str());
    CHECK(reg_text(L"DisplayName") == L"SpanCOM OPC Tunneler");
    CHECK(reg_text(L"DisplayVersion") == spancom::from_utf8(spancom::version::number()));
    CHECK(reg_text(L"InstallLocation") == p.dir.path());
    CHECK(reg_text(L"UninstallString").find(L"/UNINSTALL") != std::wstring::npos);
    CHECK(reg_text(L"QuietUninstallString").find(L"/S") != std::wstring::npos);
    CHECK(reg_text(L"DataFolder") == p.data.path());
    CHECK(exists(p.menu.path() + L"\\SpanCOM OPC Tunneler.lnk"));
    // The installed command line works.
    CHECK(run(p.dir.path() + L"\\spancom.exe", L"version") == 0);
}

TEST_CASE("setup.silent_with_configuration") {
    // CFG-009: the configuration file is checked and imported. A broken file
    // fails before anything is installed.
    Folder cfg(L"cfg");
    CreateDirectoryW(cfg.path().c_str(), nullptr);
    {
        Place p;
        CHECK(write_all(cfg.path() + L"\\broken.json", "{ \"schema\": 1, \"node\": "));
        CHECK(run(SPANCOM_SETUP_PATH, p.switches() + L" /CONFIG=\"" + cfg.path() + L"\\broken.json\"", p.log()) ==
              static_cast<DWORD>(st::kFailed));
        CHECK(read_all(p.log()).find("broken.json") != std::string::npos);
        CHECK(!exists(p.dir.path()));
        CHECK(!reg_exists());
    }
    Place p;
    CHECK(write_all(cfg.path() + L"\\site.json", valid_config()));
    CHECK(run(SPANCOM_SETUP_PATH, p.switches() + L" /CONFIG=\"" + cfg.path() + L"\\site.json\"", p.log()) ==
          static_cast<DWORD>(st::kOk));
    spancom::config::Config c;
    spancom::config::ConfigError ce;
    CHECK(spancom::config::parse(read_all(p.data.path() + L"\\config.json"), &c, &ce));
    CHECK_STR_EQ(c.node_name, "node-setup");
}

TEST_CASE("setup.upgrade_keeps_data") {
    Place p;
    CHECK(run(SPANCOM_SETUP_PATH, p.switches(), p.log()) == static_cast<DWORD>(st::kOk));
    // An older version: its entry, a file it had that this one does not,
    // and the node's data.
    HKEY k = nullptr;
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, st::kUninstallKey, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS);
    const wchar_t old[] = L"0.0.1";
    if (k != nullptr) {
        RegSetValueExW(k, L"DisplayVersion", 0, REG_SZ, reinterpret_cast<const BYTE*>(old), sizeof old);
        RegCloseKey(k);
    }
    CHECK(write_all(p.dir.path() + L"\\old-part.dll", "old"));
    CHECK(write_all(p.dir.path() + L"\\install.lst", read_all(p.dir.path() + L"\\install.lst") + "old-part.dll\n"));
    CreateDirectoryW((p.data.path() + L"\\identity").c_str(), nullptr);
    CHECK(write_all(p.data.path() + L"\\config.json", valid_config()));
    CHECK(write_all(p.data.path() + L"\\identity\\node.key", "key bytes"));
    CHECK(write_all(p.data.path() + L"\\licence.lic", "licence"));
    // A file the user put there himself.
    CHECK(write_all(p.dir.path() + L"\\notes.txt", "mine"));
    CHECK(run(SPANCOM_SETUP_PATH, p.switches(), p.log()) == static_cast<DWORD>(st::kOk));
    CHECK(read_all(p.log()).find("0.0.1") != std::string::npos);  // the log names the upgrade
    CHECK(reg_text(L"DisplayVersion") == spancom::from_utf8(spancom::version::number()));
    CHECK(!exists(p.dir.path() + L"\\old-part.dll"));
    CHECK(read_all(p.dir.path() + L"\\notes.txt") == "mine");
    CHECK(read_all(p.data.path() + L"\\config.json") == valid_config());
    CHECK(read_all(p.data.path() + L"\\identity\\node.key") == "key bytes");
    CHECK(read_all(p.data.path() + L"\\licence.lic") == "licence");
}

TEST_CASE("setup.uninstall_leaves_nothing") {
    // TC-603: uninstall leaves nothing except what the user chose to keep.
    Place p;
    Folder cfg(L"cfg");
    CreateDirectoryW(cfg.path().c_str(), nullptr);
    CHECK(write_all(cfg.path() + L"\\site.json", valid_config()));
    CHECK(run(SPANCOM_SETUP_PATH, p.switches() + L" /CONFIG=\"" + cfg.path() + L"\\site.json\"", p.log()) ==
          static_cast<DWORD>(st::kOk));
    CHECK(exists(p.data.path() + L"\\config.json"));
    const DWORD code = run(p.dir.path() + L"\\spancom-setup.exe",
                           L"/UNINSTALL /S /TESTREG /LOG=\"" + p.log() + L"\"", p.log());
    CHECK(code == static_cast<DWORD>(st::kOk));
    std::printf("    program folder %s, data folder %s, entry %s, menu entry %s\n",
                exists(p.dir.path()) ? "LEFT" : "gone", exists(p.data.path()) ? "LEFT" : "gone",
                reg_exists() ? "LEFT" : "gone", exists(p.menu.path() + L"\\SpanCOM OPC Tunneler.lnk") ? "LEFT" : "gone");
    CHECK(!exists(p.dir.path()));
    CHECK(!exists(p.data.path()));
    CHECK(!reg_exists());
    CHECK(!exists(p.menu.path() + L"\\SpanCOM OPC Tunneler.lnk"));
}

TEST_CASE("setup.uninstall_keeps_data") {
    Place p;
    CHECK(run(SPANCOM_SETUP_PATH, p.switches(), p.log()) == static_cast<DWORD>(st::kOk));
    CreateDirectoryW(p.data.path().c_str(), nullptr);
    CHECK(write_all(p.data.path() + L"\\config.json", valid_config()));
    const DWORD code = run(p.dir.path() + L"\\spancom-setup.exe",
                           L"/UNINSTALL /S /KEEPDATA /TESTREG /LOG=\"" + p.log() + L"\"", p.log());
    CHECK(code == static_cast<DWORD>(st::kOk));
    CHECK(!exists(p.dir.path()));
    CHECK(!reg_exists());
    CHECK(read_all(p.data.path() + L"\\config.json") == valid_config());
}

TEST_CASE("setup.portable") {
    // PLT-006: unpack only; no entry, no Start-menu entry, no service.
    Place p;
    CHECK(run(SPANCOM_SETUP_PATH, L"/S /PORTABLE /D=\"" + p.dir.path() + L"\" /MENU=\"" + p.menu.path() +
                                      L"\" /TESTREG /LOG=\"" + p.log() + L"\"",
              p.log()) == static_cast<DWORD>(st::kOk));
    for (const auto& w : expected_files()) CHECK(read_all(p.dir.path() + L"\\" + w.first) == read_all(w.second));
    CHECK(!reg_exists());
    CHECK(!exists(p.menu.path() + L"\\SpanCOM OPC Tunneler.lnk"));
    CHECK(!exists(p.dir.path() + L"\\spancom-setup.exe"));
    CHECK(run(p.dir.path() + L"\\spancom.exe", L"version") == 0);
}

namespace {

bool hklm_entry() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, st::kUninstallKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

// 1: the service exists; 0: it does not; -1: cannot tell.
int product_service() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm == nullptr) return -1;
    SC_HANDLE s = OpenServiceW(scm, L"SpanComTunneler", SERVICE_QUERY_STATUS);
    const int found = s != nullptr ? 1 : 0;
    if (s != nullptr) CloseServiceHandle(s);
    CloseServiceHandle(scm);
    return found;
}

}  // namespace

TEST_CASE("manual.setup_as_administrator") {
    // TC-603 with administrator rights (tests/service/run-as-service.cmd and
    // the lab run): the real "Programs and Features" entry and the service,
    // installed with a configuration, started, upgraded and removed.
    if (product_service() != 0 || hklm_entry()) {
        std::printf("    SpanCOM OPC Tunneler is installed on this computer (or the service cannot be queried):\n"
                    "    this test does not touch a real installation. Nothing checked.\n");
        CHECK(product_service() == 0 && !hklm_entry());
        return;
    }
    Folder dir(L"prog");
    Folder data(L"data");
    Folder menu(L"menu");
    Folder cfg(L"cfg");
    CreateDirectoryW(cfg.path().c_str(), nullptr);
    CHECK(write_all(cfg.path() + L"\\site.json", valid_config()));
    const std::wstring log = cfg.path() + L"\\setup.log";
    const std::wstring common = L"/S /D=\"" + dir.path() + L"\" /DATA=\"" + data.path() + L"\" /MENU=\"" + menu.path() +
                                L"\" /LOG=\"" + log + L"\"";
    CHECK(run(SPANCOM_SETUP_PATH, common + L" /CONFIG=\"" + cfg.path() + L"\\site.json\"", log) ==
          static_cast<DWORD>(st::kOk));
    CHECK(hklm_entry());
    CHECK(product_service() == 1);
    CHECK(run(dir.path() + L"\\spancom.exe", L"service status") == 0);
    // Upgrade over itself: the service is stopped, replaced and started again.
    CHECK(run(SPANCOM_SETUP_PATH, common, log) == static_cast<DWORD>(st::kOk));
    CHECK(read_all(log).find("upgrading from version") != std::string::npos);
    CHECK(product_service() == 1);
    // Uninstall: service, entry, programs and data gone.
    CHECK(run(dir.path() + L"\\spancom-setup.exe", L"/UNINSTALL /S /LOG=\"" + log + L"\"", log) ==
          static_cast<DWORD>(st::kOk));
    std::printf("    after uninstall: service %s, entry %s, programs %s, data %s\n",
                product_service() == 0 ? "gone" : "LEFT", hklm_entry() ? "LEFT" : "gone",
                exists(dir.path()) ? "LEFT" : "gone", exists(data.path()) ? "LEFT" : "gone");
    CHECK(product_service() == 0);
    CHECK(!hklm_entry());
    CHECK(!exists(dir.path()));
    CHECK(!exists(data.path()));
}
