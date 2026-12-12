// WP-2.11: service host (M-01; TUN-001, TUN-002, REL-009).
#include <winsock2.h>
#include <windows.h>
#include <sddl.h>
#include <ocidl.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include <wrl/client.h>

#include "../opcsim/opcsim_ids.h"
#include "cfgtool/actions.h"
#include "facade/registration.h"
#include "licence/licence.h"
#include "opc/opc_da.h"
#include "service/host.h"
#include "service/crash.h"
#include "service/service_control.h"
#include "service_test_util.h"
#include "testrunner.h"
#include "transport/io_service.h"

namespace svc = spancom::service;
using spancom::test::DataRoot;
using spancom::test::status_field;

namespace {

bool wait_for(const std::function<bool()>& pred, unsigned ms) {
    const unsigned long long end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        if (pred()) {
            return true;
        }
        Sleep(20);
    }
    return pred();
}

svc::HostOptions options(const DataRoot& root) {
    svc::HostOptions o;
    o.data_root = root.path();
    o.status_interval_ms = 200;
    o.install_crash_handler = false;  // the test program keeps its own
    return o;
}

}  // namespace

TEST_CASE("service.host_two_nodes_link_up") {
    // Two hosts in one process: one listening (server side), one dialing
    // (client side), each pinning the other's identity.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    DataRoot b;
    const std::string fa = spancom::test::make_identity(a, "node-a");
    const std::string fb = spancom::test::make_identity(b, "node-b");
    CHECK(!fa.empty() && !fb.empty());
    const std::uint16_t port = spancom::test::free_port();
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("node-a", port, fb)));
    CHECK(spancom::test::write_config(b, spancom::test::dial_config("node-b", port, fa)));
    svc::Host ha(options(a));
    svc::Host hb(options(b));
    const spancom::Error ea = ha.start();
    const spancom::Error eb = hb.start();
    CHECK(ea.ok());
    CHECK(eb.ok());
    if (!ea.ok() || !eb.ok()) {
        std::printf("    start: %s / %s\n", ea.to_string().c_str(), eb.to_string().c_str());
        return;
    }
    CHECK(wait_for([&] {
        return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
    }, 10000));
    std::printf("    node-a: role %s, link %s, peer %s\n", status_field(a, "role").c_str(),
                status_field(a, "links.0.state").c_str(),
                status_field(a, "links.0.peer_node").c_str());
    std::printf("    node-b: role %s, link %s, peer %s\n", status_field(b, "role").c_str(),
                status_field(b, "links.0.state").c_str(),
                status_field(b, "links.0.peer_node").c_str());
    CHECK_STR_EQ(status_field(a, "role"), "server-side");
    CHECK_STR_EQ(status_field(b, "role"), "client-side");
    CHECK_STR_EQ(status_field(a, "fingerprint"), fa);
    CHECK_STR_EQ(status_field(a, "links.0.peer_fingerprint"), fb);
    // REL-010: the clock difference is shown per link (same machine: near 0).
    const std::string offset = status_field(b, "links.0.clock_offset_ms");
    std::printf("    node-b: clock_offset_ms %s\n", offset.c_str());
    CHECK(!offset.empty());
    CHECK(std::labs(std::atol(offset.c_str())) < 2000);
    hb.stop();
    ha.stop();
    CHECK_STR_EQ(status_field(a, "state"), "stopped");
    CHECK_STR_EQ(status_field(b, "state"), "stopped");
}

TEST_CASE("service.host_first_start_creates_identity") {
    // No identity yet: the host creates one, saves it, and keeps it.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    spancom::config::Config c = spancom::test::listen_config(
        "fresh-node", spancom::test::free_port(), std::string(64, 'a'));
    CHECK(spancom::test::write_config(a, c));
    std::string first;
    {
        svc::Host h(options(a));
        CHECK(h.start().ok());
        CHECK(wait_for([&] { return !status_field(a, "fingerprint").empty(); }, 5000));
        first = status_field(a, "fingerprint");
        h.stop();
    }
    CHECK(first.size() == 64);
    CHECK(spancom::test::exists(a.path() + L"\\identity\\node.key"));
    svc::Host h2(options(a));
    CHECK(h2.start().ok());
    CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 5000));
    CHECK_STR_EQ(status_field(a, "fingerprint"), first);
    h2.stop();
}

TEST_CASE("service.host_refuses_to_start_without_configuration") {
    DataRoot a;
    svc::Host h(options(a));
    const spancom::Error e = h.start();
    std::printf("    %s\n", e.to_string().c_str());
    CHECK(!e.ok());
    CHECK(e.message().find("no usable configuration") != std::string::npos);
}

namespace {

// A spancom console process with its own process group, so that it alone
// receives the Ctrl+Break sent to it.
struct Child {
    PROCESS_INFORMATION pi = {};
    bool started = false;

    bool start(const std::wstring& args, const wchar_t* extra_env = nullptr) {
        std::wstring cmd = L"\"" + std::wstring(SPANCOM_EXE_PATH) + L"\" " + args;
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        if (extra_env != nullptr) {
            SetEnvironmentVariableW(extra_env, L"1");
        }
        PROCESS_INFORMATION info = {};
        started = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE,
                                 CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &si, &info) != 0;
        if (started) {
            CloseHandle(info.hThread);  // not needed
            pi.hProcess = info.hProcess;
            pi.dwProcessId = info.dwProcessId;
        }
        if (extra_env != nullptr) {
            SetEnvironmentVariableW(extra_env, nullptr);
        }
        return started;
    }
    // Never with process id 0: that would reach every process of this console.
    bool ctrl_break() { return started && GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pi.dwProcessId) != 0; }
    // The exit code, or STILL_ACTIVE when it has not ended within ms.
    DWORD wait(unsigned ms) {
        if (!started) {
            return 0xFFFFFFFFu;
        }
        WaitForSingleObject(pi.hProcess, ms);
        DWORD code = STILL_ACTIVE;
        GetExitCodeProcess(pi.hProcess, &code);
        return code;
    }
    ~Child() {
        if (started) {
            if (wait(0) == STILL_ACTIVE) {
                TerminateProcess(pi.hProcess, 99);
                WaitForSingleObject(pi.hProcess, 5000);
            }
            CloseHandle(pi.hProcess);
        }
    }
};

}  // namespace

TEST_CASE("service.console_process") {
    // TUN-002: the program in console mode, two processes linked; Ctrl+Break
    // stops each in order, with exit code 0.
    if (GetConsoleWindow() == nullptr && !AllocConsole()) {
        std::printf("    no console available\n");
    }
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    DataRoot b;
    const std::string fa = spancom::test::make_identity(a, "node-a");
    const std::string fb = spancom::test::make_identity(b, "node-b");
    const std::uint16_t port = spancom::test::free_port();
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("node-a", port, fb)));
    CHECK(spancom::test::write_config(b, spancom::test::dial_config("node-b", port, fa)));
    Child ca;
    Child cb;
    CHECK(ca.start(L"console --data \"" + a.path() + L"\""));
    CHECK(cb.start(L"console --data \"" + b.path() + L"\""));
    CHECK(wait_for([&] {
        return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
    }, 15000));
    std::printf("    processes %s and %s: links %s / %s\n", status_field(a, "pid").c_str(),
                status_field(b, "pid").c_str(), status_field(a, "links.0.state").c_str(),
                status_field(b, "links.0.state").c_str());
    CHECK(cb.ctrl_break());
    CHECK(ca.ctrl_break());
    const DWORD xa = ca.wait(10000);
    const DWORD xb = cb.wait(10000);
    std::printf("    exit codes %lu / %lu\n", xa, xb);
    CHECK(xa == 0);
    CHECK(xb == 0);
    CHECK_STR_EQ(status_field(a, "state"), "stopped");
    CHECK_STR_EQ(status_field(b, "state"), "stopped");
}

