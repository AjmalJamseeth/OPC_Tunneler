// Stub (WP-1.1 sub-task 2): tests must fail until sub-task 5.
#include "core/config.h"

namespace spancom {
namespace config {

const char* role_name(Role) { return ""; }
const char* link_mode_name(LinkMode) { return ""; }
bool operator==(const Config&, const Config&) { return false; }
std::string ConfigError::to_string() const { return std::string(); }
bool parse(const std::string&, Config*, ConfigError* error) {
    error->reason = "stub";
    return false;
}
bool validate(const Config&, ConfigError* error) {
    error->reason = "stub";
    return false;
}
std::string to_json(const Config&) { return std::string(); }

}  // namespace config
}  // namespace spancom
