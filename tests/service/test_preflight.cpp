// WP-4.3: pre-flight check (CFG-006, TC-503), firewall rule (CFG-005,
// TC-502) and the pairing wizard's steps (CFG-004). ADR-0034.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sddl.h>

#include <cstdio>
#include <string>
#include <vector>

#include "cfgtool/actions.h"
#include "cli/cli.h"
#include "core/config.h"
#include "core/text.h"
#include "diag/preflight.h"
#include "security/pairing.h"
#include "service_test_util.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace cfg = spancom::config;
namespace diag = spancom::diag;
namespace tool = spancom::cfgtool;
using spancom::test::DataRoot;

#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace {

void print(const std::vector<diag::Finding>& f) {
    for (const diag::Finding& x : f) {
        std::printf("    [%s] %s / %s: %s%s%s\n", diag::severity_name(x.severity), x.area.c_str(),
                    x.subject.c_str(), x.detail.c_str(), x.remedy.empty() ? "" : " -> ",
                    x.remedy.c_str());
    }
}

const diag::Finding* find(const std::vector<diag::Finding>& f, const std::string& area,
                          const std::string& subject_part) {
    for (const diag::Finding& x : f) {
        if (x.area == area && x.subject.find(subject_part) != std::string::npos) return &x;
    }
    return nullptr;
}

int run_sim(const wchar_t* arg) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

const wchar_t* const kSimClsid = L"{5E7C1A90-2B4D-4C1E-9F3A-7D61C0A4B215}";
const wchar_t* const kTestAppId = L"{7B1F0C52-3D2E-4F6A-9C41-0E5D2A7B9F13}";