TEST_CASE("manual.as_windows_service") {
    // TUN-002 and REL-009 in service mode. Needs administrator rights; run by
    // tests/service/run-as-service.cmd, not by the normal test run. Installs
    // spancom.exe as a test service (listening side), starts it through
    // Windows, links a console host to it, reads back the recovery actions,
    // and removes the service again.
    const wchar_t* const kName = L"SpanComTest";
    spancom::transport::WinsockScope winsock;
    DataRoot a;  // the service
    DataRoot b;  // the console host
    const std::string fa = spancom::test::make_identity(a, "service-node");
    const std::string fb = spancom::test::make_identity(b, "console-node");
    const std::uint16_t port = spancom::test::free_port();
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("service-node", port, fb)));
    CHECK(spancom::test::write_config(b, spancom::test::dial_config("console-node", port, fa)));
    svc::uninstall_service(kName);  // a left-over from an interrupted run
    const spancom::Error ie = svc::install_service(kName, a.path(), L"", L"", SPANCOM_EXE_PATH);
    std::printf("    install: %s\n", ie.ok() ? "ok" : ie.to_string().c_str());
    CHECK(ie.ok());
    if (!ie.ok()) {
        return;
    }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE s = scm ? OpenServiceW(scm, kName, SERVICE_START | SERVICE_QUERY_CONFIG |
                                                     SERVICE_QUERY_STATUS)
                      : nullptr;
    CHECK(s != nullptr);
    if (s != nullptr) {
        // Recovery actions, as Windows stores them.
        BYTE buf[1024] = {};
        DWORD need = 0;
        CHECK(QueryServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, buf, sizeof buf, &need) != 0);
        const SERVICE_FAILURE_ACTIONSW* fa_info = reinterpret_cast<SERVICE_FAILURE_ACTIONSW*>(buf);
        CHECK(fa_info->cActions == 3);
        CHECK(fa_info->dwResetPeriod == svc::kFailureResetSeconds);
        for (DWORD i = 0; i < fa_info->cActions && i < 3; ++i) {
            std::printf("    recovery action %lu: restart after %lu ms\n", i + 1,
                        fa_info->lpsaActions[i].Delay);
            CHECK(fa_info->lpsaActions[i].Type == SC_ACTION_RESTART);
            CHECK(fa_info->lpsaActions[i].Delay == svc::kRestartDelaysMs[i]);
        }
        CHECK(StartServiceW(s, 0, nullptr) != 0);
        CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 15000));
        svc::HostOptions o = options(b);
        svc::Host console_host(o);
        CHECK(console_host.start().ok());
        CHECK(wait_for([&] {
            return status_field(a, "links.0.state") == "up" &&
                   status_field(b, "links.0.state") == "up";
        }, 15000));
        std::printf("    service process %s: link %s; console host: link %s\n",
                    status_field(a, "pid").c_str(), status_field(a, "links.0.state").c_str(),
                    status_field(b, "links.0.state").c_str());
        console_host.stop();
        CloseServiceHandle(s);
    }
    if (scm != nullptr) {
        CloseServiceHandle(scm);
    }
    const spancom::Error ue = svc::uninstall_service(kName);
    std::printf("    uninstall: %s\n", ue.ok() ? "ok" : ue.to_string().c_str());
    CHECK(ue.ok());
    CHECK(wait_for([&] { return status_field(a, "state") == "stopped"; }, 15000));
}

TEST_CASE("service.watchdog_detects_stalled_worker") {
    // REL-009 "watches its own worker threads"; acceptance "a killed worker
    // is detected". Every network worker is blocked; the supervisor must
    // notice within the watchdog time. The test handler replaces the dump
    // and exit of the product.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    CHECK(spancom::test::write_config(
        a, spancom::test::listen_config("node-a", spancom::test::free_port(),
                                        std::string(64, 'b'))));
    svc::HostOptions o = options(a);
    o.io_threads = 2;
    o.watchdog_ms = 1000;
    std::atomic<int> fired(0);
    std::string what;
    std::mutex m;
    o.on_watchdog = [&](const std::string& w) {
        std::lock_guard<std::mutex> lock(m);
        what = w;
        ++fired;
    };
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(release != nullptr);
    if (release == nullptr) {
        return;
    }
    svc::Host h(o);
    CHECK(h.start().ok());
    Sleep(1500);
    CHECK(fired.load() == 0);  // healthy: no false alarm
    const unsigned long long t0 = GetTickCount64();
    for (int i = 0; i < 2; ++i) {
        h.post_for_tests([release] { WaitForSingleObject(release, 10000); });
    }
    CHECK(wait_for([&] { return fired.load() == 1; }, 5000));
    {
        std::lock_guard<std::mutex> lock(m);
        std::printf("    detected after %llu ms: %s\n", GetTickCount64() - t0, what.c_str());
    }
    SetEvent(release);
    h.stop();
    CloseHandle(release);
    CHECK(fired.load() == 1);
}

TEST_CASE("service.crash_writes_dump") {
    // REL-009 "writes a crash dump locally on failure": the real program,
    // made to crash by a test-only switch, leaves a dump in data\dumps and
    // ends with a failure code.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    CHECK(spancom::test::write_config(
        a, spancom::test::listen_config("node-a", spancom::test::free_port(),
                                        std::string(64, 'b'))));
    Child c;
    CHECK(c.start(L"console --data \"" + a.path() + L"\"", L"SPANCOM_TEST_CRASH"));
    const DWORD code = c.wait(20000);
    std::printf("    exit code 0x%08lX\n", code);
    CHECK(code != 0 && code != STILL_ACTIVE);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((a.path() + L"\\data\\dumps\\spancom-crash-*.dmp").c_str(), &fd);
    CHECK(f != INVALID_HANDLE_VALUE);
    if (f != INVALID_HANDLE_VALUE) {
        std::printf("    dump: %ls, %lu bytes\n", fd.cFileName, fd.nFileSizeLow);
        CHECK(fd.nFileSizeLow > 1000);
        FindClose(f);
    }
}

TEST_CASE("service.dumps_are_pruned") {
    DataRoot a;
    const std::wstring folder = a.path() + L"\\identity";  // any existing folder
    for (int i = 0; i < 8; ++i) {
        spancom::test::write_all(folder + L"\\spancom-old-" + std::to_wstring(i) + L".dmp", "x");
        Sleep(20);
    }
    svc::crash::prune(folder, svc::crash::kKeepDumps);
    int left = 0;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((folder + L"\\spancom-*.dmp").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            ++left;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    CHECK(left == static_cast<int>(svc::crash::kKeepDumps));
    CHECK(!spancom::test::exists(folder + L"\\spancom-old-0.dmp"));  // the oldest went first
    CHECK(spancom::test::exists(folder + L"\\spancom-old-7.dmp"));
}

namespace {

int run_opcsim(const wchar_t* arg) {
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_OPCSIM_PATH) + L"\" " + arg;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

}  // namespace

TEST_CASE("service.end_to_end_through_facade") {
    // TUN-001 roles, TUN-004 alias: node A (server side) exposes the test
    // simulation server; node B (client side) offers it locally as
    // "SpanCOM.TestSim.Remote". An OPC client connects to the alias by ProgID
    // and reads the remote server's status through the tunnel.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    DataRoot b;
    const std::string fa = spancom::test::make_identity(a, "node-a");
    const std::string fb = spancom::test::make_identity(b, "node-b");
    const std::uint16_t port = spancom::test::free_port();
    spancom::config::Config ca = spancom::test::listen_config("node-a", port, fb);
    spancom::config::Exposure ex;
    ex.link = "to-client";
    ex.server = "SpanCOM.TestSim.1";
    ex.read_only = false;
    ca.exposures.push_back(ex);
    spancom::config::Config cb = spancom::test::dial_config("node-b", port, fa);
    spancom::config::Remote rm;
    rm.link = "to-server";
    rm.server = "SpanCOM.TestSim.1";
    rm.local_progid = "SpanCOM.TestSim.Remote";
    cb.remotes.push_back(rm);
    CHECK(spancom::test::write_config(a, ca));
    CHECK(spancom::test::write_config(b, cb));
    Child pa;
    Child pb;
    CHECK(pa.start(L"console --data \"" + a.path() + L"\""));
    CHECK(pb.start(L"console --data \"" + b.path() + L"\""));
    CHECK(wait_for([&] {
        return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
    }, 15000));
    std::printf("    node B notes: %s\n", status_field(b, "notes").c_str());
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CLSID clsid;
        HRESULT hr = CLSIDFromProgID(L"SpanCOM.TestSim.Remote", &clsid);
        std::printf("    CLSIDFromProgID(alias): 0x%08lX\n", static_cast<unsigned long>(hr));
        CHECK(SUCCEEDED(hr));
        Microsoft::WRL::ComPtr<spancom::opc::IOPCServer> server;
        if (SUCCEEDED(hr)) {
            hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, spancom::opc::IID_IOPCServer,
                                  reinterpret_cast<void**>(server.GetAddressOf()));
            std::printf("    CoCreateInstance(alias): 0x%08lX\n", static_cast<unsigned long>(hr));
            CHECK(SUCCEEDED(hr));
        }
        if (server) {
            spancom::opc::OPCSERVERSTATUS* st = nullptr;
            CHECK(server->GetStatus(&st) == S_OK);
            if (st != nullptr) {
                std::printf("    status through node B and node A: vendor \"%ls\"\n", st->szVendorInfo);
                CHECK(std::wstring(st->szVendorInfo) == L"SpanCOM test simulation server");
                CoTaskMemFree(st->szVendorInfo);
                CoTaskMemFree(st);
            }
        }
        server.Reset();
        // Node B stops: its registration (console mode) goes with it.
        CHECK(pb.ctrl_break());
        CHECK(pb.wait(15000) == 0);
        CHECK(FAILED(CLSIDFromProgID(L"SpanCOM.TestSim.Remote", &clsid)));
        if (SUCCEEDED(com)) CoUninitialize();
    }
    CHECK(pa.ctrl_break());
    CHECK(pa.wait(15000) == 0);
    run_opcsim(L"-unregserver");
}

