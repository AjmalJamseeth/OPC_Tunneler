// Pre-flight check and firewall rule (M-11/M-12/M-13, WP-4.3; CFG-005,
// CFG-006; ADR-0034). Read-only checks of this computer, each finding with a
// plain remedy; the firewall rule shown, checked and applied.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/error.h"

namespace spancom {
namespace diag {

enum class Severity { ok, warning, problem };
const char* severity_name(Severity s);  // "ok", "warning", "problem"

struct Finding {
    std::string area;     // "OPC components", "OPC server", "Port", "Clock", "System"
    std::string subject;  // what was checked: an interface, a ProgID, a port
    Severity severity = Severity::ok;
    std::string detail;   // what was found
    std::string remedy;   // what to do; empty when ok
};

// ---- Single checks.

// The OPC interfaces whose proxy/stub must be registered (ADR-0034 point 5).
struct NamedIid {
    const char* name;
    IID iid;
};
const std::vector<NamedIid>& opc_interfaces();

// One finding per interface and registry view (32-bit, and 64-bit in the
// modern build).
std::vector<Finding> check_proxy_stubs(const std::vector<NamedIid>& interfaces);

// The server named by ProgID: installed, 32/64-bit, launch and access rights
// of the account (SID text) under DCOM permissions, "interactive user".
std::vector<Finding> check_server_access(const std::wstring& prog_id, const std::string& account_sid);

// Whether a listening link's address and port are free; when not, which
// program holds them.
Finding check_port(const std::string& link, const std::string& address, std::uint16_t port);

std::vector<Finding> check_clock();
std::vector<Finding> check_system();

// ---- The whole report for a configuration (CFG-006). account_sid: the
// service account's SID (ADR-0034 point 4).
std::vector<Finding> preflight(const config::Config& config, const std::string& account_sid);

// Text for the command line and the tool, one finding per line with its
// remedy below; ends with a summary line.
std::string format(const std::vector<Finding>& findings);
bool has_problem(const std::vector<Finding>& findings);

// The SID (text) of the configured service account; LocalSystem when empty.
Result<std::string> service_account_sid(const config::Config& config);

// ---- Firewall rule (CFG-005).
struct FirewallRule {
    std::string name;                 // "SpanCOM OPC Tunneler - <link>"
    std::string link;
    std::uint16_t port = 0;
    std::wstring program;             // full path of spancom.exe
    std::vector<std::string> remote;  // addresses or ranges; empty: any
};

// One rule per listening link. program: the full path of spancom.exe.
std::vector<FirewallRule> firewall_rules(const config::Config& config, const std::wstring& program);

// The equivalent netsh line.
std::string netsh_command(const FirewallRule& rule);

// True when an enabled inbound rule of that name allows TCP on the port for
// the program.
Result<bool> firewall_rule_present(const FirewallRule& rule);

// Adds the rule, replacing one of the same name. Needs administrator rights.
Error apply_firewall_rule(const FirewallRule& rule);
Error remove_firewall_rule(const std::string& name);

}  // namespace diag
}  // namespace spancom
