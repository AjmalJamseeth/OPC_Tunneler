// WP-1.1: configuration model and validation (CFG-001). The rules come from
// the field table in docs/wp/WP-1.1.md (Part 2, Appendix C and 5.6).
#include <string>

#include "core/config.h"
#include "testrunner.h"

namespace cfg = spancom::config;

namespace {

const char* const kFull =
    "{\n"                                                                       // 1
    "  \"schema\": 1,\n"                                                        // 2
    "  \"node\": { \"name\": \"plant-gw-1\", \"role\": \"both\" },\n"           // 3
    "  \"service\": { \"account\": \"NT AUTHORITY\\\\LocalService\", \"log_level\": \"debug\" },\n"
    "  \"links\": [\n"                                                          // 5
    "    { \"name\": \"to-scada\", \"mode\": \"listen\", \"address\": \"\", \"port\": 0,\n"
    "      \"peer_fingerprint\": \"\", \"allow\": [\"10.1.2.0/24\", \"10.1.3.4\"],\n"
    "      \"keepalive_ms\": 2000, \"missed\": 3, \"call_timeout_ms\": 30000,\n"
    "      \"reconnect\": { \"first_ms\": 1000, \"max_ms\": 30000 }, \"compression\": true },\n"
    "    { \"name\": \"to-plant\", \"mode\": \"dial\", \"address\": \"plant-host\", \"port\": 50123,\n"
    "      \"peer_fingerprint\": \"0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef\",\n"
    "      \"keepalive_ms\": 250, \"missed\": 4, \"call_timeout_ms\": 1000,\n"
    "      \"reconnect\": { \"first_ms\": 500, \"max_ms\": 300000 }, \"compression\": false }\n"
    "  ],\n"
    "  \"exposures\": [\n"
    "    { \"link\": \"to-scada\", \"server\": \"Vendor.OPCServer.1\", \"read_only\": false,\n"
    "      \"rules\": { \"browse\": [\"*\"], \"read\": [\"Area1.*\"], \"write\": [\"Area1.Setpoint*\"] },\n"
    "      \"buffer\": { \"enabled\": true, \"max_mb\": 128 } },\n"
    "    { \"link\": \"to-scada\", \"server\": \"Vendor.OPCServer.2\" }\n"
    "  ],\n"
    "  \"remotes\": [\n"
    "    { \"link\": \"to-plant\", \"server\": \"Vendor.OPCServer.1\", \"local_progid\": \"Plant.OPCServer.1\",\n"
    "      \"quality_on_loss\": \"bad-comm-failure\", \"status_branch\": \"\" },\n"
    "    { \"link\": \"to-plant\", \"server\": \"Other.Server\" }\n"
    "  ]\n"
    "}\n";

// A document with the given text as the only link (on line 5).
std::string with_link(const std::string& link, const char* role = "both") {
    return std::string("{\n  \"schema\": 1,\n  \"node\": { \"name\": \"n1\", \"role\": \"") + role +
           "\" },\n  \"links\": [\n    " + link + "\n  ]\n}\n";
}

const char* const kLinkA = "{ \"name\": \"a\", \"mode\": \"listen\" }";

// A document with link "a" and the given extra top-level member (line 7).
std::string with_member(const std::string& member, const char* role = "both") {
    return std::string("{\n  \"schema\": 1,\n  \"node\": { \"name\": \"n1\", \"role\": \"") + role +
           "\" },\n  \"links\": [\n    " + kLinkA + "\n  ],\n  " + member + "\n}\n";
}

// Expects refusal at the given line with the given path and a reason that
// contains the given text. Prints what happened when it does not match.
void expect_refused(const std::string& doc, int line, const char* path, const char* reason,
                    int line_of_call) {
    cfg::Config c;
    cfg::ConfigError e;
    const bool accepted = cfg::parse(doc, &c, &e);
    const bool match = !accepted && e.line == line && e.path == path &&
                       e.reason.find(reason) != std::string::npos;
    if (!match) {
        std::printf("    (test line %d) expected line %d, path '%s', reason containing '%s'\n",
                    line_of_call, line, path, reason);
        std::printf("    got: %s\n", accepted ? "accepted" : e.to_string().c_str());
        std::printf("    path: '%s'\n", e.path.c_str());
    }
    CHECK(match);
}

#define EXPECT_REFUSED(doc, line, path, reason) expect_refused(doc, line, path, reason, __LINE__)

}  // namespace

