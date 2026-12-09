// SpanCOM OPC Tunneler service executable (M-01, WP-2.11).
//
//   spancom version
//   spancom console   [--data <folder>]       the host in this console window
//   spancom service   [--data <folder>]       entered by the Service Control Manager
//   spancom install   [--data <folder>] [--account <name> [--password <pw>]] [--name <service>]
//   spancom uninstall [--name <service>]
//   spancom servers                          the OPC DA servers installed here
//
// install and uninstall need administrator rights. The full command line
// (WP-4.1) adds the commands of the tools.
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

#include "core/text.h"
#include "core/version.h"
#include "discovery/discovery.h"
#include "security/crypto.h"
#include "service/host.h"
#include "service/service_control.h"

namespace svc = spancom::service;

namespace {

struct Args {
    std::wstring command;
    std::wstring data;
    std::wstring account;
    std::wstring password;
    std::wstring name = svc::kServiceName;
    bool ok = true;
};

Args parse(int argc, wchar_t** argv) {
    Args a;
    if (argc > 1) {
        a.command = argv[1];
    }
    for (int i = 2; i < argc; ++i) {
        const std::wstring k = argv[i];
        if (i + 1 >= argc) {
            a.ok = false;
            break;
        }
        const std::wstring v = argv[++i];
        if (k == L"--data") {
            a.data = v;
        } else if (k == L"--account") {
            a.account = v;
        } else if (k == L"--password") {
            a.password = v;
        } else if (k == L"--name") {
            a.name = v;
        } else {
            a.ok = false;
        }
    }
    return a;
}

int usage() {
    std::printf(
        "usage:\n"
        "  spancom version\n"
        "  spancom console   [--data <folder>]\n"
        "  spancom service   [--data <folder>]   (started by Windows)\n"
        "  spancom install   [--data <folder>] [--account <name> [--password <pw>]] "
        "[--name <service>]\n"
        "  spancom uninstall [--name <service>]\n"
        "  spancom servers\n");
    return 2;
}

// ------------------------------------------------------------- console mode

HANDLE g_stop = nullptr;

BOOL WINAPI on_console_event(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT ||
        type == CTRL_SHUTDOWN_EVENT) {
        SetEvent(g_stop);
        return TRUE;
    }
    return FALSE;
}

int run_console(const Args& a) {
    svc::HostOptions o;
    o.data_root = a.data;
    svc::Host host(o);
    std::printf("%s\ndata folder: %s\n", spancom::version::full().c_str(),
                spancom::to_utf8(host.data_root()).c_str());
    const spancom::Error e = host.start();
    if (!e.ok()) {
        std::printf("cannot start: %s\n", e.to_string().c_str());
        return 1;
    }
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_stop == nullptr) {
        std::printf("cannot create the stop event (Windows error %lu)\n", GetLastError());
        host.stop();
        return 1;
    }
    SetConsoleCtrlHandler(&on_console_event, TRUE);
    std::printf("running; status in %s; press Ctrl+C to stop\n",
                spancom::to_utf8(host.status_path()).c_str());
    std::fflush(stdout);
    // A test-only fault, enabled by an environment variable, so that the
    // crash-dump path can be tested on the real program (REL-009).
    wchar_t crash[8] = {};
    if (GetEnvironmentVariableW(L"SPANCOM_TEST_CRASH", crash, 8) > 0 &&
        std::wcscmp(crash, L"1") == 0) {
        Sleep(500);
        RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    }
    WaitForSingleObject(g_stop, INFINITE);
    std::printf("stopping\n");
    host.stop();
    CloseHandle(g_stop);
    std::printf("stopped\n");
    return 0;
}

// ------------------------------------------------------------- service mode

std::wstring g_data;
std::wstring g_name = svc::kServiceName;

int run_host_as_service(svc::ServiceSession& session) {
    svc::HostOptions o;
    o.data_root = g_data;
    o.service_mode = true;
    o.service_name = g_name;
    svc::Host host(o);
    const spancom::Error e = host.start();
    if (!e.ok()) {
        return 1;  // reported to Windows as a service-specific error
    }
    session.running();
    session.wait_for_stop();
    host.stop();
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const Args a = parse(argc, argv);
    if (!a.ok) {
        return usage();
    }
    if (a.command == L"version" || a.command.empty()) {
        std::printf("%s\n", spancom::version::full().c_str());
        return 0;
    }
    if (a.command == L"install") {
        const spancom::Error e = svc::install_service(a.name, a.data, a.account, a.password);
        std::printf("%s\n", e.ok() ? "installed" : e.to_string().c_str());
        return e.ok() ? 0 : 1;
    }
    if (a.command == L"servers") {
        // TUN-005: the installed DA servers, as the component categories list
        // them (DA 2.05a 5.1). No server is started.
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com)) {
            std::printf("COM cannot be started (0x%08lX)\n", static_cast<unsigned long>(com));
            return 1;
        }
        spancom::Result<std::vector<spancom::discovery::ServerInfo>> found =
            spancom::discovery::list_da_servers();
        if (!found.ok()) {
            std::printf("%s\n", found.error().to_string().c_str());
            CoUninitialize();
            return 1;
        }
        for (const spancom::discovery::ServerInfo& s : found.value()) {
            const bool v1 = (s.versions & spancom::discovery::kDa10) != 0;
            const bool v2 = (s.versions & spancom::discovery::kDa20) != 0;
            const std::uint32_t views = s.versions & (spancom::discovery::kView32 |
                                                      spancom::discovery::kView64 |
                                                      spancom::discovery::kViewUser);
            const char* view = views == spancom::discovery::kViewUser ? "user"
                               : views == spancom::discovery::kView32 ? "32-bit"
                               : views == spancom::discovery::kView64 ? "64-bit"
                                                                      : "several";
            std::printf("%-50ls DA %s%s%-3s %-7s %ls\n", s.prog_id.c_str(), v1 ? "1.0" : "",
                        v1 && v2 ? "," : "", v2 ? "2.0" : "", view, s.description.c_str());
        }
        std::printf("%u server(s)\n", static_cast<unsigned>(found.value().size()));
        CoUninitialize();
        return 0;
    }
    if (a.command == L"uninstall") {
        const spancom::Error e = svc::uninstall_service(a.name);
        std::printf("%s\n", e.ok() ? "uninstalled" : e.to_string().c_str());
        return e.ok() ? 0 : 1;
    }
    // Both modes run the host: the crypto library first (thread safety,
    // PSA), for the whole life of the process.
    spancom::security::CryptoScope crypto;
    if (!crypto.status().ok()) {
        std::printf("%s\n", crypto.status().to_string().c_str());
        return 1;
    }
    if (a.command == L"console") {
        return run_console(a);
    }
    if (a.command == L"service") {
        g_data = a.data;
        g_name = a.name;
        return svc::run_as_service(a.name, &run_host_as_service);
    }
    return usage();
}
