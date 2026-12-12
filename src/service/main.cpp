// SpanCOM OPC Tunneler executable (M-01, WP-2.11; M-12, WP-4.1).
//
//   spancom version
//   spancom console   [--data <folder>] [--trial-seconds <n>]
//                                             the host in this console window
//   spancom service   [--data <folder>]       entered by the Service Control Manager
//   spancom <group> <command> ...             the command line (src/cli, ADR-0033)
//   spancom help [<group>]
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

#include "core/text.h"
#include "cli/cli.h"
#include "core/version.h"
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
    std::uint64_t trial_ms = 0;  // 0: the full trial (WP-5.1)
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
        } else if (k == L"--trial-seconds") {
            // A shorter trial session for tests and demonstrations (ADR-0044
            // point 6); never longer than the 2 hours of LIC-002.
            const long s = std::wcstol(v.c_str(), nullptr, 10);
            if (s < 1 || s > 7200) {
                a.ok = false;
            } else {
                a.trial_ms = static_cast<std::uint64_t>(s) * 1000u;
            }
        } else {
            a.ok = false;
        }
    }
    return a;
}

int usage() {
    std::string out;
    spancom::cli::run(std::vector<std::wstring>(1, L"help"), &out);
    std::fwrite(out.data(), 1, out.size(), stdout);
    return spancom::cli::kExitUsage;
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
    if (a.trial_ms != 0) o.trial_ms = a.trial_ms;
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
    const std::vector<std::wstring> words(argv + 1, argv + argc);
    if (words.empty() || words[0] == L"version") {
        std::printf("%s\n", spancom::version::full().c_str());
        return 0;
    }
    if (spancom::cli::is_command(words) ||
        (words[0] != L"console" && words[0] != L"service")) {
        // The command line (WP-4.1). Pairing needs the crypto library.
        spancom::security::CryptoScope crypto;
        if (!crypto.status().ok()) {
            std::printf("%s\n", crypto.status().to_string().c_str());
            return spancom::cli::kExitFailed;
        }
        std::string out;
        const int code = spancom::cli::run(words, &out);
        std::fwrite(out.data(), 1, out.size(), stdout);
        return code;
    }
    const Args a = parse(argc, argv);
    if (!a.ok) {
        return usage();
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
