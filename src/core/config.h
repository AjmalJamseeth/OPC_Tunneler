// Configuration model and validation (M-02, CFG-001). The file layout is
// Part 2, Appendix C; the field table with ranges and defaults is in
// docs/wp/WP-1.1.md. Strings are UTF-8.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"
#include "core/json.h"
#include "core/log.h"

namespace spancom {
namespace config {

const int kSchemaVersion = 1;

// Default TCP port of a link whose port is 0 (NET-001; ADR-0011).
const std::uint16_t kDefaultPort = 4855;

enum class Role { server_side, client_side, both };
enum class LinkMode { listen, dial };
enum class QualityOnLoss { bad_comm_failure };

const char* role_name(Role role);          // "server-side", ...
const char* link_mode_name(LinkMode mode); // "listen", "dial"

struct Reconnect {
    std::uint32_t first_ms = 1000;
    std::uint32_t max_ms = 30000;
};

struct Link {
    std::string name;
    LinkMode mode = LinkMode::listen;
    std::string address;
    std::uint16_t port = 0;  // 0: the default port
    std::string peer_fingerprint;
    std::vector<std::string> allow;
    std::uint32_t keepalive_ms = 2000;
    std::uint32_t missed = 3;
    std::uint32_t call_timeout_ms = 30000;
    Reconnect reconnect;
    bool compression = true;
};

// The port a link uses: its own, or kDefaultPort when it is 0.
std::uint16_t effective_port(const Link& link);

struct Rules {
    std::vector<std::string> browse;
    std::vector<std::string> read;
    std::vector<std::string> write;
};

struct Buffer {
    bool enabled = false;
    std::uint32_t max_mb = 64;
};

struct Exposure {
    std::string link;
    std::string server;
    bool read_only = true;
    bool has_rules = false;  // false: no item rules at all
    Rules rules;
    Buffer buffer;
    bool trace = false;  // DGN-003, WP-4.6: protocol trace of its sessions
};

struct Remote {
    std::string link;
    std::string server;
    std::string local_progid;  // defaults to server
    QualityOnLoss quality_on_loss = QualityOnLoss::bad_comm_failure;
    std::string status_branch = "_SpanCOM";
};

struct Config {
    int schema = kSchemaVersion;
    std::string node_name;
    Role role = Role::server_side;
    std::string service_account;
    LogLevel log_level = LogLevel::info;
    std::vector<Link> links;
    std::vector<Exposure> exposures;
    std::vector<Remote> remotes;
};

bool operator==(const Config& a, const Config& b);
inline bool operator!=(const Config& a, const Config& b) { return !(a == b); }

// Why a document was refused. line and column are 0 when the problem is not
// tied to one place (for example an empty file).
struct ConfigError {
    int line = 0;
    int column = 0;
    std::string path;    // "links[1].keepalive_ms"; empty for the document
    std::string reason;  // plain language
    bool newer_version = false;  // the file was written by a newer product version

    // "line 7, column 21: links[1].keepalive_ms: must be between 250 and
    // 60000 (found 100)"
    std::string to_string() const;
};

// Parses and validates a document. On failure returns false with the first
// problem found in document order.
bool parse(const std::string& text, Config* out, ConfigError* error);

// Validates a configuration object (the same rules as parse; positions 0).
bool validate(const Config& config, ConfigError* error);

// The configuration as a JSON document. Every field is written, defaults
// included, so that the file shows what is in force.
std::string to_json(const Config& config);

}  // namespace config
}  // namespace spancom