TEST_CASE("core.config_minimal_defaults") {
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(cfg::parse("{\"schema\": 1, \"node\": {\"name\": \"n1\", \"role\": \"server-side\"}}", &c,
                     &e));
    CHECK(c.schema == 1);
    CHECK(c.node_name == "n1");
    CHECK(c.role == cfg::Role::server_side);
    CHECK(c.service_account.empty());
    CHECK(c.log_level == spancom::LogLevel::info);
    CHECK(c.links.empty() && c.exposures.empty() && c.remotes.empty());
}

TEST_CASE("core.config_full_document") {
    cfg::Config c;
    cfg::ConfigError e;
    const bool ok = cfg::parse(kFull, &c, &e);
    if (!ok) {
        std::printf("    %s\n", e.to_string().c_str());
    }
    CHECK(ok);
    CHECK(c.node_name == "plant-gw-1" && c.role == cfg::Role::both);
    CHECK(c.service_account == "NT AUTHORITY\\LocalService");
    CHECK(c.log_level == spancom::LogLevel::debug);
    CHECK(c.links.size() == 2);
    if (c.links.size() == 2) {
        const cfg::Link& a = c.links[0];
        CHECK(a.name == "to-scada" && a.mode == cfg::LinkMode::listen && a.port == 0);
        CHECK(a.allow.size() == 2 && a.allow[1] == "10.1.3.4");
        CHECK(a.keepalive_ms == 2000 && a.missed == 3 && a.call_timeout_ms == 30000);
        CHECK(a.reconnect.first_ms == 1000 && a.reconnect.max_ms == 30000 && a.compression);
        const cfg::Link& b = c.links[1];
        CHECK(b.mode == cfg::LinkMode::dial && b.address == "plant-host" && b.port == 50123);
        CHECK(b.peer_fingerprint.size() == 64);
        CHECK(b.keepalive_ms == 250 && b.missed == 4 && b.call_timeout_ms == 1000);
        CHECK(b.reconnect.first_ms == 500 && b.reconnect.max_ms == 300000 && !b.compression);
        CHECK(b.allow.empty());
    }
    CHECK(c.exposures.size() == 2);
    if (c.exposures.size() == 2) {
        const cfg::Exposure& x = c.exposures[0];
        CHECK(!x.read_only && x.has_rules);
        CHECK(x.rules.browse.size() == 1 && x.rules.read[0] == "Area1.*" &&
              x.rules.write[0] == "Area1.Setpoint*");
        CHECK(x.buffer.enabled && x.buffer.max_mb == 128);
        const cfg::Exposure& y = c.exposures[1];
        CHECK(y.read_only && !y.has_rules && !y.buffer.enabled && y.buffer.max_mb == 64);
    }
    CHECK(c.remotes.size() == 2);
    if (c.remotes.size() == 2) {
        CHECK(c.remotes[0].local_progid == "Plant.OPCServer.1");
        CHECK(c.remotes[0].status_branch.empty());
        CHECK(c.remotes[1].local_progid == "Other.Server");
        CHECK(c.remotes[1].status_branch == "_SpanCOM");
        CHECK(c.remotes[1].quality_on_loss == cfg::QualityOnLoss::bad_comm_failure);
    }
}

TEST_CASE("core.config_document_errors") {
    EXPECT_REFUSED("[]", 1, "", "must be an object");
    EXPECT_REFUSED("", 1, "", "not valid JSON");
    EXPECT_REFUSED("{\n  \"schema\": 1,\n}", 3, "", "not valid JSON");
    EXPECT_REFUSED("{\n  \"node\": { \"name\": \"n1\", \"role\": \"both\" }\n}", 1, "schema",
                   "required");
    EXPECT_REFUSED("{\n  \"schema\": \"1\"\n}", 2, "schema", "must be an integer");
    EXPECT_REFUSED("{\n  \"schema\": 2\n}", 2, "schema", "newer version");
    EXPECT_REFUSED("{\n  \"schema\": 0\n}", 2, "schema", "not supported");
    EXPECT_REFUSED("{\n  \"schema\": 1\n}", 1, "node", "required");
    EXPECT_REFUSED(with_member("\"linkz\": []"), 7, "linkz", "unknown key");
}

