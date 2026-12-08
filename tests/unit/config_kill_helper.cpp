// Helper for core.store_kill_during_save (WP-1.1). Saves configuration A and B
// alternately to the file named on the command line until it is killed.
// After two complete saves it creates "<file>.ready". Each written chunk is
// followed by a short pause, so that most kills land while a file is being
// written (without it a save is one system call and a kill almost never hits
// it). Test code only.
#include <windows.h>

#include <cstdio>
#include <string>

#include "config_kill_shared.h"
#include "core/config_store.h"

namespace {

void slow_down(std::size_t) { Sleep(4); }

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: config_kill_helper <file>\n");
        return 2;
    }
    const std::wstring path = argv[1];
    spancom::config::set_write_hook_for_tests(&slow_down);
    spancom::config::Store store(path);
    const spancom::config::Config configs[2] = {spancom::test::kill_config(0),
                                                spancom::test::kill_config(1)};
    // Safety net: never run longer than one minute if the test dies.
    const ULONGLONG start = GetTickCount64();
    for (unsigned n = 0; GetTickCount64() - start < 60000; ++n) {
        const spancom::Error e = store.save(configs[n % 2]);
        if (!e.ok()) {
            std::fprintf(stderr, "save failed: %s\n", e.to_string().c_str());
            return 1;
        }
        if (n == 1) {
            HANDLE h = CreateFileW((path + L".ready").c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
            }
        }
    }
    return 0;
}
