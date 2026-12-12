// Pre-flight check and firewall rule (WP-4.3). Not written yet: sub-tasks 3 and 4.
#include "diag/preflight.h"

namespace spancom {
namespace diag {

const char* severity_name(Severity) { return ""; }
const std::vector<NamedIid>& opc_interfaces() {
    static const std::vector<NamedIid> none;
    return none;
}
std::vector<Finding> check_proxy_stubs(const std::vector<NamedIid>&) { return std::vector<Finding>(); }
std::vector<Finding> check_server_access(const std::wstring&, const std::string&) { return std::vector<Finding>(); }
Finding check_port(const std::string&, const std::string&, std::uint16_t) { return Finding(); }
std::vector<Finding> check_clock() { return std::vector<Finding>(); }
std::vector<Finding> check_system() { return std::vector<Finding>(); }
std::vector<Finding> preflight(const config::Config&, const std::string&) { return std::vector<Finding>(); }
std::string format(const std::vector<Finding>&) { return std::string(); }
bool has_problem(const std::vector<Finding>&) { return false; }
Result<std::string> service_account_sid(const config::Config&) { return std::string(); }
std::vector<FirewallRule> firewall_rules(const config::Config&, const std::wstring&) { return std::vector<FirewallRule>(); }
std::string netsh_command(const FirewallRule&) { return std::string(); }
Result<bool> firewall_rule_present(const FirewallRule&) { return false; }
Error apply_firewall_rule(const FirewallRule&) { return Error(ErrorCode::internal, "not written yet"); }
Error remove_firewall_rule(const std::string&) { return Error(ErrorCode::internal, "not written yet"); }

}  // namespace diag
}  // namespace spancom