TEST_CASE("manual.facade_tc301_tc302") {
    // Needs administrator rights: run by tests/facade/run-as-admin.cmd.
    // TC-301: the alias is registered machine-wide in the OPC DA 2.0
    // category (the list reference clients and OPCEnum show); removing the
    // remote from the configuration removes it. TC-302: with the service
    // stopped, a client connects and COM starts the service.
    const wchar_t* const kName = L"SpanComFacadeTest";
    const wchar_t* const kAlias = L"SpanCOM.TestSim.AdminRemote";
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    spancom::transport::WinsockScope winsock;
    DataRoot svc_root;   // client side, run as the service
    DataRoot srv_root;   // server side, a console node with the simulation server
    const std::string fc = spancom::test::make_identity(svc_root, "client-node");
    const std::string fs = spancom::test::make_identity(srv_root, "server-node");
    const std::uint16_t port = spancom::test::free_port();
    spancom::config::Config cs = spancom::test::listen_config("server-node", port, fc);
    spancom::config::Exposure ex;
    ex.link = "to-client";
    ex.server = "SpanCOM.TestSim.1";
    cs.exposures.push_back(ex);
    spancom::config::Config cc = spancom::test::dial_config("client-node", port, fs);
    spancom::config::Remote rm;
    rm.link = "to-server";
    rm.server = "SpanCOM.TestSim.1";
    rm.local_progid = "SpanCOM.TestSim.AdminRemote";
    cc.remotes.push_back(rm);
    CHECK(spancom::test::write_config(srv_root, cs));
    CHECK(spancom::test::write_config(svc_root, cc));
    Child server_node;
    CHECK(server_node.start(L"console --data \"" + srv_root.path() + L"\""));

    svc::uninstall_service(kName);
    const spancom::Error ie = svc::install_service(kName, svc_root.path(), L"", L"", SPANCOM_EXE_PATH);
    std::printf("    install: %s\n", ie.ok() ? "ok" : ie.to_string().c_str());
    CHECK(ie.ok());
    if (!ie.ok()) {
        run_opcsim(L"-unregserver");
        return;
    }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE s = scm ? OpenServiceW(scm, kName, SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS)
                      : nullptr;
    CHECK(s != nullptr);
    if (s == nullptr) {
        if (scm != nullptr) CloseServiceHandle(scm);
        svc::uninstall_service(kName);
        server_node.ctrl_break();
        run_opcsim(L"-unregserver");
        return;
    }
    auto state = [&] {
        SERVICE_STATUS st = {};
        return (s != nullptr && QueryServiceStatus(s, &st)) ? st.dwCurrentState : 0ul;
    };
    auto stop_service = [&] {
        SERVICE_STATUS st = {};
        ControlService(s, SERVICE_CONTROL_STOP, &st);
        return wait_for([&] { return state() == SERVICE_STOPPED; }, 30000);
    };
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    // TC-301: started once, the service registers the alias machine-wide.
    CHECK(s != nullptr && StartServiceW(s, 0, nullptr) != 0);
    CHECK(wait_for([&] { return status_field(svc_root, "links.0.state") == "up"; }, 20000));
    HKEY k = nullptr;
    const bool machine = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                       (std::wstring(L"Software\\Classes\\") + kAlias).c_str(), 0,
                                       KEY_READ, &k) == ERROR_SUCCESS;
    if (k != nullptr) RegCloseKey(k);
    std::printf("    TC-301: alias registered machine-wide: %s\n", machine ? "yes" : "no");
    CHECK(machine);
    CLSID clsid = {};
    CHECK(SUCCEEDED(CLSIDFromProgID(kAlias, &clsid)));

    // TC-302: service stopped; a client connects; COM starts the service.
    CHECK(stop_service());
    std::printf("    service stopped: %s\n", state() == SERVICE_STOPPED ? "yes" : "no");
    Microsoft::WRL::ComPtr<spancom::opc::IOPCServer> server;
    const HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                        spancom::opc::IID_IOPCServer,
                                        reinterpret_cast<void**>(server.GetAddressOf()));
    std::printf("    TC-302: CoCreateInstance with the service stopped: 0x%08lX; service state now %lu\n",
                static_cast<unsigned long>(hr), state());
    CHECK(SUCCEEDED(hr));
    CHECK(state() == SERVICE_RUNNING);
    if (server) {
        spancom::opc::OPCSERVERSTATUS* st = nullptr;
        CHECK(server->GetStatus(&st) == S_OK);
        if (st != nullptr) {
            std::printf("    status through the started service: \"%ls\"\n", st->szVendorInfo);
            CoTaskMemFree(st->szVendorInfo);
            CoTaskMemFree(st);
        }
    }
    server.Reset();

    // TC-301, second half: the remote removed from the configuration; at its
    // next start the service removes the registration.
    CHECK(stop_service());
    cc.remotes.clear();
    CHECK(spancom::test::write_config(svc_root, cc));
    CHECK(StartServiceW(s, 0, nullptr) != 0);
    CHECK(wait_for([&] { return status_field(svc_root, "state") == "running"; }, 20000));
    Sleep(500);
    CHECK(FAILED(CLSIDFromProgID(kAlias, &clsid)));
    std::printf("    TC-301: after removal the alias is %s\n",
                FAILED(CLSIDFromProgID(kAlias, &clsid)) ? "gone" : "still registered");
    stop_service();
    if (SUCCEEDED(com)) CoUninitialize();
    if (s != nullptr) CloseServiceHandle(s);
    if (scm != nullptr) CloseServiceHandle(scm);
    CHECK(svc::uninstall_service(kName).ok());
    server_node.ctrl_break();
    server_node.wait(10000);
    run_opcsim(L"-unregserver");
}

// ---------------------------------------------------------------- WP-4.4
// Changes applied while running (CFG-007, ADR-0036).

