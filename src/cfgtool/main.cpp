// spancom-cfg.exe, the configuration tool (M-13, WP-4.2; CFG-002; ADR-0003).
//
//   spancom-cfg [--data <folder>] [--name <service>] [--self-test]
//
// Exit codes: 0 closed normally (or self-test passed), 1 a window could not
// be built, 2 wrong command line.
#include <windows.h>
#include <shellapi.h>

#include <string>

#include "cfgtool/ui.h"
#include "security/crypto.h"

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return 2;
    }
    spancom::cfgtool::ToolOptions options;
    bool ok = true;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--self-test") {
            options.self_test = true;
        } else if ((a == L"--data" || a == L"--name") && i + 1 < argc) {
            (a == L"--data" ? options.root : options.service_name) = argv[++i];
        } else {
            ok = false;
        }
    }
    LocalFree(argv);
    if (!ok) {
        return 2;
    }
    // Pairing commands need the crypto library, for the life of the process.
    spancom::security::CryptoScope crypto;
    if (!crypto.status().ok()) {
        return 1;
    }
    return spancom::cfgtool::run_tool(instance, options);
}