// The test server registered for this user, with its own AppID whose launch
// and access rights name only SYSTEM and Administrators (and, when asked, the
// "interactive user" setting). Removed again at the end.
struct RestrictedSim {
    bool ok = false;
    explicit RestrictedSim(bool interactive) {
        if (run_sim(L"-regserver") != 0) return;
        const std::wstring clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kSimClsid;
        const std::wstring appid_key = std::wstring(L"Software\\Classes\\AppID\\") + kTestAppId;
        PSECURITY_DESCRIPTOR sd = nullptr;
        ULONG size = 0;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;0xb;;;SY)(A;;0xb;;;BA)",
                                                                  SDDL_REVISION_1, &sd, &size)) {
            return;
        }
        HKEY k = nullptr;
        bool good = RegCreateKeyExW(HKEY_CURRENT_USER, appid_key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                                    nullptr) == ERROR_SUCCESS;
        if (good) {
            good = RegSetValueExW(k, L"LaunchPermission", 0, REG_BINARY, static_cast<const BYTE*>(sd), size) ==
                       ERROR_SUCCESS &&
                   RegSetValueExW(k, L"AccessPermission", 0, REG_BINARY, static_cast<const BYTE*>(sd), size) ==
                       ERROR_SUCCESS;
            if (interactive) {
                const wchar_t v[] = L"Interactive User";
                good = good && RegSetValueExW(k, L"RunAs", 0, REG_SZ, reinterpret_cast<const BYTE*>(v), sizeof v) ==
                                   ERROR_SUCCESS;
            }
            RegCloseKey(k);
        }
        LocalFree(sd);
        if (good && RegOpenKeyExW(HKEY_CURRENT_USER, clsid_key.c_str(), 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            good = RegSetValueExW(k, L"AppID", 0, REG_SZ, reinterpret_cast<const BYTE*>(kTestAppId),
                                  static_cast<DWORD>((wcslen(kTestAppId) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
            RegCloseKey(k);
            ok = good;
        }
    }
    ~RestrictedSim() {
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\AppID\\") + kTestAppId).c_str());
        run_sim(L"-unregserver");
    }
};

int cli(const DataRoot& root, std::string* out, std::initializer_list<std::wstring> words) {
    std::vector<std::wstring> args(words.begin(), words.end());
    args.push_back(L"--data");
    args.push_back(root.path());
    std::string text;
    const int code = spancom::cli::run(args, &text);
    std::printf("    spancom ... -> %d\n%s", code, text.c_str());
    if (out != nullptr) *out = text;
    return code;
}

}  // namespace

TEST_CASE("preflight.proxy_stub_registration") {
    // TC-503, second condition: a proxy/stub that is not registered is
    // reported with its remedy. IOPCServer is registered on the build laptop
    // (the facade tests need it).
    const std::vector<diag::NamedIid>& all = diag::opc_interfaces();
    CHECK(all.size() >= 10);
    std::vector<diag::NamedIid> some;
    for (const diag::NamedIid& n : all) {
        if (std::string(n.name) == "IOPCServer") some.push_back(n);
    }
    CHECK_EQ(some.size(), 1u);
    const IID fake = {0x0badf00d, 0x1234, 0x5678, {0x9a, 0xbc, 0xde, 0xf0, 0x12, 0x34, 0x56, 0x78}};
    some.push_back(diag::NamedIid{"IFakeForTest", fake});
    const std::vector<diag::Finding> f = diag::check_proxy_stubs(some);
    print(f);
    const diag::Finding* real = find(f, "OPC components", "IOPCServer");
    const diag::Finding* missing = find(f, "OPC components", "IFakeForTest");
    CHECK(real != nullptr && real->severity == diag::Severity::ok);
    CHECK(missing != nullptr && missing->severity == diag::Severity::problem);
    CHECK(missing != nullptr && missing->remedy.find("Core Components") != std::string::npos);
}

TEST_CASE("preflight.server_access_rights") {
    // TC-503, first condition: a service account without launch and access
    // rights for the OPC server is reported with its remedy; one with rights
    // is ok.
    RestrictedSim sim(false);
    CHECK(sim.ok);
    std::vector<diag::Finding> ns = diag::check_server_access(L"SpanCOM.TestSim.1", "S-1-5-20");
    print(ns);
    CHECK(find(ns, "OPC server", "SpanCOM.TestSim.1") != nullptr);
    bool launch_problem = false;
    for (const diag::Finding& x : ns) {
        if (x.severity == diag::Severity::problem && x.detail.find("launch") != std::string::npos &&
            x.remedy.find("dcomcnfg") != std::string::npos) {
            launch_problem = true;
        }
    }
    CHECK(launch_problem);
    std::vector<diag::Finding> sy = diag::check_server_access(L"SpanCOM.TestSim.1", "S-1-5-18");
    print(sy);
    CHECK(!diag::has_problem(sy));
    // Not installed at all.
    std::vector<diag::Finding> none = diag::check_server_access(L"No.Such.Server.1", "S-1-5-18");
    print(none);
    CHECK(diag::has_problem(none));
    CHECK(!none.empty() && none[0].detail.find("not installed") != std::string::npos);
}

TEST_CASE("preflight.interactive_user_server") {
    RestrictedSim sim(true);
    CHECK(sim.ok);
    std::vector<diag::Finding> f = diag::check_server_access(L"SpanCOM.TestSim.1", "S-1-5-18");
    print(f);
    bool warned = false;
    for (const diag::Finding& x : f) {
        if (x.severity == diag::Severity::warning && x.detail.find("interactive user") != std::string::npos) {
            warned = true;
        }
    }
    CHECK(warned);
}

TEST_CASE("preflight.port_in_use") {
    // TC-503, third condition: a port in use is reported with the program
    // that holds it.
    spancom::transport::WinsockScope winsock;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    CHECK(listen(s, 1) == 0);
    int len = sizeof a;
    getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
    const std::uint16_t port = ntohs(a.sin_port);
    const diag::Finding busy = diag::check_port("to-client", "127.0.0.1", port);
    print({busy});
    CHECK(busy.severity == diag::Severity::problem);
    CHECK(busy.detail.find("spancom_service_tests") != std::string::npos);
    CHECK(!busy.remedy.empty());
    closesocket(s);
    const diag::Finding free_port = diag::check_port("to-client", "127.0.0.1", port);
    print({free_port});
    CHECK(free_port.severity == diag::Severity::ok);
}

TEST_CASE("preflight.clock_and_system") {
    const std::vector<diag::Finding> c = diag::check_clock();
    const std::vector<diag::Finding> s = diag::check_system();
    print(c);
    print(s);
    CHECK(find(c, "Clock", "UTC") != nullptr);
    CHECK(find(c, "Clock", "Windows Time") != nullptr);
    const diag::Finding* os = find(s, "System", "Windows");
    CHECK(os != nullptr && os->detail.find("build") != std::string::npos);
}

TEST_CASE("cli.preflight_and_firewall") {
    spancom::transport::WinsockScope winsock;  // free_port needs it
    DataRoot root;
    std::string out;
    const std::uint16_t port = spancom::test::free_port();
    cfg::Config c = spancom::test::listen_config("node-a", port, std::string());
    cfg::Exposure x;
    x.link = "to-client";
    x.server = "No.Such.Server.1";
    c.exposures.push_back(x);
    CHECK(spancom::test::write_config(root, c));
    // A missing server is a problem: exit code 1, with the remedy.
    CHECK_EQ(cli(root, &out, {L"check", L"preflight"}), 1);
    CHECK(out.find("No.Such.Server.1") != std::string::npos);
    CHECK(out.find("not installed") != std::string::npos);
    CHECK(out.find("problem") != std::string::npos);
    CHECK(out.find("IOPCServer") != std::string::npos);
    // Without the exposure the same computer passes (warnings allowed).
    c.exposures.clear();
    CHECK(spancom::test::write_config(root, c));
    CHECK_EQ(cli(root, &out, {L"check", L"preflight"}), 0);
    // The firewall rule: shown with port and program; not in place here.
    CHECK_EQ(cli(root, &out, {L"check", L"firewall"}), 1);
    CHECK(out.find("netsh advfirewall firewall add rule") != std::string::npos);
    CHECK(out.find("localport=" + std::to_string(port)) != std::string::npos);
    CHECK(out.find("spancom.exe") != std::string::npos);
    CHECK(out.find("remoteip=127.0.0.0/8,::1") != std::string::npos);
    CHECK_EQ(cli(root, &out, {L"check", L"firewall", L"--link", L"nosuch"}), 1);
    // A node that only dials needs no inbound rule.
    CHECK(spancom::test::write_config(root, spancom::test::dial_config("node-b", port, std::string(64, 'a'))));
    CHECK_EQ(cli(root, &out, {L"check", L"firewall"}), 0);
    CHECK(out.find("no inbound rule") != std::string::npos);
}

TEST_CASE("cfgtool.wizard_steps") {
    // CFG-004: the wizard's steps are commands; the peer's details are read
    // from the pairing file and shown before import.
    DataRoot a;
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("node-a", 4855, std::string())));
    CHECK_STR_EQ(spancom::to_utf8(tool::command_text(tool::check_preflight())), "spancom check preflight");
    CHECK_STR_EQ(spancom::to_utf8(tool::command_text(tool::check_firewall("to-client"))),
                 "spancom check firewall --link to-client");
    CHECK_STR_EQ(spancom::to_utf8(tool::command_text(tool::service_firewall("to-client"))),
                 "spancom service firewall --link to-client");
    CHECK_STR_EQ(spancom::to_utf8(tool::command_text(tool::check_link("to-plant"))),
                 "spancom check link --link to-plant");
    const std::wstring file = a.path() + L"\\pair.json";
    CHECK_EQ(tool::run(tool::pair_export("to-client", "10.1.2.3", 4, file), a.path()).code, 0);
    std::vector<tool::Row> rows;
    std::string reason;
    CHECK(tool::pairing_summary(file, &rows, &reason));
    bool node = false, address = false, fingerprint = false, expires = false;
    for (const tool::Row& r : rows) {
        std::printf("    | %-14s %s\n", r.label.c_str(), r.value.c_str());
        node = node || (r.label == "Peer" && r.value == "node-a");
        address = address || (r.label == "Address" && r.value.find("10.1.2.3") != std::string::npos);
        fingerprint = fingerprint || (r.label == "Fingerprint" && r.value.size() == 64);
        expires = expires || r.label == "Valid until";
    }
    CHECK(node && address && fingerprint && expires);
    // An expired file is named as such.
    spancom::security::PairingFile pf;
    pf.node_name = "node-a";
    pf.link = "to-node-a";
    pf.address = "10.1.2.3";
    pf.port = 4855;
    pf.fingerprint = std::string(64, 'b');
    pf.token = std::string(64, 'c');
    pf.expires_utc = 1;
    const std::wstring old = a.path() + L"\\old.json";
    CHECK(spancom::test::write_all(old, spancom::security::write_pairing_file(pf)));
    CHECK(!tool::pairing_summary(old, &rows, &reason));
    std::printf("    expired: %s\n", reason.c_str());
    CHECK(reason.find("expire") != std::string::npos);
}

