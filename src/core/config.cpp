#include "core/config.h"

#include <initializer_list>
#include <map>

#include "core/net_address.h"

namespace spancom {
namespace config {

namespace {

// Limits from the field table (docs/wp/WP-1.1.md).
const std::size_t kMaxLinks = 64;
const std::size_t kMaxExposures = 1024;
const std::size_t kMaxRemotes = 1024;
const std::size_t kMaxAllow = 256;
const std::size_t kMaxPatterns = 1024;

const char* const kRoleNames[] = {"server-side", "client-side", "both"};
const char* const kModeNames[] = {"listen", "dial"};
const char* const kQualityNames[] = {"bad-comm-failure"};
const char* const kLevelNames[] = {"error", "warning", "info", "debug", "trace"};

struct Pos {
    int line = 0;
    int column = 0;
};

std::string join(const std::string& path, const std::string& key) {
    return path.empty() ? key : path + "." + key;
}

std::string index(const std::string& path, std::size_t i) {
    return path + "[" + std::to_string(i) + "]";
}

// Number of characters in UTF-8 text (continuation bytes not counted).
std::size_t char_count(const std::string& s) {
    std::size_t n = 0;
    for (char c : s) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
            ++n;
        }
    }
    return n;
}

std::string list_names(const char* const* names, std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        s += (i == 0 ? "" : ", ");
        s += names[i];
    }
    return s;
}

// Collects the first error and the positions of everything read, so that the
// cross-checks after reading can point at the right line.
class Checker {
public:
    explicit Checker(ConfigError* error) : error_(error) {}

    bool fail(Pos pos, const std::string& path, const std::string& reason) {
        error_->line = pos.line;
        error_->column = pos.column;
        error_->path = path;
        error_->reason = reason;
        return false;
    }
    bool fail_at(const std::string& path, const std::string& reason) {
        return fail(at(path), path, reason);
    }
    void mark_newer() { error_->newer_version = true; }

    void remember(const std::string& path, const json::Value& v) {
        Pos p;
        p.line = v.line();
        p.column = v.column();
        positions_[path] = p;
    }
    Pos at(const std::string& path) const {
        const auto it = positions_.find(path);
        return it == positions_.end() ? Pos() : it->second;
    }
    bool has(const std::string& path) const { return positions_.count(path) != 0; }

private:
    ConfigError* error_;
    std::map<std::string, Pos> positions_;
};

// ---- Field rules, shared by parse (with positions) and validate (without).

bool rule_range(Checker& ck, const std::string& path, std::int64_t v, std::int64_t lo,
                std::int64_t hi) {
    if (v < lo || v > hi) {
        return ck.fail_at(path, "must be between " + std::to_string(lo) + " and " +
                                    std::to_string(hi) + " (found " + std::to_string(v) + ")");
    }
    return true;
}

bool rule_length(Checker& ck, const std::string& path, const std::string& s, std::size_t lo,
                 std::size_t hi) {
    const std::size_t n = char_count(s);
    if (n < lo || n > hi) {
        if (lo == 0) {
            return ck.fail_at(path, "must be at most " + std::to_string(hi) +
                                        " characters long (found " + std::to_string(n) + ")");
        }
        return ck.fail_at(path, "must be " + std::to_string(lo) + " to " + std::to_string(hi) +
                                    " characters long (found " + std::to_string(n) + ")");
    }
    return true;
}

bool rule_count(Checker& ck, const std::string& path, std::size_t n, std::size_t max) {
    if (n > max) {
        return ck.fail_at(path, "at most " + std::to_string(max) + " entries allowed (found " +
                                    std::to_string(n) + ")");
    }
    return true;
}

bool rule_link_name(Checker& ck, const std::string& path, const std::string& s) {
    if (!rule_length(ck, path, s, 1, 64)) {
        return false;
    }
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return ck.fail_at(path, "may contain only letters, digits, '.', '_' and '-'");
        }
    }
    return true;
}

bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool rule_fingerprint(Checker& ck, const std::string& path, const std::string& s) {
    if (s.empty()) {
        return true;
    }
    bool ok = false;
    if (s.size() == 64) {
        ok = true;
        for (char c : s) {
            ok = ok && is_hex(c);
        }
    } else if (s.size() == 95) {  // 32 pairs and 31 colons
        ok = true;
        for (std::size_t i = 0; i < s.size(); ++i) {
            ok = ok && ((i % 3 == 2) ? s[i] == ':' : is_hex(s[i]));
        }
    }
    if (!ok) {
        return ck.fail_at(path,
                          "must be empty or 64 hexadecimal digits (a SHA-256 fingerprint; pairs "
                          "may be separated by ':')");
    }
    return true;
}

// A dialing link needs a host name or IP address; a listening link may name
// the local IP address to bind to (WP-1.2).
bool rule_link_address(Checker& ck, const std::string& path, const Link& l) {
    if (l.address.empty()) {
        return true;  // "required when dialing" is a relation check
    }
    if (l.mode == LinkMode::listen) {
        net::IpAddress a;
        if (!net::parse_ip(l.address, &a)) {
            return ck.fail_at(path, "a listening link binds to a local IP address; a host name "
                                    "is not accepted here (leave it empty for all addresses)");
        }
        return true;
    }
    if (!net::is_valid_address(l.address)) {
        return ck.fail_at(path, "must be an IP address or a host name");
    }
    return true;
}

// Every allow-list entry is an address or a range (SEC-004).
bool rule_allow(Checker& ck, const std::string& path, const std::vector<std::string>& allow) {
    for (std::size_t i = 0; i < allow.size(); ++i) {
        net::IpRange r;
        std::string reason;
        if (!net::parse_range(allow[i], &r, &reason)) {
            return ck.fail_at(index(path, i), reason);
        }
    }
    return true;
}

bool rule_strings(Checker& ck, const std::string& path, const std::vector<std::string>& v,
                  std::size_t max_count, std::size_t lo, std::size_t hi) {
    if (!rule_count(ck, path, v.size(), max_count)) {
        return false;
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (!rule_length(ck, index(path, i), v[i], lo, hi)) {
            return false;
        }
    }
    return true;
}