TEST_CASE("core.config_node_and_service") {
    EXPECT_REFUSED("{\"schema\": 1,\n\"node\": { \"name\": \"n1\", \"role\": \"server\" }}", 2,
                   "node.role", "must be one of: server-side, client-side, both");
    EXPECT_REFUSED("{\"schema\": 1,\n\"node\": { \"name\": \"\", \"role\": \"both\" }}", 2,
                   "node.name", "1 to 64 characters");
    EXPECT_REFUSED("{\"schema\": 1,\n\"node\": { \"name\": \"" + std::string(65, 'n') +
                       "\", \"role\": \"both\" }}",
                   2, "node.name", "1 to 64 characters");
    EXPECT_REFUSED("{\"schema\": 1,\n\"node\": { \"role\": \"both\" }}", 2, "node.name",
                   "required");
    EXPECT_REFUSED("{\"schema\": 1,\n\"node\": { \"name\": \"n\", \"role\": \"both\", \"x\": 1 }}",
                   2, "node.x", "unknown key");
    EXPECT_REFUSED("{\"schema\": 1, \"node\": { \"name\": \"n\", \"role\": \"both\" },\n"
                   "\"service\": { \"log_level\": \"verbose\" }}",
                   2, "service.log_level", "must be one of: error, warning, info, debug, trace");
    EXPECT_REFUSED("{\"schema\": 1, \"node\": { \"name\": \"n\", \"role\": \"both\" },\n"
                   "\"service\": { \"account\": 5 }}",
                   2, "service.account", "must be a string");
}

TEST_CASE("core.config_link_ranges") {
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"keepalive_ms\": 100 }"), 5,
                   "links[0].keepalive_ms", "between 250 and 60000 (found 100)");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"keepalive_ms\": 60001 }"),
                   5, "links[0].keepalive_ms", "between 250 and 60000 (found 60001)");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"keepalive_ms\": 1.5 }"), 5,
                   "links[0].keepalive_ms", "must be an integer");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"missed\": 1 }"), 5,
                   "links[0].missed", "between 2 and 10");
    EXPECT_REFUSED(
        with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"keepalive_ms\": 250, \"missed\": 2 }"),
        5, "links[0]", "detection time");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"call_timeout_ms\": 999 }"),
                   5, "links[0].call_timeout_ms", "between 1000 and 600000");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"port\": 70000 }"), 5,
                   "links[0].port", "between 0 and 65535");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"port\": -1 }"), 5,
                   "links[0].port", "between 0 and 65535");
    EXPECT_REFUSED(
        with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"reconnect\": { \"first_ms\": 400 } }"),
        5, "links[0].reconnect.first_ms", "between 500 and 10000");
    EXPECT_REFUSED(
        with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"reconnect\": { \"max_ms\": 4999 } }"),
        5, "links[0].reconnect.max_ms", "between 5000 and 300000");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"reconnect\": "
                             "{ \"first_ms\": 10000, \"max_ms\": 5000 } }"),
                   5, "links[0].reconnect", "not below first_ms");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"compression\": 1 }"), 5,
                   "links[0].compression", "must be true or false");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"proxy\": \"x\" }"), 5,
                   "links[0].proxy", "unknown key");
}