namespace {

const wchar_t* const kLiveReason = L"The tunnel's configuration for this server changed";

// A second ProgID for the test server, for the current user, so that two
// exposures can name it. Removed by the destructor.
struct SecondProgId {
    const wchar_t* name = L"SpanCOM.TestSimB.1";
    bool ok = false;
    SecondProgId() {
        wchar_t clsid[64] = {};
        if (StringFromGUID2(spancom::opcsim::CLSID_TestSim, clsid, 64) == 0) return;
        const std::wstring key = std::wstring(L"Software\\Classes\\") + name;
        HKEY k = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, (key + L"\\CLSID").c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                            nullptr) == ERROR_SUCCESS) {
            ok = RegSetValueExW(k, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(clsid),
                                static_cast<DWORD>((wcslen(clsid) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
            RegCloseKey(k);
        }
    }
    ~SecondProgId() {
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\") + name).c_str());
    }
};

class LiveShutdownSink : public spancom::opc::IOPCShutdown {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == spancom::opc::IID_IOPCShutdown) {
            *ppv = static_cast<spancom::opc::IOPCShutdown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP ShutdownRequest(LPWSTR reason) override {
        std::lock_guard<std::mutex> lock(m_);
        reason_ = reason != nullptr ? reason : L"(none)";
        return S_OK;
    }
    std::wstring reason() {
        std::lock_guard<std::mutex> lock(m_);
        return reason_;
    }

private:
    std::atomic<ULONG> refs_{0};
    std::mutex m_;
    std::wstring reason_;
};

// A client connection to a local alias, with a shutdown sink advised.
struct LiveClient {
    Microsoft::WRL::ComPtr<spancom::opc::IOPCServer> server;
    Microsoft::WRL::ComPtr<IConnectionPoint> cp;
    Microsoft::WRL::ComPtr<LiveShutdownSink> sink;
    DWORD cookie = 0;
    HRESULT open(const wchar_t* prog_id) {
        CLSID clsid;
        HRESULT hr = CLSIDFromProgID(prog_id, &clsid);
        if (FAILED(hr)) return hr;
        hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, spancom::opc::IID_IOPCServer,
                              reinterpret_cast<void**>(server.GetAddressOf()));
        if (FAILED(hr)) return hr;
        Microsoft::WRL::ComPtr<IConnectionPointContainer> cpc;
        hr = server.As(&cpc);
        if (SUCCEEDED(hr)) hr = cpc->FindConnectionPoint(spancom::opc::IID_IOPCShutdown, &cp);
        sink = new LiveShutdownSink;
        if (SUCCEEDED(hr)) hr = cp->Advise(sink.Get(), &cookie);
        return hr;
    }
    HRESULT status() {
        spancom::opc::OPCSERVERSTATUS* st = nullptr;
        const HRESULT hr = server ? server->GetStatus(&st) : E_POINTER;
        if (st != nullptr) {
            CoTaskMemFree(st->szVendorInfo);
            CoTaskMemFree(st);
        }
        return hr;
    }
    void close() {
        if (cp && cookie != 0) cp->Unadvise(cookie);
        cookie = 0;
        cp.Reset();
        server.Reset();
    }
};

// Node A (server side) exposes the test server as SpanCOM.TestSim.1, and as
// SpanCOM.TestSimB.1 when with_b; node B (client side) offers both locally.
struct LiveNodes {
    DataRoot a;
    DataRoot b;
    spancom::config::Config ca;
    Child pa;
    Child pb;
    bool up = false;

    explicit LiveNodes(bool with_b) {
        const std::string fa = spancom::test::make_identity(a, "node-a");
        const std::string fb = spancom::test::make_identity(b, "node-b");
        const std::uint16_t port = spancom::test::free_port();
        ca = spancom::test::listen_config("node-a", port, fb);
        ca.exposures.push_back(exposure("SpanCOM.TestSim.1"));
        if (with_b) ca.exposures.push_back(exposure("SpanCOM.TestSimB.1"));
        spancom::config::Config cb = spancom::test::dial_config("node-b", port, fa);
        cb.remotes.push_back(remote("SpanCOM.TestSim.1", "SpanCOM.LiveA.Remote"));
        cb.remotes.push_back(remote("SpanCOM.TestSimB.1", "SpanCOM.LiveB.Remote"));
        CHECK(spancom::test::write_config(a, ca));
        CHECK(spancom::test::write_config(b, cb));
        CHECK(pa.start(L"console --data \"" + a.path() + L"\""));
        CHECK(pb.start(L"console --data \"" + b.path() + L"\""));
        up = wait_for([&] {
            return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
        }, 15000);
        CHECK(up);
    }
    ~LiveNodes() {
        pb.ctrl_break();
        pb.wait(15000);
        pa.ctrl_break();
        pa.wait(15000);
    }
    static spancom::config::Exposure exposure(const char* server) {
        spancom::config::Exposure x;
        x.link = "to-client";
        x.server = server;
        x.read_only = false;
        return x;
    }
    static spancom::config::Remote remote(const char* server, const char* local) {
        spancom::config::Remote r;
        r.link = "to-server";
        r.server = server;
        r.local_progid = local;
        return r;
    }
};

}  // namespace

