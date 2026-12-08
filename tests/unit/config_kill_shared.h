// The two configurations the kill test saves alternately (WP-1.1). Large
// enough (several hundred kilobytes) that a kill often lands during a write.
#pragma once

#include <string>

#include "core/config.h"

namespace spancom {
namespace test {

inline config::Config kill_config(int which) {
    config::Config c;
    c.node_name = which == 0 ? "config-A" : "config-B";
    c.role = config::Role::server_side;
    config::Link l;
    l.name = "link";
    c.links.push_back(l);
    for (int i = 0; i < 1000; ++i) {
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
