#include "core/config_diff.h"

namespace spancom {
namespace config {

ConfigChanges compare(const Config& before, const Config& after) {
    (void)before;
    (void)after;
    return ConfigChanges();  // WP-4.4 sub-task 3
}

}  // namespace config
}  // namespace spancom