// Rules on single fields of the whole object. parse checks the same rules
// while reading; validate calls this.
bool check_fields(Checker& ck, const Config& c) {
    if (c.schema != kSchemaVersion) {
        return ck.fail_at("schema", "must be " + std::to_string(kSchemaVersion));
    }
    if (!rule_length(ck, "node.name", c.node_name, 1, 64) ||
        !rule_length(ck, "service.account", c.service_account, 0, 256) ||
        !rule_count(ck, "links", c.links.size(), kMaxLinks) ||
        !rule_count(ck, "exposures", c.exposures.size(), kMaxExposures) ||
        !rule_count(ck, "remotes", c.remotes.size(), kMaxRemotes)) {
        return false;
    }
    for (std::size_t i = 0; i < c.links.size(); ++i) {
        const Link& l = c.links[i];
        const std::string p = index("links", i);
        if (!rule_link_name(ck, p + ".name", l.name) ||
            !rule_length(ck, p + ".address", l.address, 0, 255) ||
            !rule_fingerprint(ck, p + ".peer_fingerprint", l.peer_fingerprint) ||
            !rule_link_address(ck, p + ".address", l) ||
            !rule_allow(ck, p + ".allow", l.allow) ||
            !rule_strings(ck, p + ".allow", l.allow, kMaxAllow, 1, 255) ||
            !rule_range(ck, p + ".keepalive_ms", l.keepalive_ms, 250, 60000) ||
            !rule_range(ck, p + ".missed", l.missed, 2, 10) ||
            !rule_range(ck, p + ".call_timeout_ms", l.call_timeout_ms, 1000, 600000) ||
            !rule_range(ck, p + ".reconnect.first_ms", l.reconnect.first_ms, 500, 10000) ||
            !rule_range(ck, p + ".reconnect.max_ms", l.reconnect.max_ms, 5000, 300000)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < c.exposures.size(); ++i) {
        const Exposure& x = c.exposures[i];
        const std::string p = index("exposures", i);
        if (!rule_length(ck, p + ".link", x.link, 1, 64) ||
            !rule_length(ck, p + ".server", x.server, 1, 255) ||
            !rule_strings(ck, p + ".rules.browse", x.rules.browse, kMaxPatterns, 1, 1024) ||
            !rule_strings(ck, p + ".rules.read", x.rules.read, kMaxPatterns, 1, 1024) ||
            !rule_strings(ck, p + ".rules.write", x.rules.write, kMaxPatterns, 1, 1024) ||
            !rule_range(ck, p + ".buffer.max_mb", x.buffer.max_mb, 1, 4096)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < c.remotes.size(); ++i) {
        const Remote& r = c.remotes[i];
        const std::string p = index("remotes", i);
        if (!rule_length(ck, p + ".link", r.link, 1, 64) ||
            !rule_length(ck, p + ".server", r.server, 1, 255) ||
            !rule_length(ck, p + ".local_progid", r.local_progid, 1, 255) ||
            !rule_length(ck, p + ".status_branch", r.status_branch, 0, 64)) {
            return false;
        }
    }
    return true;
}

// Rules across fields, after every field is known to be valid on its own.
bool check_relations(Checker& ck, const Config& c) {
    for (std::size_t i = 0; i < c.links.size(); ++i) {
        const Link& l = c.links[i];
        const std::string p = index("links", i);
        if (static_cast<std::uint64_t>(l.keepalive_ms) * l.missed < 750) {
            return ck.fail_at(p, "detection time keepalive_ms x missed must be at least 750 ms "
                                 "(found " +
                                     std::to_string(l.keepalive_ms * l.missed) + " ms)");
        }
        if (l.reconnect.max_ms < l.reconnect.first_ms) {
            const std::string rp = p + ".reconnect";
            return ck.fail(ck.has(rp) ? ck.at(rp) : ck.at(p), rp,
                           "max_ms must be not below first_ms (found max_ms " +
                               std::to_string(l.reconnect.max_ms) + ", first_ms " +
                               std::to_string(l.reconnect.first_ms) + ")");
        }
        if (l.mode == LinkMode::dial && l.address.empty()) {
            const std::string ap = p + ".address";
            return ck.fail(ck.has(ap) ? ck.at(ap) : ck.at(p), ap,
                           "an address is required when mode is dial");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (c.links[j].name == l.name) {
                return ck.fail_at(p + ".name", "the name \"" + l.name + "\" is already used by " +
                                                   index("links", j));
            }
        }
    }
    auto link_exists = [&c](const std::string& name) {
        for (const Link& l : c.links) {
            if (l.name == name) {
                return true;
            }
        }
        return false;
    };
    if (!c.exposures.empty() && c.role == Role::client_side) {
        return ck.fail_at("exposures",
                          "exposures need the role server-side or both (the role is client-side)");
    }
    for (std::size_t i = 0; i < c.exposures.size(); ++i) {
        const Exposure& x = c.exposures[i];
        const std::string p = index("exposures", i);
        if (!link_exists(x.link)) {
            return ck.fail_at(p + ".link", "there is no link named \"" + x.link + "\"");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (c.exposures[j].link == x.link && c.exposures[j].server == x.server) {
                return ck.fail_at(p + ".server", "\"" + x.server + "\" is already exposed on link \"" +
                                                     x.link + "\" by " + index("exposures", j));
            }
        }
    }
    if (!c.remotes.empty() && c.role == Role::server_side) {
        return ck.fail_at("remotes",
                          "remotes need the role client-side or both (the role is server-side)");
    }
    for (std::size_t i = 0; i < c.remotes.size(); ++i) {
        const Remote& r = c.remotes[i];
        const std::string p = index("remotes", i);
        if (!link_exists(r.link)) {
            return ck.fail_at(p + ".link", "there is no link named \"" + r.link + "\"");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (c.remotes[j].local_progid == r.local_progid) {
                const std::string lp = p + ".local_progid";
                return ck.fail(ck.has(lp) ? ck.at(lp) : ck.at(p), lp,
                               "the local ProgID \"" + r.local_progid + "\" is already used by " +
                                   index("remotes", j));
            }
        }
    }
    return true;
}

// ---- Reading the JSON document.

// A key that tries to switch encryption off or weaken it (TC-201). Such a
// key gets a reason of its own, not just "unknown key".
bool looks_like_encryption_switch(const std::string& key) {
    std::string k;
    for (char c : key) {
        k += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    for (const char* word : {"encrypt", "tls", "ssl", "plain", "insecure", "cipher", "crypt"}) {
        if (k.find(word) != std::string::npos) {
            return true;
        }
    }
    return false;
}

class Reader {
public:
    explicit Reader(Checker& ck) : ck_(ck) {}

    // v must be an object whose keys are all in the list.
    bool object(const json::Value& v, const std::string& path,
                std::initializer_list<const char*> keys) {
        ck_.remember(path, v);
        if (!v.is_object()) {
            return fail(v, path, "must be an object");
        }
        for (const json::Member& m : v.members()) {
            bool known = false;
            for (const char* k : keys) {
                known = known || m.first == k;
            }
            if (!known) {
                if (looks_like_encryption_switch(m.first)) {
                    return fail(m.second, join(path, m.first),
                                "encryption cannot be switched off (SEC-001): every link uses "
                                "TLS 1.2 or later, and there is no setting for it");
                }
                return fail(m.second, join(path, m.first), "unknown key");
            }
        }
        return true;
    }

    // Finds a member; reports "required" when absent and required. *found is
    // null when absent.
    bool member(const json::Value& obj, const std::string& path, const char* key, bool required,
                const json::Value** found) {
        *found = obj.find(key);
        if (*found == nullptr) {
            if (required) {
                return fail(obj, join(path, key), "is required");
            }
            return true;
        }
        ck_.remember(join(path, key), **found);
        return true;
    }

    bool str(const json::Value& obj, const std::string& path, const char* key, bool required,
             std::size_t lo, std::size_t hi, std::string* out) {
        const json::Value* v = nullptr;
        if (!member(obj, path, key, required, &v)) {
            return false;
        }
        if (v == nullptr) {
            return true;
        }
        if (!v->is_string()) {
            return fail(*v, join(path, key), "must be a string");
        }
        *out = v->as_string();
        return rule_length(ck_, join(path, key), *out, lo, hi);
    }

    bool integer(const json::Value& obj, const std::string& path, const char* key, bool required,
                 std::int64_t lo, std::int64_t hi, std::int64_t* out) {
        const json::Value* v = nullptr;
        if (!member(obj, path, key, required, &v)) {
            return false;
        }
        if (v == nullptr) {
            return true;
        }
        if (!v->is_integer()) {
            return fail(*v, join(path, key), "must be an integer");
        }
        *out = v->as_integer();
        return rule_range(ck_, join(path, key), *out, lo, hi);
    }

    template <typename T>
    bool uint_field(const json::Value& obj, const std::string& path, const char* key,
                    std::int64_t lo, std::int64_t hi, T* out) {
        std::int64_t v = static_cast<std::int64_t>(*out);
        if (!integer(obj, path, key, false, lo, hi, &v)) {
            return false;
        }
        *out = static_cast<T>(v);
        return true;
    }

    bool boolean(const json::Value& obj, const std::string& path, const char* key, bool* out) {
        const json::Value* v = nullptr;
        if (!member(obj, path, key, false, &v)) {
            return false;
        }
        if (v == nullptr) {
            return true;
        }
        if (!v->is_bool()) {
            return fail(*v, join(path, key), "must be true or false");
        }
        *out = v->as_bool();
        return true;
    }

    bool choice(const json::Value& obj, const std::string& path, const char* key, bool required,
                const char* const* names, std::size_t n, int* out) {
        const json::Value* v = nullptr;
        if (!member(obj, path, key, required, &v)) {
            return false;
        }
        if (v == nullptr) {
            return true;
        }
        if (v->is_string()) {
            for (std::size_t i = 0; i < n; ++i) {
                if (v->as_string() == names[i]) {
                    *out = static_cast<int>(i);
                    return true;
                }
            }
        }
        return fail(*v, join(path, key), "must be one of: " + list_names(names, n));
    }

    bool strings(const json::Value& obj, const std::string& path, const char* key,
                 std::size_t max_count, std::size_t lo, std::size_t hi,
                 std::vector<std::string>* out) {
        const json::Value* v = nullptr;
        if (!member(obj, path, key, false, &v)) {
            return false;
        }
        if (v == nullptr) {
            return true;
        }
        const std::string p = join(path, key);
        if (!v->is_array()) {
            return fail(*v, p, "must be an array");
        }
        if (!rule_count(ck_, p, v->elements().size(), max_count)) {
            return false;
        }
        out->clear();
        for (std::size_t i = 0; i < v->elements().size(); ++i) {
            const json::Value& e = v->elements()[i];
            ck_.remember(index(p, i), e);
            if (!e.is_string()) {
                return fail(e, index(p, i), "must be a string");
            }
            if (!rule_length(ck_, index(p, i), e.as_string(), lo, hi)) {
                return false;
            }
            out->push_back(e.as_string());
        }
        return true;
    }

    // An array member; *found is null when absent.
    bool array(const json::Value& obj, const std::string& path, const char* key,
               std::size_t max_count, const json::Value** found) {
        if (!member(obj, path, key, false, found)) {
            return false;
        }
        if (*found == nullptr) {
            return true;
        }
        if (!(*found)->is_array()) {
            return fail(**found, join(path, key), "must be an array");
        }
        return rule_count(ck_, join(path, key), (*found)->elements().size(), max_count);
    }

    bool fail(const json::Value& at, const std::string& path, const std::string& reason) {
        Pos p;
        p.line = at.line();
        p.column = at.column();
        return ck_.fail(p, path, reason);
    }

private:
    Checker& ck_;
};

bool read_link(Reader& rd, const json::Value& v, const std::string& p, Link* l) {
    if (!rd.object(v, p, {"name", "mode", "address", "port", "peer_fingerprint", "allow",
                          "keepalive_ms", "missed", "call_timeout_ms", "reconnect",
                          "compression"})) {
        return false;
    }
    int mode = 0;
    std::int64_t port = 0;
    if (!rd.str(v, p, "name", true, 1, 64, &l->name) ||
        !rd.choice(v, p, "mode", true, kModeNames, 2, &mode) ||
        !rd.str(v, p, "address", false, 0, 255, &l->address) ||
        !rd.integer(v, p, "port", false, 0, 65535, &port) ||
        !rd.str(v, p, "peer_fingerprint", false, 0, 95, &l->peer_fingerprint) ||
        !rd.strings(v, p, "allow", kMaxAllow, 1, 255, &l->allow) ||
        !rd.uint_field(v, p, "keepalive_ms", 250, 60000, &l->keepalive_ms) ||
        !rd.uint_field(v, p, "missed", 2, 10, &l->missed) ||
        !rd.uint_field(v, p, "call_timeout_ms", 1000, 600000, &l->call_timeout_ms)) {
        return false;
    }
    l->mode = static_cast<LinkMode>(mode);
    l->port = static_cast<std::uint16_t>(port);
    const json::Value* rc = nullptr;
    if (!rd.member(v, p, "reconnect", false, &rc)) {
        return false;
    }
    if (rc != nullptr) {
        const std::string rp = p + ".reconnect";
        if (!rd.object(*rc, rp, {"first_ms", "max_ms"}) ||
            !rd.uint_field(*rc, rp, "first_ms", 500, 10000, &l->reconnect.first_ms) ||
            !rd.uint_field(*rc, rp, "max_ms", 5000, 300000, &l->reconnect.max_ms)) {
            return false;
        }
    }
    if (!rd.boolean(v, p, "compression", &l->compression)) {
        return false;
    }
    // The fingerprint form is a field rule; check it here for the position.
    return true;
}

bool read_exposure(Reader& rd, const json::Value& v, const std::string& p, Exposure* x) {
    if (!rd.object(v, p, {"link", "server", "read_only", "rules", "buffer", "trace"}) ||
        !rd.str(v, p, "link", true, 1, 64, &x->link) ||
        !rd.str(v, p, "server", true, 1, 255, &x->server) ||
        !rd.boolean(v, p, "read_only", &x->read_only) ||
        !rd.boolean(v, p, "trace", &x->trace)) {  // WP-4.6, DGN-003
        return false;
    }
    const json::Value* rules = nullptr;
    if (!rd.member(v, p, "rules", false, &rules)) {
        return false;
    }
    if (rules != nullptr) {
        const std::string rp = p + ".rules";
        x->has_rules = true;
        if (!rd.object(*rules, rp, {"browse", "read", "write"}) ||
            !rd.strings(*rules, rp, "browse", kMaxPatterns, 1, 1024, &x->rules.browse) ||
            !rd.strings(*rules, rp, "read", kMaxPatterns, 1, 1024, &x->rules.read) ||
            !rd.strings(*rules, rp, "write", kMaxPatterns, 1, 1024, &x->rules.write)) {
            return false;
        }
    }
    const json::Value* buffer = nullptr;
    if (!rd.member(v, p, "buffer", false, &buffer)) {
        return false;
    }
    if (buffer != nullptr) {
        const std::string bp = p + ".buffer";
        if (!rd.object(*buffer, bp, {"enabled", "max_mb"}) ||
            !rd.boolean(*buffer, bp, "enabled", &x->buffer.enabled) ||
            !rd.uint_field(*buffer, bp, "max_mb", 1, 4096, &x->buffer.max_mb)) {
            return false;
        }
    }
    return true;
}

bool read_remote(Reader& rd, const json::Value& v, const std::string& p, Remote* r) {
    int quality = 0;
    if (!rd.object(v, p, {"link", "server", "local_progid", "quality_on_loss", "status_branch"}) ||
        !rd.str(v, p, "link", true, 1, 64, &r->link) ||
        !rd.str(v, p, "server", true, 1, 255, &r->server) ||
        !rd.str(v, p, "local_progid", false, 1, 255, &r->local_progid) ||
        !rd.choice(v, p, "quality_on_loss", false, kQualityNames, 1, &quality) ||
        !rd.str(v, p, "status_branch", false, 0, 64, &r->status_branch)) {
        return false;
    }
    if (r->local_progid.empty()) {
        r->local_progid = r->server;  // TUN-004: by default the remote ProgID
    }
    r->quality_on_loss = static_cast<QualityOnLoss>(quality);
    return true;
}

bool read_config(Checker& ck, const json::Value& doc, Config* c) {
    Reader rd(ck);
    ck.remember("", doc);
    if (!doc.is_object()) {
        return rd.fail(doc, "", "the configuration must be an object ({ ... })");
    }
    // The schema first: a newer file is reported as such, not as unknown keys.
    const json::Value* schema = nullptr;
    if (!rd.member(doc, "", "schema", true, &schema)) {
        return false;
    }
    if (!schema->is_integer()) {
        return rd.fail(*schema, "schema", "must be an integer");
    }
    if (schema->as_integer() > kSchemaVersion) {
        ck.mark_newer();
        return rd.fail(*schema, "schema",
                       "the file was written by a newer version of the product (schema " +
                           std::to_string(schema->as_integer()) + "; this version reads schema " +
                           std::to_string(kSchemaVersion) + ")");
    }
    if (schema->as_integer() < kSchemaVersion) {
        return rd.fail(*schema, "schema",
                       "schema " + std::to_string(schema->as_integer()) + " is not supported");
    }
    c->schema = kSchemaVersion;
    if (!rd.object(doc, "", {"schema", "node", "service", "links", "exposures", "remotes"})) {
        return false;
    }
    const json::Value* node = nullptr;
    int role = 0;
    if (!rd.member(doc, "", "node", true, &node) ||
        !rd.object(*node, "node", {"name", "role"}) ||
        !rd.str(*node, "node", "name", true, 1, 64, &c->node_name) ||
        !rd.choice(*node, "node", "role", true, kRoleNames, 3, &role)) {
        return false;
    }
    c->role = static_cast<Role>(role);
    const json::Value* service = nullptr;
    if (!rd.member(doc, "", "service", false, &service)) {
        return false;
    }
    if (service != nullptr) {
        int level = static_cast<int>(LogLevel::info);
        if (!rd.object(*service, "service", {"account", "log_level"}) ||
            !rd.str(*service, "service", "account", false, 0, 256, &c->service_account) ||
            !rd.choice(*service, "service", "log_level", false, kLevelNames, 5, &level)) {
            return false;
        }
        c->log_level = static_cast<LogLevel>(level);
    }
    const json::Value* links = nullptr;
    if (!rd.array(doc, "", "links", kMaxLinks, &links)) {
        return false;
    }
    if (links != nullptr) {
        for (std::size_t i = 0; i < links->elements().size(); ++i) {
            Link l;
            const std::string p = index("links", i);
            if (!read_link(rd, links->elements()[i], p, &l) ||
                !rule_link_name(ck, p + ".name", l.name) ||
                !rule_fingerprint(ck, p + ".peer_fingerprint", l.peer_fingerprint) ||
                !rule_link_address(ck, p + ".address", l) ||
                !rule_allow(ck, p + ".allow", l.allow)) {
                return false;
            }
            c->links.push_back(l);
        }
    }
    const json::Value* exposures = nullptr;
    if (!rd.array(doc, "", "exposures", kMaxExposures, &exposures)) {
        return false;
    }
    if (exposures != nullptr) {
        for (std::size_t i = 0; i < exposures->elements().size(); ++i) {
            Exposure x;
            if (!read_exposure(rd, exposures->elements()[i], index("exposures", i), &x)) {
                return false;
            }
            c->exposures.push_back(x);
        }
    }
    const json::Value* remotes = nullptr;
    if (!rd.array(doc, "", "remotes", kMaxRemotes, &remotes)) {
        return false;
    }
    if (remotes != nullptr) {
        for (std::size_t i = 0; i < remotes->elements().size(); ++i) {
            Remote r;
            if (!read_remote(rd, remotes->elements()[i], index("remotes", i), &r)) {
                return false;
            }
            c->remotes.push_back(r);
        }
    }
    return true;
}

json::Value str_value(const std::string& s) { return json::Value::make_string(s); }
json::Value int_value(std::int64_t i) { return json::Value::make_integer(i); }

json::Value strings_value(const std::vector<std::string>& v) {
    json::Value a = json::Value::make_array();
    for (const std::string& s : v) {
        a.push_back(str_value(s));
    }
    return a;
}

}  // namespace

std::uint16_t effective_port(const Link& link) {
    return link.port == 0 ? kDefaultPort : link.port;
}

const char* role_name(Role role) {
    const int i = static_cast<int>(role);
    return (i >= 0 && i < 3) ? kRoleNames[i] : "unknown";
}

const char* link_mode_name(LinkMode mode) {
    const int i = static_cast<int>(mode);
    return (i >= 0 && i < 2) ? kModeNames[i] : "unknown";
}

bool operator==(const Config& a, const Config& b) {
    // Comparing the full JSON form compares every field, in one place.
    return to_json(a) == to_json(b);
}

std::string ConfigError::to_string() const {
    std::string s;
    if (line > 0) {
        s = "line " + std::to_string(line) + ", column " + std::to_string(column) + ": ";
    }
    if (!path.empty()) {
        s += path + ": ";
    }
    return s + reason;
}

bool parse(const std::string& text, Config* out, ConfigError* error) {
    ConfigError ignored;
    ConfigError* e = error != nullptr ? error : &ignored;
    *e = ConfigError();
    json::Value doc;
    json::ParseError pe;
    if (!json::parse(text, &doc, &pe)) {
        e->line = pe.line;
        e->column = pe.column;
        e->reason = "not valid JSON: " + pe.reason;
        return false;
    }
    Checker ck(e);
    Config c;
    if (!read_config(ck, doc, &c) || !check_relations(ck, c)) {
        return false;
    }
    *out = c;
    return true;
}

bool validate(const Config& config, ConfigError* error) {
    ConfigError ignored;
    ConfigError* e = error != nullptr ? error : &ignored;
    *e = ConfigError();
    Checker ck(e);
    return check_fields(ck, config) && check_relations(ck, config);
}

std::string to_json(const Config& c) {
    json::Value doc = json::Value::make_object();
    doc.set("schema", int_value(c.schema));
    json::Value node = json::Value::make_object();
    node.set("name", str_value(c.node_name));
    node.set("role", str_value(role_name(c.role)));
    doc.set("node", std::move(node));
    json::Value service = json::Value::make_object();
    service.set("account", str_value(c.service_account));
    service.set("log_level", str_value(log_level_name(c.log_level)));
    doc.set("service", std::move(service));

    json::Value links = json::Value::make_array();
    for (const Link& l : c.links) {
        json::Value o = json::Value::make_object();
        o.set("name", str_value(l.name));
        o.set("mode", str_value(link_mode_name(l.mode)));
        o.set("address", str_value(l.address));
        o.set("port", int_value(l.port));
        o.set("peer_fingerprint", str_value(l.peer_fingerprint));
        o.set("allow", strings_value(l.allow));
        o.set("keepalive_ms", int_value(l.keepalive_ms));
        o.set("missed", int_value(l.missed));
        o.set("call_timeout_ms", int_value(l.call_timeout_ms));
        json::Value rc = json::Value::make_object();
        rc.set("first_ms", int_value(l.reconnect.first_ms));
        rc.set("max_ms", int_value(l.reconnect.max_ms));
        o.set("reconnect", std::move(rc));
        o.set("compression", json::Value::make_bool(l.compression));
        links.push_back(std::move(o));
    }
    doc.set("links", std::move(links));

    json::Value exposures = json::Value::make_array();
    for (const Exposure& x : c.exposures) {
        json::Value o = json::Value::make_object();
        o.set("link", str_value(x.link));
        o.set("server", str_value(x.server));
        o.set("read_only", json::Value::make_bool(x.read_only));
        if (x.has_rules) {
            json::Value r = json::Value::make_object();
            r.set("browse", strings_value(x.rules.browse));
            r.set("read", strings_value(x.rules.read));
            r.set("write", strings_value(x.rules.write));
            o.set("rules", std::move(r));
        }
        json::Value b = json::Value::make_object();
        b.set("enabled", json::Value::make_bool(x.buffer.enabled));
        b.set("max_mb", int_value(x.buffer.max_mb));
        o.set("buffer", std::move(b));
        o.set("trace", json::Value::make_bool(x.trace));  // WP-4.6
        exposures.push_back(std::move(o));
    }
    doc.set("exposures", std::move(exposures));

    json::Value remotes = json::Value::make_array();
    for (const Remote& r : c.remotes) {
        json::Value o = json::Value::make_object();
        o.set("link", str_value(r.link));
        o.set("server", str_value(r.server));
        o.set("local_progid", str_value(r.local_progid));
        o.set("quality_on_loss", str_value(kQualityNames[0]));
        o.set("status_branch", str_value(r.status_branch));
        remotes.push_back(std::move(o));
    }
    doc.set("remotes", std::move(remotes));
    return json::write(doc);
}

}  // namespace config
}  // namespace spancom