TEST_CASE("core.config_link_rules") {
    EXPECT_REFUSED(with_link("{ \"name\": \"to scada\", \"mode\": \"listen\" }"), 5,
                   "links[0].name", "letters, digits");
    EXPECT_REFUSED(with_link("{ \"mode\": \"listen\" }"), 5, "links[0].name", "required");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"both\" }"), 5, "links[0].mode",
                   "must be one of: listen, dial");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"dial\" }"), 5, "links[0].address",
                   "required when mode is dial");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"dial\", \"address\": \"\" }"), 5,
                   "links[0].address", "required when mode is dial");
    EXPECT_REFUSED(
        with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"peer_fingerprint\": \"abc\" }"), 5,
        "links[0].peer_fingerprint", "64 hexadecimal digits");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"peer_fingerprint\": \"" +
                             std::string(63, 'a') + "g\" }"),
                   5, "links[0].peer_fingerprint", "64 hexadecimal digits");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"allow\": [\"x\", 5] }"), 5,
                   "links[0].allow[1]", "must be a string");
    EXPECT_REFUSED(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"allow\": \"x\" }"), 5,
                   "links[0].allow", "must be an array");
    // Duplicate names; the error points at the second one.
    EXPECT_REFUSED(with_link(std::string(kLinkA) + ",\n    " + kLinkA), 6, "links[1].name",
                   "already used");
    // Colon-separated fingerprint is accepted.
    std::string colon;
    for (int i = 0; i < 32; ++i) {
        colon += (i == 0 ? "" : ":");
        colon += "Ab";
    }
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(cfg::parse(with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"peer_fingerprint\": \"" +
                               colon + "\" }"),
                     &c, &e));
}

TEST_CASE("core.config_exposures_and_remotes") {
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"b\", \"server\": \"S.1\" } ]"), 7,
                   "exposures[0].link", "no link named \"b\"");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"server\": \"S.1\" } ]"), 7,
                   "exposures[0].link", "required");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"a\" } ]"), 7,
                   "exposures[0].server", "required");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"a\", \"server\": \"S.1\" },\n"
                               "    { \"link\": \"a\", \"server\": \"S.1\" } ]"),
                   8, "exposures[1].server", "already exposed");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"a\", \"server\": \"S.1\" } ]",
                               "client-side"),
                   7, "exposures", "server-side");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"a\", \"server\": \"S.1\", "
                               "\"buffer\": { \"max_mb\": 0 } } ]"),
                   7, "exposures[0].buffer.max_mb", "between 1 and 4096");
    EXPECT_REFUSED(with_member("\"exposures\": [ { \"link\": \"a\", \"server\": \"S.1\", "
                               "\"rules\": { \"read\": [\"*\"], \"modify\": [] } } ]"),
                   7, "exposures[0].rules.modify", "unknown key");
    EXPECT_REFUSED(with_member("\"remotes\": [ { \"link\": \"a\", \"server\": \"S.1\" } ]",
                               "server-side"),
                   7, "remotes", "client-side");
    EXPECT_REFUSED(with_member("\"remotes\": [ { \"link\": \"a\", \"server\": \"S.1\" },\n"
                               "    { \"link\": \"a\", \"server\": \"S.2\", \"local_progid\": "
                               "\"S.1\" } ]"),
                   8, "remotes[1].local_progid", "already used");
    EXPECT_REFUSED(with_member("\"remotes\": [ { \"link\": \"a\", \"server\": \"S.1\", "
                               "\"quality_on_loss\": \"uncertain\" } ]"),
                   7, "remotes[0].quality_on_loss", "must be one of: bad-comm-failure");
    EXPECT_REFUSED(with_member("\"remotes\": [ { \"link\": \"a\", \"server\": \"" +
                               std::string(256, 's') + "\" } ]"),
                   7, "remotes[0].server", "1 to 255 characters");

    // Rules present with a missing list: that list allows nothing (SEC-007).
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(cfg::parse(with_member("\"exposures\": [ { \"link\": \"a\", \"server\": \"S.1\", "
                                 "\"rules\": { \"read\": [\"*\"] } } ]"),
                     &c, &e));
    CHECK(c.exposures.size() == 1 && c.exposures[0].has_rules &&
          c.exposures[0].rules.write.empty() && c.exposures[0].rules.browse.empty() &&
          c.exposures[0].rules.read.size() == 1);
}

TEST_CASE("core.config_count_limits") {
    std::string links;
    for (int i = 0; i < 65; ++i) {
        links += (i == 0 ? "" : ", ");
        links += "{ \"name\": \"l" + std::to_string(i) + "\", \"mode\": \"listen\" }";
    }
    EXPECT_REFUSED(with_link(links), 4, "links", "at most 64");
}

