// Command line (M-12, WP-4.1). Not written yet: sub-task 3 fills it in.
#include "cli/cli.h"

namespace spancom {
namespace cli {

int run(const std::vector<std::wstring>& args, std::string* out) {
    (void)args;
    out->append("not written yet\n");
    return kExitFailed;
}

bool is_command(const std::vector<std::wstring>& args) {
    (void)args;
    return false;
}

}  // namespace cli
}  // namespace spancom
