// WP-2.11: service host (M-01; TUN-001, TUN-002, REL-009).
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include <wrl/client.h>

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
    bool ctrl_break() { return GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pi.dwProcessId) != 0; }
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
