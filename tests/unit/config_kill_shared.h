// The two configurations the kill test saves alternately (WP-1.1). Large
// enough (several hundred kilobytes) that a save takes several chunks.
#pragma once

#include <string>

#include "core/config.h"

namespace spancom {
namespace test {

#if defined(SPANCOM_ASAN)
// The AddressSanitizer build uses the Debug libraries, in which building and
// reading this file is about 200 times slower (3 s instead of 16 ms). Its
// purpose is to find memory errors, so it runs a smaller file and fewer
// rounds; the full proof runs in the legacy and modern builds.
const int kKillExposures = 100;
const int kKillRounds = 5;
#else
const int kKillExposures = 1000;
const int kKillRounds = 25;
#endif

inline config::Config kill_config(int which) {
    config::Config c;
    c.node_name = which == 0 ? "config-A" : "config-B";
    c.role = config::Role::server_side;
    config::Link l;
    l.name = "link";
    c.links.push_back(l);
    for (int i = 0; i < kKillExposures; ++i) {
        config::Exposure x;
        x.link = "link";
        x.server = "Vendor.Server." + std::to_string(i) + (which == 0 ? ".A" : ".B");
        x.has_rules = true;
        x.rules.read.push_back(std::string(100, which == 0 ? 'a' : 'b'));
        c.exposures.push_back(x);
    }
    return c;
}

}  // namespace test
}  // namespace spancom
