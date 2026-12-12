#include "core/config_diff.h"

#include <cstddef>

namespace spancom {
namespace config {

namespace {

const Exposure* find_exposure(const Config& c, const std::string& link, const std::string& server) {
    for (const Exposure& x : c.exposures) {
        if (x.link == link && x.server == server) return &x;
    }
    return nullptr;
}

const Link* find_link(const Config& c, const std::string& name) {
    for (const Link& l : c.links) {
        if (l.name == name) return &l;
    }
    return nullptr;
}

// What decides access (SEC-006, SEC-007): a difference ends open sessions.
bool same_access(const Exposure& a, const Exposure& b) {
    if (a.read_only != b.read_only || a.has_rules != b.has_rules) return false;
    if (!a.has_rules) return true;
    return a.rules.browse == b.rules.browse && a.rules.read == b.rules.read && a.rules.write == b.rules.write;
}

bool same_buffer(const Exposure& a, const Exposure& b) {
    return a.buffer.enabled == b.buffer.enabled && a.buffer.max_mb == b.buffer.max_mb;
}

bool same_link(const Link& a, const Link& b) {
    return a.name == b.name && a.mode == b.mode && a.address == b.address && a.port == b.port &&
           a.peer_fingerprint == b.peer_fingerprint && a.allow == b.allow && a.keepalive_ms == b.keepalive_ms &&
           a.missed == b.missed && a.call_timeout_ms == b.call_timeout_ms &&
           a.reconnect.first_ms == b.reconnect.first_ms && a.reconnect.max_ms == b.reconnect.max_ms &&
           a.compression == b.compression;
}

bool same_remotes(const Config& a, const Config& b) {
    if (a.remotes.size() != b.remotes.size()) return false;
    for (std::size_t i = 0; i < a.remotes.size(); ++i) {
        const Remote& x = a.remotes[i];
        const Remote& y = b.remotes[i];
        if (x.link != y.link || x.server != y.server || x.local_progid != y.local_progid ||
            x.quality_on_loss != y.quality_on_loss || x.status_branch != y.status_branch) {
            return false;
        }
    }
    return true;
}

}  // namespace

ConfigChanges compare(const Config& before, const Config& after) {
    ConfigChanges ch;
    for (const Exposure& x : after.exposures) {
        const Exposure* old = find_exposure(before, x.link, x.server);
        const ExposureKey key{x.link, x.server};
        if (old == nullptr) {
            ch.exposures_added.push_back(key);
        } else if (!same_access(*old, x)) {
            ch.exposures_changed.push_back(key);
        } else {
            if (!same_buffer(*old, x)) ch.buffers_changed.push_back(key);
            if (old->trace != x.trace) ch.traces_changed.push_back(key);  // WP-4.6
        }
    }
    for (const Exposure& x : before.exposures) {
        if (find_exposure(after, x.link, x.server) == nullptr) {
            ch.exposures_removed.push_back(ExposureKey{x.link, x.server});
        }
    }
    ch.log_level = before.log_level != after.log_level;
    if (before.node_name != after.node_name) ch.restart_needed.push_back("node.name");
    if (before.role != after.role) ch.restart_needed.push_back("node.role");
    if (before.service_account != after.service_account) ch.restart_needed.push_back("service.account");
    for (const Link& l : before.links) {
        const Link* now = find_link(after, l.name);
        if (now == nullptr || !same_link(l, *now)) ch.restart_needed.push_back("links." + l.name);
    }
    for (const Link& l : after.links) {
        if (find_link(before, l.name) == nullptr) ch.restart_needed.push_back("links." + l.name);
    }
    if (!same_remotes(before, after)) ch.restart_needed.push_back("remotes");
    return ch;
}

}  // namespace config
}  // namespace spancom