TEST_CASE("manual.tc502_firewall_apply") {
    // TC-502 (CFG-005), administrator rights: run by
    // tests/service/run-as-service.cmd. Apply, read back, remove.
    cfg::Config c = spancom::test::listen_config("node-a", 48555, std::string());
    c.links[0].name = "wp43-test";
    const std::vector<diag::FirewallRule> rules = diag::firewall_rules(c, SPANCOM_EXE_PATH);
    CHECK_EQ(rules.size(), 1u);
    if (rules.size() != 1) return;
    diag::remove_firewall_rule(rules[0].name);
    const spancom::Error e = diag::apply_firewall_rule(rules[0]);
    std::printf("    apply: %s\n", e.ok() ? "ok" : e.to_string().c_str());
    CHECK(e.ok());
    spancom::Result<bool> present = diag::firewall_rule_present(rules[0]);
    CHECK(present.ok() && present.value());
    diag::FirewallRule other = rules[0];
    other.port = 48556;  // a different port does not match
    spancom::Result<bool> wrong = diag::firewall_rule_present(other);
    CHECK(wrong.ok() && !wrong.value());
    CHECK(diag::remove_firewall_rule(rules[0].name).ok());
    present = diag::firewall_rule_present(rules[0]);
    CHECK(present.ok() && !present.value());
}