TEST_CASE("service.live_exposure_added") {
    // WP-4.4 acceptance (Part 3, 3.5): an exposure added while a client is
    // connected appears without a restart; other sessions are not disturbed.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    SecondProgId second;
    CHECK(second.ok);
    spancom::transport::WinsockScope winsock;
    {
        LiveNodes nodes(false);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient first;
        CHECK(SUCCEEDED(first.open(L"SpanCOM.LiveA.Remote")));
        CHECK(first.status() == S_OK);
        const DWORD pid_a = GetProcessId(nodes.pa.pi.hProcess);
        // Not exposed yet: refused.
        LiveClient second_client;
        const HRESULT before = second_client.open(L"SpanCOM.LiveB.Remote");
        std::printf("    before the change: open of the second exposure 0x%08lX\n",
                    static_cast<unsigned long>(before));
        CHECK(FAILED(before));
        second_client.close();
        // The second exposure is added to node A's configuration file.
        nodes.ca.exposures.push_back(LiveNodes::exposure("SpanCOM.TestSimB.1"));
        const ULONGLONG t0 = GetTickCount64();
        CHECK(spancom::test::write_config(nodes.a, nodes.ca));
        HRESULT after = E_FAIL;
        const bool opened = wait_for([&] {
            LiveClient c;
            after = c.open(L"SpanCOM.LiveB.Remote");
            if (SUCCEEDED(after)) {
                second_client = c;
                return true;
            }
            c.close();
            return false;
        }, 10000);
        std::printf("    after the change: open 0x%08lX after %llu ms\n", static_cast<unsigned long>(after),
                    GetTickCount64() - t0);
        CHECK(opened);
        CHECK(second_client.status() == S_OK);
        // Node A was not restarted, and the first session was not touched.
        CHECK(nodes.pa.wait(0) == STILL_ACTIVE);
        CHECK(GetProcessId(nodes.pa.pi.hProcess) == pid_a);
        CHECK(first.status() == S_OK);
        CHECK(first.sink->reason().empty());
        CHECK(status_field(nodes.a, "restart_needed.0").empty());
        CHECK(status_field(nodes.a, "config_error").empty());
        std::printf("    first session: status ok, no shutdown request\n");
        second_client.close();
        first.close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

TEST_CASE("service.live_exposure_removed") {
    // WP-4.4 (ADR-0036): removing an exposure ends its open session with the
    // shutdown request and refuses new opens; the other session goes on.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    SecondProgId second;
    CHECK(second.ok);
    spancom::transport::WinsockScope winsock;
    {
        LiveNodes nodes(true);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient first;
        LiveClient removed;
        CHECK(SUCCEEDED(first.open(L"SpanCOM.LiveA.Remote")));
        CHECK(SUCCEEDED(removed.open(L"SpanCOM.LiveB.Remote")));
        CHECK(removed.status() == S_OK);
        nodes.ca.exposures.pop_back();
        CHECK(spancom::test::write_config(nodes.a, nodes.ca));
        CHECK(wait_for([&] { return !removed.sink->reason().empty(); }, 10000));
        std::printf("    shutdown request: \"%ls\"\n", removed.sink->reason().c_str());
        CHECK(removed.sink->reason() == kLiveReason);
        CHECK(FAILED(removed.status()));
        LiveClient again;
        CHECK(FAILED(again.open(L"SpanCOM.LiveB.Remote")));
        again.close();
        CHECK(first.status() == S_OK);
        CHECK(first.sink->reason().empty());
        removed.close();
        first.close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

TEST_CASE("service.live_config_error_kept") {
    // WP-4.4 (CFG-003): a broken config.json written while the node runs is
    // refused; the node runs on with the previous configuration and the
    // status shows the error. Once the file is good again the error clears.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    CHECK(!spancom::test::make_identity(a, "node-a").empty());
    spancom::config::Config c = spancom::test::listen_config("node-a", spancom::test::free_port(), std::string(64, 'b'));
    CHECK(spancom::test::write_config(a, c));
    svc::Host h(options(a));
    CHECK(h.start().ok());
    CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 5000));
    CHECK(status_field(a, "config_error").empty());
    {
        HANDLE f = CreateFileW(h.config_path().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(f != INVALID_HANDLE_VALUE);
        const char text[] = "{ \"schema\": 1, \"node\": ";
        DWORD n = 0;
        WriteFile(f, text, sizeof text - 1, &n, nullptr);
        CloseHandle(f);
    }
    CHECK(wait_for([&] { return !status_field(a, "config_error").empty(); }, 5000));
    std::printf("    config_error: %s\n", status_field(a, "config_error").c_str());
    CHECK_STR_EQ(status_field(a, "state"), "running");
    CHECK_STR_EQ(status_field(a, "node"), "node-a");
    c.log_level = spancom::LogLevel::debug;
    CHECK(spancom::test::write_config(a, c));
    CHECK(wait_for([&] { return status_field(a, "config_error").empty(); }, 5000));
    CHECK(wait_for([&] { return status_field(a, "log_level") == "debug"; }, 5000));
    h.stop();
}

TEST_CASE("service.live_restart_needed") {
    // WP-4.4 (ADR-0036): a link's port changed while running is stored, the
    // node keeps listening on the old port, and the status names the link
    // under restart_needed.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    CHECK(!spancom::test::make_identity(a, "node-a").empty());
    const std::uint16_t port = spancom::test::free_port();
    spancom::config::Config c = spancom::test::listen_config("node-a", port, std::string(64, 'b'));
    CHECK(spancom::test::write_config(a, c));
    svc::Host h(options(a));
    CHECK(h.start().ok());
    CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 5000));
    CHECK(status_field(a, "restart_needed.0").empty());
    c.links[0].port = spancom::test::free_port();
    CHECK(spancom::test::write_config(a, c));
    CHECK(wait_for([&] { return status_field(a, "restart_needed.0") == "links.to-client"; }, 5000));
    std::printf("    restart_needed: %s\n", status_field(a, "restart_needed").c_str());
    CHECK(status_field(a, "config_error").empty());
    // Still listening on the old port.
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    CHECK(connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
    closesocket(s);
    h.stop();
}

TEST_CASE("service.status_items_through_host") {
    // WP-4.5 (DGN-001): the host gives each remote its status branch (the
    // default "_SpanCOM") and the link as the status items' source.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    SecondProgId second;
    spancom::transport::WinsockScope winsock;
    {
        LiveNodes nodes(false);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient c;
        CHECK(SUCCEEDED(c.open(L"SpanCOM.LiveA.Remote")));
        Microsoft::WRL::ComPtr<spancom::opc::IOPCItemMgt> items;
        spancom::opc::OPCHANDLE group = 0;
        DWORD revised = 0;
        CHECK(c.server && SUCCEEDED(c.server->AddGroup(L"st", TRUE, 500, 1, nullptr, nullptr, 0, &group, &revised,
                                                       spancom::opc::IID_IOPCItemMgt,
                                                       reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()))));
        std::wstring ids[2] = {L"_SpanCOM.PeerName", L"_SpanCOM.LinkState"};
        spancom::opc::OPCITEMDEF defs[2] = {};
        defs[0].szItemID = &ids[0][0];
        defs[1].szItemID = &ids[1][0];
        defs[0].bActive = TRUE;
        defs[1].bActive = TRUE;
        spancom::opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        if (items) CHECK(items->AddItems(2, defs, &res, &err) == S_OK);
        spancom::opc::OPCHANDLE h[2] = {res ? res[0].hServer : 0, res ? res[1].hServer : 0};
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        Microsoft::WRL::ComPtr<spancom::opc::IOPCSyncIO> sync;
        if (items) items.As(&sync);
        if (sync) {
            spancom::opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            CHECK(sync->Read(spancom::opc::OPC_DS_DEVICE, 2, h, &st, &re) == S_OK);
            if (st != nullptr) {
                const std::wstring peer = st[0].vDataValue.vt == VT_BSTR ? st[0].vDataValue.bstrVal : L"?";
                const std::wstring state = st[1].vDataValue.vt == VT_BSTR ? st[1].vDataValue.bstrVal : L"?";
                std::printf("    through node B: PeerName %ls, LinkState %ls\n", peer.c_str(), state.c_str());
                CHECK(peer == L"node-a");
                CHECK(state == L"up");
                VariantClear(&st[0].vDataValue);
                VariantClear(&st[1].vDataValue);
            }
            CoTaskMemFree(st);
            CoTaskMemFree(re);
        }
        sync.Reset();
        items.Reset();
        c.close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

// ---------------------------------------------------------------- WP-4.6
// Logs and trace (DGN-002, DGN-003, ADR-0038).

namespace {

std::size_t count_of(const std::string& text, const std::string& part) {
    std::size_t n = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++n;
    return n;
}

}  // namespace

TEST_CASE("service.log_file_and_level") {
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    CHECK(!spancom::test::make_identity(a, "node-a").empty());
    spancom::config::Config c = spancom::test::listen_config("node-a", spancom::test::free_port(), std::string(64, 'b'));
    CHECK(spancom::test::write_config(a, c));
    const std::wstring log = a.path() + L"\\data\\logs\\spancom.log";
    {
        svc::Host h(options(a));
        CHECK(h.start().ok());
        CHECK(wait_for([&] { return status_field(a, "state") == "running"; }, 5000));
        CHECK(wait_for([&] { return spancom::test::read_all(log).find("started") != std::string::npos; }, 5000));
        std::string text = spancom::test::read_all(log);
        CHECK(text.find(" DEBUG ") == std::string::npos);  // level info
        // Raised to debug while running, with a change that is logged at debug.
        c.log_level = spancom::LogLevel::debug;
        spancom::config::Exposure x;
        x.link = "to-client";
        x.server = "Sim.A.1";
        c.exposures.push_back(x);
        CHECK(spancom::test::write_config(a, c));
        CHECK(wait_for([&] { return spancom::test::read_all(log).find(" DEBUG ") != std::string::npos; }, 5000));
        h.stop();
    }
    const std::string text = spancom::test::read_all(log);
    std::printf("    log:\n%s", text.c_str());
    CHECK(text.find("configuration changed") != std::string::npos);
    CHECK(text.find("stopped") != std::string::npos);
}

TEST_CASE("service.trace_toggles_while_running") {
    // WP-4.6 acceptance (Part 3, 3.5): the trace toggles while running.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    SecondProgId second;
    spancom::transport::WinsockScope winsock;
    {
        LiveNodes nodes(false);
        const std::wstring trace = nodes.a.path() + L"\\data\\logs\\trace.log";
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient c;
        CHECK(SUCCEEDED(c.open(L"SpanCOM.LiveA.Remote")));
        Microsoft::WRL::ComPtr<spancom::opc::IOPCItemMgt> items;
        spancom::opc::OPCHANDLE group = 0;
        DWORD revised = 0;
        CHECK(c.server && SUCCEEDED(c.server->AddGroup(L"tr", TRUE, 1000, 1, nullptr, nullptr, 0, &group, &revised,
                                                       spancom::opc::IID_IOPCItemMgt,
                                                       reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()))));
        std::wstring id = L"Static.Int4";
        spancom::opc::OPCITEMDEF def = {};
        def.szItemID = &id[0];
        def.bActive = TRUE;
        spancom::opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        if (items) CHECK(items->AddItems(1, &def, &res, &err) == S_OK);
        spancom::opc::OPCHANDLE h = res ? res[0].hServer : 0;
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        Microsoft::WRL::ComPtr<spancom::opc::IOPCSyncIO> sync;
        if (items) items.As(&sync);
        auto read = [&] {
            spancom::opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            const HRESULT hr = sync ? sync->Read(spancom::opc::OPC_DS_DEVICE, 1, &h, &st, &re) : E_POINTER;
            if (st != nullptr) VariantClear(&st[0].vDataValue);
            CoTaskMemFree(st);
            CoTaskMemFree(re);
            return hr == S_OK;
        };
        CHECK(read());
        Sleep(500);
        CHECK(count_of(spancom::test::read_all(trace), "READ_RESULT") == 0);
        // On while running.
        nodes.ca.exposures[0].trace = true;
        CHECK(spancom::test::write_config(nodes.a, nodes.ca));
        const bool traced = wait_for([&] {
            read();
            return count_of(spancom::test::read_all(trace), "READ_RESULT") > 0;
        }, 10000);
        CHECK(traced);
        const std::string on_text = spancom::test::read_all(trace);
        const std::size_t first = on_text.find("READ_RESULT");
        if (first != std::string::npos) {
            const std::size_t bol = on_text.rfind('\n', first);
            const std::size_t eol = on_text.find('\n', first);
            std::printf("    trace line: %s\n",
                        on_text.substr(bol == std::string::npos ? 0 : bol + 1,
                                       eol == std::string::npos ? std::string::npos : eol - bol - 1).c_str());
        }
        // Off while running: no more lines.
        nodes.ca.exposures[0].trace = false;
        CHECK(spancom::test::write_config(nodes.a, nodes.ca));
        Sleep(2500);  // the node looks at its configuration once a second
        const std::size_t before = count_of(spancom::test::read_all(trace), "READ_RESULT");
        CHECK(read());
        Sleep(1000);
        const std::size_t after = count_of(spancom::test::read_all(trace), "READ_RESULT");
        std::printf("    READ_RESULT lines: %zu while on, %zu after one more read with the trace off\n", before, after);
        CHECK(after == before);
        sync.Reset();
        items.Reset();
        c.close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

// ---------------------------------------------------------------- WP-4.10

TEST_CASE("service.monitor_counts_equal_status_items") {
    // WP-4.10 acceptance (Part 3, 3.5): the monitor's counts equal the status
    // items, before and after a reconnection.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    SecondProgId second;
    spancom::transport::WinsockScope winsock;
    {
        LiveNodes nodes(false);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient c;
        CHECK(SUCCEEDED(c.open(L"SpanCOM.LiveA.Remote")));
        Microsoft::WRL::ComPtr<spancom::opc::IOPCItemMgt> items;
        spancom::opc::OPCHANDLE group = 0;
        DWORD revised = 0;
        CHECK(c.server && SUCCEEDED(c.server->AddGroup(L"mon", TRUE, 500, 1, nullptr, nullptr, 0, &group, &revised,
                                                       spancom::opc::IID_IOPCItemMgt,
                                                       reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf()))));
        std::wstring ids[5] = {L"Static.Int4", L"Ramp.Int4", L"Writable.Int4", L"_SpanCOM.ReconnectCount",
                               L"_SpanCOM.LinkState"};
        spancom::opc::OPCITEMDEF defs[5] = {};
        for (int i = 0; i < 5; ++i) {
            defs[i].szItemID = &ids[i][0];
            defs[i].bActive = TRUE;
        }
        spancom::opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        if (items) CHECK(items->AddItems(5, defs, &res, &err) == S_OK);
        spancom::opc::OPCHANDLE rc = res ? res[3].hServer : 0;
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        Microsoft::WRL::ComPtr<spancom::opc::IOPCSyncIO> sync;
        if (items) items.As(&sync);
        auto reconnect_item = [&]() -> long {
            spancom::opc::OPCITEMSTATE* st = nullptr;
            HRESULT* re = nullptr;
            long v = -1;
            if (sync && sync->Read(spancom::opc::OPC_DS_DEVICE, 1, &rc, &st, &re) == S_OK && st != nullptr &&
                st[0].vDataValue.vt == VT_I4) {
                v = st[0].vDataValue.lVal;
            }
            if (st != nullptr) VariantClear(&st[0].vDataValue);
            CoTaskMemFree(st);
            CoTaskMemFree(re);
            return v;
        };
        auto row_has = [&](const char* label, const std::string& part) {
            for (const spancom::cfgtool::Row& r : spancom::cfgtool::monitor(nodes.b.path())) {
                if (r.label == label && r.value.find(part) != std::string::npos) return true;
            }
            return false;
        };
        auto print_monitor = [&] {
            for (const spancom::cfgtool::Row& r : spancom::cfgtool::monitor(nodes.b.path())) {
                std::printf("    monitor  %s: %s\n", r.label.c_str(), r.value.c_str());
            }
        };
        const long before = reconnect_item();
        std::printf("    status item ReconnectCount: %ld\n", before);
        CHECK(before >= 0);
        CHECK(wait_for([&] { return row_has("Local clients", "to-server: 1 session(s), 1 group(s), 5 item(s)"); },
                       5000));
        CHECK(wait_for([&] { return row_has("Link", "reconnects " + std::to_string(before)); }, 5000));
        print_monitor();
        // The server side goes away and comes back: one reconnection.
        CHECK(nodes.pa.ctrl_break());
        CHECK(nodes.pa.wait(15000) == 0);
        Child again;
        CHECK(again.start(L"console --data \"" + nodes.a.path() + L"\""));
        CHECK(wait_for([&] { return reconnect_item() == before + 1; }, 30000));
        const long after = reconnect_item();
        std::printf("    status item ReconnectCount after the restart: %ld\n", after);
        CHECK(wait_for([&] { return row_has("Link", "reconnects " + std::to_string(after)); }, 5000));
        print_monitor();
        sync.Reset();
        items.Reset();
        c.close();
        again.ctrl_break();
        again.wait(15000);
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

// ---------------------------------------------------------------- review M-09
// Lab facts for the owner (read only; no administrator rights): which access
// permission a SpanCOM service process gets from COM. Review M-09 suspects
// the machine's default applies, because the service neither maps its
// program name to its AppID nor calls CoInitializeSecurity. Run by
// tests/service/run-m09-facts.cmd; the output goes to the next session.

namespace {

// The DACL of a self-relative descriptor stored in a registry value, as SDDL,
// with a plain reading of the COM rights per entry.
std::string describe_com_permission(HKEY root, const wchar_t* key, const wchar_t* value) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, key, 0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return "key absent";
    DWORD type = 0;
    DWORD size = 0;
    std::string out;
    if (RegQueryValueExW(k, value, nullptr, &type, nullptr, &size) != ERROR_SUCCESS || type != REG_BINARY ||
        size == 0) {
        RegCloseKey(k);
        return "value absent (Windows' built-in default applies)";
    }
    std::vector<BYTE> sd(size);
    RegQueryValueExW(k, value, nullptr, &type, sd.data(), &size);
    RegCloseKey(k);
    LPWSTR sddl = nullptr;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(sd.data(), SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
                                                             &sddl, nullptr) &&
        sddl != nullptr) {
        out = spancom::to_utf8(sddl);
        LocalFree(sddl);
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL dacl = nullptr;
    if (GetSecurityDescriptorDacl(sd.data(), &present, &dacl, &defaulted) && present && dacl != nullptr) {
        for (DWORD i = 0; i < dacl->AceCount; ++i) {
            void* ace = nullptr;
            if (!GetAce(dacl, i, &ace)) continue;
            const ACE_HEADER* h = static_cast<const ACE_HEADER*>(ace);
            if (h->AceType != ACCESS_ALLOWED_ACE_TYPE && h->AceType != ACCESS_DENIED_ACE_TYPE) continue;
            const ACCESS_ALLOWED_ACE* a = static_cast<const ACCESS_ALLOWED_ACE*>(ace);
            LPWSTR sid = nullptr;
            ConvertSidToStringSidW(const_cast<DWORD*>(&a->SidStart), &sid);
            const DWORD m = a->Mask;
            out += "\n        " + std::string(h->AceType == ACCESS_ALLOWED_ACE_TYPE ? "allow " : "deny  ") +
                   (sid != nullptr ? spancom::to_utf8(sid) : "?") + ": " + ((m & 2) ? "local " : "") +
                   ((m & 4) ? "REMOTE " : "") + ((m & 1) && !(m & 6) ? "(old form: local and remote)" : "");
            if (sid != nullptr) LocalFree(sid);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("manual.m09_com_security_facts") {
    std::printf("    Review M-09: where the SpanCOM service's COM access permission comes from.\n");
    HKEY k = nullptr;
    const bool mapped = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\AppID\\spancom.exe", 0,
                                      KEY_READ | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS;
    if (k != nullptr) RegCloseKey(k);
    std::printf("    1. program name mapped to an AppID (AppID\\spancom.exe): %s\n", mapped ? "yes" : "no");
    std::printf("    2. the service calls CoInitializeSecurity itself: no (src/service/host.cpp, by reading)\n");
    std::printf("    3. so COM applies the computer's default access permission\n");
    std::printf("       (HKLM\\SOFTWARE\\Microsoft\\Ole, DefaultAccessPermission):\n        %s\n",
                describe_com_permission(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Ole", L"DefaultAccessPermission")
                    .c_str());
    std::printf("    4. the machine-wide limit (MachineAccessRestriction):\n        %s\n",
                describe_com_permission(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Ole", L"MachineAccessRestriction")
                    .c_str());
    std::printf("    5. what SpanCOM registers for its AppID (local only), for comparison: see the AppID key "
                "{...} under HKLM\\SOFTWARE\\Classes\\AppID when a service is installed.\n");
    std::printf("    Paste this output to the next session. Any \"REMOTE\" in 3 that 4 also allows means remote\n"
                "    computers could call the service's OPC objects with a valid account (review M-09).\n");
    CHECK(true);
}

// ---------------------------------------------------------------- WP-5.1
// Licence and trial session (LIC-001..003, TC-601, TC-602, ADR-0044).

namespace {

using spancom::test::test_licence;

// One status item of a client of the tunnel, added while the link is up
// (a new group needs the link) and read at any time after (the client-side
// node answers status items itself, WP-4.5).
struct StatusItem {
    Microsoft::WRL::ComPtr<spancom::opc::IOPCItemMgt> items;
    Microsoft::WRL::ComPtr<spancom::opc::IOPCSyncIO> sync;
    spancom::opc::OPCHANDLE group = 0;
    spancom::opc::OPCHANDLE item = 0;

    bool add(LiveClient& c, const wchar_t* name) {
        DWORD revised = 0;
        if (!c.server || FAILED(c.server->AddGroup(L"lic", TRUE, 500, 1, nullptr, nullptr, 0, &group, &revised,
                                                    spancom::opc::IID_IOPCItemMgt,
                                                    reinterpret_cast<LPUNKNOWN*>(items.GetAddressOf())))) {
            return false;
        }
        std::wstring id = std::wstring(L"_SpanCOM.") + name;
        spancom::opc::OPCITEMDEF def = {};
        def.szItemID = &id[0];
        def.bActive = TRUE;
        spancom::opc::OPCITEMRESULT* res = nullptr;
        HRESULT* err = nullptr;
        const bool ok = items->AddItems(1, &def, &res, &err) == S_OK && res != nullptr;
        if (ok) item = res[0].hServer;
        CoTaskMemFree(res);
        CoTaskMemFree(err);
        items.As(&sync);
        return ok && sync;
    }
    std::wstring read() {
        std::wstring out = L"?";
        spancom::opc::OPCITEMSTATE* st = nullptr;
        HRESULT* re = nullptr;
        if (sync && sync->Read(spancom::opc::OPC_DS_DEVICE, 1, &item, &st, &re) == S_OK && st != nullptr) {
            if (st[0].vDataValue.vt == VT_BSTR) out = st[0].vDataValue.bstrVal;
            VariantClear(&st[0].vDataValue);
        }
        CoTaskMemFree(st);
        CoTaskMemFree(re);
        return out;
    }
    void release() {
        sync.Reset();
        items.Reset();
    }
};

// Node A (server side) and node B (client side) as console processes, with
// licences and trial times of their own.
struct LicenceNodes {
    DataRoot a;
    DataRoot b;
    std::string fa;
    std::string fb;
    spancom::config::Config ca;
    spancom::config::Config cb;
    Child pa;
    Child pb;

    LicenceNodes() {
        fa = spancom::test::make_identity(a, "node-a");
        fb = spancom::test::make_identity(b, "node-b");
        const std::uint16_t port = spancom::test::free_port();
        ca = spancom::test::listen_config("node-a", port, fb);
        ca.exposures.push_back(LiveNodes::exposure("SpanCOM.TestSim.1"));
        cb = spancom::test::dial_config("node-b", port, fa);
        cb.remotes.push_back(LiveNodes::remote("SpanCOM.TestSim.1", "SpanCOM.LiveA.Remote"));
        CHECK(spancom::test::write_config(a, ca));
        CHECK(spancom::test::write_config(b, cb));
    }
    bool start(const wchar_t* trial_a, const wchar_t* trial_b) {
        bool ok = pa.start(L"console --data \"" + a.path() + L"\"" + trial_a);
        ok = pb.start(L"console --data \"" + b.path() + L"\"" + trial_b) && ok;
        return ok && wait_for([&] {
                   return status_field(a, "links.0.state") == "up" && status_field(b, "links.0.state") == "up";
               }, 15000);
    }
    void stop_b() {
        pb.ctrl_break();
        pb.wait(15000);
    }
    ~LicenceNodes() {
        stop_b();
        pa.ctrl_break();
        pa.wait(15000);
    }
};

}  // namespace

TEST_CASE("service.tc601_licence_states") {
    // TC-601 through the host: a valid licence is in force; an altered file
    // is refused with the reason and the trial runs; an expired file is
    // refused with its date. The running host takes each up within seconds.
    spancom::transport::WinsockScope winsock;
    DataRoot a;
    const std::string fa = spancom::test::make_identity(a, "node-a");
    const std::string good = test_licence({fa, std::string(64, 'b')});
    if (good.empty()) {
        std::printf("    this build trusts another licence key: nothing to check\n");
        return;
    }
    CHECK(spancom::test::write_all(a.path() + L"\\licence.lic", good));
    CHECK(spancom::test::write_config(a, spancom::test::listen_config("node-a", spancom::test::free_port(),
                                                                      std::string(64, 'b'))));
    svc::Host h(options(a));
    CHECK(h.start().ok());
    CHECK(wait_for([&] { return status_field(a, "licence.state") == "licensed"; }, 5000));
    std::printf("    valid: state %s, licensee %s, features %s, expires %s, test key %s\n",
                status_field(a, "licence.state").c_str(), status_field(a, "licence.licensee").c_str(),
                status_field(a, "licence.features").c_str(), status_field(a, "licence.expires").c_str(),
                status_field(a, "licence.test_key").c_str());
    CHECK_STR_EQ(status_field(a, "licence.licensee"), "Example plant");
    CHECK_STR_EQ(status_field(a, "licence.features"), "DA");
    CHECK(status_field(a, "licence.test_key").compare(0, 4, "true") == 0);  // a JSON value, not a string
    // Altered while running.
    std::string altered = good;
    altered.replace(altered.find("Example plant"), 13, "Example plbnt");
    Sleep(1100);  // a new last-write time
    CHECK(spancom::test::write_all(a.path() + L"\\licence.lic", altered));
    CHECK(wait_for([&] { return status_field(a, "licence.state") == "trial"; }, 5000));
    std::printf("    altered: state %s, problem: %s, trial left %s s\n", status_field(a, "licence.state").c_str(),
                status_field(a, "licence.problem").c_str(), status_field(a, "licence.trial_left_s").c_str());
    CHECK(status_field(a, "licence.problem").find("the signature does not match") != std::string::npos);
    // Expired.
    Sleep(1100);
    CHECK(spancom::test::write_all(a.path() + L"\\licence.lic",
                                   test_licence({fa}, "DA", "2020-01-31", "2019-01-01")));
    CHECK(wait_for([&] { return status_field(a, "licence.problem") == "the licence expired on 2020-01-31"; }, 5000));
    std::printf("    expired: state %s, problem: %s\n", status_field(a, "licence.state").c_str(),
                status_field(a, "licence.problem").c_str());
    CHECK_STR_EQ(status_field(a, "licence.state"), "trial");
    h.stop();
    const std::string audit = spancom::test::read_all(a.path() + L"\\data\\audit.log");
    CHECK(audit.find("licence") != std::string::npos);
}

TEST_CASE("service.tc602_trial_ends_links") {
    // TC-602 (LIC-002): without a licence everything works for the trial
    // time; then the link closes with a clear message, the status item says
    // so, and a restart gives a new trial session.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    spancom::transport::WinsockScope winsock;
    {
        LicenceNodes nodes;
        CHECK(nodes.start(L"", L" --trial-seconds 8"));
        const ULONGLONG t0 = GetTickCount64();
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveClient c;
        CHECK(SUCCEEDED(c.open(L"SpanCOM.LiveA.Remote")));
        CHECK(c.status() == S_OK);
        StatusItem licence_state;
        CHECK(licence_state.add(c, L"LicenceState"));
        const std::wstring during = licence_state.read();
        std::printf("    during the trial: status S_OK, LicenceState \"%ls\", status file \"%s\"\n", during.c_str(),
                    status_field(nodes.b, "links.0.licence").c_str());
        CHECK(during.compare(0, 7, L"trial: ") == 0);
        CHECK_STR_EQ(status_field(nodes.b, "licence.state"), "trial");
        CHECK(wait_for([&] { return status_field(nodes.b, "links.0.state") == "stopped"; }, 15000));
        std::printf("    link stopped after %llu ms\n", GetTickCount64() - t0);
        CHECK(GetTickCount64() - t0 >= 6000);
        const std::string why = status_field(nodes.b, "links.0.last_error");
        std::printf("    last_error: %s\n", why.c_str());
        CHECK(why.find("The trial session ended after 8 s: this link is not covered by a licence.") == 0);
        CHECK_STR_EQ(status_field(nodes.b, "licence.state"), "trial ended");
        CHECK_STR_EQ(status_field(nodes.b, "links.0.licence"), "trial ended");
        const std::wstring after = licence_state.read();
        std::printf("    LicenceState after: \"%ls\"\n", after.c_str());
        CHECK(after == L"trial ended");
        // The server side lost its peer, and nothing restarts the link.
        CHECK(wait_for([&] { return status_field(nodes.a, "links.0.state") != "up"; }, 10000));
        Sleep(2000);
        CHECK_STR_EQ(status_field(nodes.b, "links.0.state"), "stopped");
        CHECK(spancom::test::read_all(nodes.b.path() + L"\\data\\audit.log").find("trial ended") != std::string::npos);
        CHECK(spancom::test::read_all(nodes.b.path() + L"\\data\\logs\\spancom.log").find("The trial session ended") !=
              std::string::npos);
        licence_state.release();
        c.close();
        // A restart gives a new trial session.
        nodes.stop_b();
        CHECK(nodes.pb.start(L"console --data \"" + nodes.b.path() + L"\" --trial-seconds 8"));
        CHECK(wait_for([&] { return status_field(nodes.b, "links.0.state") == "up"; }, 15000));
        std::printf("    after a restart: link %s, licence %s\n", status_field(nodes.b, "links.0.state").c_str(),
                    status_field(nodes.b, "licence.state").c_str());
        CHECK_STR_EQ(status_field(nodes.b, "licence.state"), "trial");
        LiveClient again;
        CHECK(SUCCEEDED(again.open(L"SpanCOM.LiveA.Remote")));
        CHECK(again.status() == S_OK);
        again.close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    run_opcsim(L"-unregserver");
}

TEST_CASE("service.licence_covers_pair") {
    // ADR-0044 point 2: a licence listing both nodes keeps the link past
    // the trial time on both sides.
    spancom::transport::WinsockScope winsock;
    LicenceNodes nodes;
    const std::string pair = test_licence({nodes.fa, nodes.fb});
    if (pair.empty()) {
        std::printf("    this build trusts another licence key: nothing to check\n");
        return;
    }
    CHECK(spancom::test::write_all(nodes.a.path() + L"\\licence.lic", pair));
    CHECK(spancom::test::write_all(nodes.b.path() + L"\\licence.lic", pair));
    CHECK(nodes.start(L" --trial-seconds 3", L" --trial-seconds 3"));
    Sleep(7000);
    std::printf("    after 7 s: A %s (%s), B %s (%s)\n", status_field(nodes.a, "links.0.state").c_str(),
                status_field(nodes.a, "links.0.licence").c_str(), status_field(nodes.b, "links.0.state").c_str(),
                status_field(nodes.b, "links.0.licence").c_str());
    CHECK_STR_EQ(status_field(nodes.a, "links.0.state"), "up");
    CHECK_STR_EQ(status_field(nodes.b, "links.0.state"), "up");
    CHECK_STR_EQ(status_field(nodes.b, "links.0.licence"), "licensed to Example plant (DA), until 2099-12-31");
    CHECK_STR_EQ(status_field(nodes.a, "licence.state"), "licensed");
}

TEST_CASE("service.licence_without_da_refused") {
    // LIC-003 through the host: the server side's licence lacks DA, so the
    // connector refuses the session; the link itself stays up.
    if (GetConsoleWindow() == nullptr) AllocConsole();
    CHECK(run_opcsim(L"-regserver") == 0);
    spancom::transport::WinsockScope winsock;
    {
        LicenceNodes nodes;
        const std::string hda = test_licence({nodes.fa, nodes.fb}, "HDA");
        if (hda.empty()) {
            std::printf("    this build trusts another licence key: nothing to check\n");
        } else {
            CHECK(spancom::test::write_all(nodes.a.path() + L"\\licence.lic", hda));
            CHECK(nodes.start(L"", L""));
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            LiveClient c;
            const HRESULT hr = c.open(L"SpanCOM.LiveA.Remote");
            std::printf("    open with an HDA-only licence on the server side: 0x%08lX\n",
                        static_cast<unsigned long>(hr));
            CHECK(FAILED(hr) || FAILED(c.status()));
            c.close();
            CHECK_STR_EQ(status_field(nodes.a, "links.0.state"), "up");
            if (SUCCEEDED(com)) CoUninitialize();
        }
    }
    run_opcsim(L"-unregserver");
}

TEST_CASE("service.remove_recorded_registrations") {
    // WP-5.2: "service remove" also removes the OPC server registrations the
    // host recorded, so an uninstall leaves none behind (current-user scope
    // here; the machine scope in manual.setup_as_administrator).
    DataRoot a;
    CreateDirectoryW((a.path() + L"\\data").c_str(), nullptr);
    const GUID clsid = spancom::facade::class_id_for("node-remove-test", L"SpanCOM.RemoveTest.1");
    spancom::facade::ClassRegistration reg;
    reg.prog_id = L"SpanCOM.RemoveTest.1";
    reg.description = L"removal test";
    reg.local_server = L"\"C:\\nowhere\\spancom.exe\" console";
    CHECK(spancom::facade::register_class(spancom::facade::Scope::current_user, clsid, reg).ok());
    const std::wstring key = L"Software\\Classes\\CLSID\\" + spancom::facade::guid_text(clsid);
    HKEY k = nullptr;
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS);
    if (k != nullptr) RegCloseKey(k);
    CHECK(spancom::test::write_all(a.path() + L"\\data\\registered.txt",
                                   spancom::to_utf8(spancom::facade::guid_text(clsid)) + " SpanCOM.RemoveTest.1\n"));
    const spancom::Error e = svc::remove_recorded_registrations(a.path(), false);
    std::printf("    removal: %s\n", e.to_string().c_str());
    CHECK(e.ok());
    k = nullptr;
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS);
    if (k != nullptr) RegCloseKey(k);
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\SpanCOM.RemoveTest.1", 0, KEY_READ, &k) !=
          ERROR_SUCCESS);
    CHECK(spancom::test::read_all(a.path() + L"\\data\\registered.txt").empty());
    // No file: nothing to do, no error.
    DataRoot b;
    CHECK(svc::remove_recorded_registrations(b.path(), false).ok());
    spancom::facade::unregister_class(spancom::facade::Scope::current_user, clsid, reg.prog_id);  // in any case
}
