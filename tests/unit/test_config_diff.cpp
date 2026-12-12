// WP-4.4: what changed between two configurations (CFG-007, ADR-0036).
#include <algorithm>
#include <cstdio>
#include <string>

#include "core/config_diff.h"
#include "testrunner.h"

namespace cfg = spancom::config;

#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace {

cfg::Config base() {
    cfg::Config c;
    c.node_name = "plant-gw";
    c.role = cfg::Role::both;
    cfg::Link l;
    l.name = "to-scada";
    l.mode = cfg::LinkMode::listen;
    l.allow = {"10.0.0.0/8"};
    c.links.push_back(l);
    cfg::Link d;
    d.name = "to-plant";
    d.mode = cfg::LinkMode::dial;
    d.address = "plant-host";
    c.links.push_back(d);
    cfg::Exposure a;
    a.link = "to-scada";
    a.server = "Vendor.A.1";
    c.exposures.push_back(a);
    cfg::Exposure b;
    b.link = "to-scada";
    b.server = "Vendor.B.1";
    b.read_only = false;
    b.has_rules = true;
    b.rules.read = {"*"};
    c.exposures.push_back(b);
    cfg::Remote r;
    r.link = "to-plant";
    r.server = "Far.C.1";
    c.remotes.push_back(r);
    return c;
}

bool has(const std::vector<cfg::ExposureKey>& v, const char* link, const char* server) {
    return std::find(v.begin(), v.end(), cfg::ExposureKey{link, server}) != v.end();
}

bool has(const std::vector<std::string>& v, const char* name) {
    return std::find(v.begin(), v.end(), std::string(name)) != v.end();
}

}  // namespace

TEST_CASE("config.change_none") {
    const cfg::ConfigChanges ch = cfg::compare(base(), base());
    CHECK(!ch.any());
}

TEST_CASE("config.change_exposures") {
    cfg::Config after = base();
    // Added: a new server; removed: Vendor.A.1; changed: B's rules.
    after.exposures.erase(after.exposures.begin());
    after.exposures[0].rules.read = {"Area1.*"};
    cfg::Exposure n;
    n.link = "to-scada";
    n.server = "Vendor.N.1";
    after.exposures.push_back(n);
    const cfg::ConfigChanges ch = cfg::compare(base(), after);
    CHECK_EQ(ch.exposures_added.size(), 1u);
    CHECK(has(ch.exposures_added, "to-scada", "Vendor.N.1"));
    CHECK_EQ(ch.exposures_removed.size(), 1u);
    CHECK(has(ch.exposures_removed, "to-scada", "Vendor.A.1"));
    CHECK_EQ(ch.exposures_changed.size(), 1u);
    CHECK(has(ch.exposures_changed, "to-scada", "Vendor.B.1"));
    CHECK(ch.buffers_changed.empty());
    CHECK(ch.restart_needed.empty());
    CHECK(!ch.log_level);
}

TEST_CASE("config.change_exposure_kinds") {
    // The read-only flag and switching rules off are changes; the order of
    // the list is not.
    {
        cfg::Config after = base();
        after.exposures[0].read_only = false;
        const cfg::ConfigChanges ch = cfg::compare(base(), after);
        CHECK(has(ch.exposures_changed, "to-scada", "Vendor.A.1"));
        CHECK_EQ(ch.exposures_changed.size(), 1u);
    }
    {
        cfg::Config after = base();
        after.exposures[1].has_rules = false;
        after.exposures[1].rules = cfg::Rules();
        const cfg::ConfigChanges ch = cfg::compare(base(), after);
        CHECK(has(ch.exposures_changed, "to-scada", "Vendor.B.1"));
    }
    {
        cfg::Config after = base();
        std::swap(after.exposures[0], after.exposures[1]);
        CHECK(!cfg::compare(base(), after).any());
    }
    {
        // The same server on another link is another exposure.
        cfg::Config after = base();
        after.exposures[0].link = "to-plant";
        const cfg::ConfigChanges ch = cfg::compare(base(), after);
        CHECK(has(ch.exposures_removed, "to-scada", "Vendor.A.1"));
        CHECK(has(ch.exposures_added, "to-plant", "Vendor.A.1"));
        CHECK(ch.exposures_changed.empty());
    }
}