TEST_CASE("core.config_error_text") {
    cfg::ConfigError e;
    e.line = 7;
    e.column = 21;
    e.path = "links[1].keepalive_ms";
    e.reason = "must be between 250 and 60000 (found 100)";
    CHECK_STR_EQ(e.to_string(),
                 "line 7, column 21: links[1].keepalive_ms: must be between 250 and 60000 (found "
                 "100)");
    e.line = 0;
    e.column = 0;
    e.path.clear();
    e.reason = "empty";
    CHECK_STR_EQ(e.to_string(), "empty");
}

TEST_CASE("core.config_round_trip") {
    cfg::Config a;
    cfg::ConfigError e;
    CHECK(cfg::parse(kFull, &a, &e));
    const std::string text = cfg::to_json(a);
    cfg::Config b;
    CHECK(cfg::parse(text, &b, &e));
    CHECK(a == b);
    CHECK_STR_EQ(cfg::to_json(b), text);
    b.links[0].keepalive_ms = 3000;
    CHECK(a != b);
}

TEST_CASE("core.config_writes_every_field") {
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(cfg::parse("{\"schema\": 1, \"node\": {\"name\": \"n1\", \"role\": \"both\"},"
                     "\"links\": [{\"name\": \"a\", \"mode\": \"listen\"}],"
                     "\"exposures\": [{\"link\": \"a\", \"server\": \"S.1\"}],"
                     "\"remotes\": [{\"link\": \"a\", \"server\": \"R.1\"}]}",
                     &c, &e));
    CHECK_STR_EQ(cfg::to_json(c),
                 "{\n"
                 "  \"schema\": 1,\n"
                 "  \"node\": {\n"
                 "    \"name\": \"n1\",\n"
                 "    \"role\": \"both\"\n"
                 "  },\n"
                 "  \"service\": {\n"
                 "    \"account\": \"\",\n"
                 "    \"log_level\": \"info\"\n"
                 "  },\n"
                 "  \"links\": [\n"
                 "    {\n"
                 "      \"name\": \"a\",\n"
                 "      \"mode\": \"listen\",\n"
                 "      \"address\": \"\",\n"
                 "      \"port\": 0,\n"
                 "      \"peer_fingerprint\": \"\",\n"
                 "      \"allow\": [],\n"
                 "      \"keepalive_ms\": 2000,\n"
                 "      \"missed\": 3,\n"
                 "      \"call_timeout_ms\": 30000,\n"
                 "      \"reconnect\": {\n"
                 "        \"first_ms\": 1000,\n"
                 "        \"max_ms\": 30000\n"
                 "      },\n"
                 "      \"compression\": true\n"
                 "    }\n"
                 "  ],\n"
                 "  \"exposures\": [\n"
                 "    {\n"
                 "      \"link\": \"a\",\n"
                 "      \"server\": \"S.1\",\n"
                 "      \"read_only\": true,\n"
                 "      \"buffer\": {\n"
                 "        \"enabled\": false,\n"
                 "        \"max_mb\": 64\n"
                 "      },\n"
                 "      \"trace\": false\n"  // WP-4.6, ADR-0038: a new field of the format
                 "    }\n"
                 "  ],\n"
                 "  \"remotes\": [\n"
                 "    {\n"
                 "      \"link\": \"a\",\n"
                 "      \"server\": \"R.1\",\n"
                 "      \"local_progid\": \"R.1\",\n"
                 "      \"quality_on_loss\": \"bad-comm-failure\",\n"
                 "      \"status_branch\": \"_SpanCOM\"\n"
                 "    }\n"
                 "  ]\n"
                 "}\n");
}

TEST_CASE("core.config_validate_object") {
    cfg::Config c;
    c.node_name = "n1";
    c.role = cfg::Role::both;
    cfg::ConfigError e;
    CHECK(cfg::validate(c, &e));
    c.node_name.clear();
    CHECK(!cfg::validate(c, &e));
    CHECK(e.path == "node.name" && e.line == 0);
    c.node_name = "n1";
    cfg::Link l;
    l.name = "a";
    l.keepalive_ms = 10;
    c.links.push_back(l);
    CHECK(!cfg::validate(c, &e));
    CHECK(e.path == "links[0].keepalive_ms");
}
