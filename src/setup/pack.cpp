// spancom-pack (WP-5.2, ADR-0045): writes the setup program's payload, a ZIP
// of stored entries. Build tool; never shipped.
//
//   spancom-pack <out.zip> <name>=<file> [<name>=<file> ...]
#include <cstdio>
#include <string>

#include "core/config_store.h"
#include "core/text.h"
#include "diag/support_bundle.h"

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::printf("usage: spancom-pack <out.zip> <name>=<file> ...\n");
        return 2;
    }
    spancom::diag::ZipWriter zip;
    spancom::Error e = zip.open(argv[1]);
    for (int i = 2; e.ok() && i < argc; ++i) {
        const std::wstring arg = argv[i];
        const std::size_t eq = arg.find(L'=');
        if (eq == std::wstring::npos) {
            std::printf("not <name>=<file>: %s\n", spancom::to_utf8(arg).c_str());
            return 2;
        }
        spancom::Result<std::string> bytes = spancom::config::read_file(arg.substr(eq + 1), 64u << 20);
        if (!bytes.ok()) {
            std::printf("%s: %s\n", spancom::to_utf8(arg.substr(eq + 1)).c_str(), bytes.error().to_string().c_str());
            return 1;
        }
        e = zip.add(spancom::to_utf8(arg.substr(0, eq)), bytes.value());
    }
    const spancom::Error closed = zip.close();
    if (!e.ok() || !closed.ok()) {
        std::printf("%s\n", (!e.ok() ? e : closed).to_string().c_str());
        return 1;
    }
    return 0;
}