TEST_CASE("config.change_buffer_only") {
    cfg::Config after = base();
    after.exposures[0].buffer.enabled = true;
    after.exposures[0].buffer.max_mb = 16;
    const cfg::ConfigChanges ch = cfg::compare(base(), after);
    CHECK_EQ(ch.buffers_changed.size(), 1u);
    CHECK(has(ch.buffers_changed, "to-scada", "Vendor.A.1"));
    CHECK(ch.exposures_changed.empty());
    CHECK(ch.any());
}

TEST_CASE("config.change_log_level") {
    cfg::Config after = base();
    after.log_level = spancom::LogLevel::debug;
    const cfg::ConfigChanges ch = cfg::compare(base(), after);
    CHECK(ch.log_level);
    CHECK(ch.restart_needed.empty());
}

TEST_CASE("config.change_restart_needed") {
    cfg::Config after = base();
    after.node_name = "plant-gw-2";
    after.role = cfg::Role::server_side;
    after.service_account = "NT AUTHORITY\\LocalService";
    after.links[0].port = 50000;           // changed
    after.links.erase(after.links.begin() + 1);  // removed
    cfg::Link n;
    n.name = "to-third";
    n.mode = cfg::LinkMode::listen;
    n.allow = {"10.0.0.1"};
    after.links.push_back(n);               // added
    after.remotes[0].local_progid = "Near.C.1";
    after.exposures.clear();                // also no longer pointing at to-plant
    const cfg::ConfigChanges ch = cfg::compare(base(), after);
    CHECK(has(ch.restart_needed, "node.name"));
    CHECK(has(ch.restart_needed, "node.role"));
    CHECK(has(ch.restart_needed, "service.account"));
    CHECK(has(ch.restart_needed, "links.to-scada"));
    CHECK(has(ch.restart_needed, "links.to-plant"));
    CHECK(has(ch.restart_needed, "links.to-third"));
    CHECK(has(ch.restart_needed, "remotes"));
    CHECK_EQ(ch.restart_needed.size(), 7u);
}

TEST_CASE("config.trace_field") {
    // WP-4.6 (DGN-003): exposures[].trace, default false; read and written.
    cfg::Config c = base();
    c.exposures[0].trace = true;
    // A complete, valid file for the round trip (base() is for comparisons).
    cfg::Config valid;
    valid.node_name = "plant-gw";
    cfg::Link l;
    l.name = "to-scada";
    l.allow = {"10.0.0.0/8"};
    valid.links.push_back(l);
    valid.exposures.push_back(c.exposures[0]);
    valid.exposures.push_back(c.exposures[1]);
    const std::string text = cfg::to_json(valid);
    CHECK(text.find("\"trace\": true") != std::string::npos);
    cfg::Config back;
    cfg::ConfigError e;
    CHECK(cfg::parse(text, &back, &e));
    if (back.exposures.size() == 2) {
        CHECK(back.exposures[0].trace);
        CHECK(!back.exposures[1].trace);
    }
    // A wrong type is refused with its place.
    std::string bad = text;
    const std::size_t at = bad.find("\"trace\": true");
    if (at != std::string::npos) bad.replace(at, 13, "\"trace\": 1");
    CHECK(!cfg::parse(bad, &back, &e));
    std::printf("    refused: %s\n", e.to_string().c_str());
    CHECK(e.path.find("trace") != std::string::npos);
    // Only the switch changed: its own kind of change; no session ends.
    const cfg::ConfigChanges ch = cfg::compare(base(), c);
    CHECK_EQ(ch.traces_changed.size(), 1u);
    CHECK(has(ch.traces_changed, "to-scada", "Vendor.A.1"));
    CHECK(ch.exposures_changed.empty());
    CHECK(ch.any());
}
