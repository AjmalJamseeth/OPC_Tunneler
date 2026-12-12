// What changed between two configurations, for applying a new one while the
// node runs (M-02, CFG-007, WP-4.4, ADR-0036).
//
// An exposure is identified by its link and server. Applied at once:
// exposures added, removed or changed, buffer sizes, the logging level.
// Everything else needs a restart and is named in restart_needed.
#pragma once

#include <string>
#include <vector>

#include "core/config.h"

namespace spancom {
namespace config {

struct ExposureKey {
    std::string link;
    std::string server;
};
inline bool operator==(const ExposureKey& a, const ExposureKey& b) {
    return a.link == b.link && a.server == b.server;
}

struct ConfigChanges {
    std::vector<ExposureKey> exposures_added;
    std::vector<ExposureKey> exposures_removed;
    // The read-only flag or the item rules differ: open sessions are ended.
    std::vector<ExposureKey> exposures_changed;
    // Only the store-and-forward settings differ: new sessions only.
    std::vector<ExposureKey> buffers_changed;
    // The trace switch differs (WP-4.6): applied at once, sessions untouched.
    std::vector<ExposureKey> traces_changed;
    bool log_level = false;
    // Settings that need a restart, by name: "node.name", "node.role",
    // "service.account", "links.<name>" (added, removed or changed),
    // "remotes".
    std::vector<std::string> restart_needed;

    bool any() const {
        return !exposures_added.empty() || !exposures_removed.empty() || !exposures_changed.empty() ||
               !buffers_changed.empty() || !traces_changed.empty() || log_level || !restart_needed.empty();
    }
};

ConfigChanges compare(const Config& before, const Config& after);

}  // namespace config
}  // namespace spancom
