// WP-1.2: configuration checks of link addresses and allow-lists, default port.
#include <string>

#include "core/config.h"
#include "testrunner.h"

namespace cfg = spancom::config;

namespace {

std::string doc_with_link(const std::string& link) {
    return "{\n  \"schema\": 1,\n  \"node\": { \"name\": \"n1\", \"role\": \"both\" },\n"
           "  \"links\": [\n    " +
           link + "\n  ]\n}\n";
}

bool refused_with(const std::string& doc, const char* path, const char* reason_part) {
    cfg::Config c;
    cfg::ConfigError e;
    if (cfg::parse(doc, &c, &e)) {
        std::printf("    accepted\n");
        return false;
    }
    const bool ok = e.line == 5 && e.path == path && e.reason.find(reason_part) != std::string::npos;
    if (!ok) {
        std::printf("    got: %s\n", e.to_string().c_str());
    }
    return ok;
}

}  // namespace

TEST_CASE("core.config_allow_and_address_forms") {
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(cfg::parse(doc_with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"allow\": "
                                   "[\"10.1.2.0/24\", \"192.0.2.7\", \"fd00::/8\"] }"),
                     &c, &e));
    CHECK(cfg::parse(doc_with_link("{ \"name\": \"a\", \"mode\": \"dial\", \"address\": "
                                   "\"scada01.site.example\" }"),
                     &c, &e));
    CHECK(cfg::parse(doc_with_link("{ \"name\": \"a\", \"mode\": \"dial\", \"address\": "
                                   "\"2001:db8::1\" }"),
                     &c, &e));
    CHECK(cfg::parse(doc_with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"address\": "
                                   "\"10.1.2.3\" }"),
                     &c, &e));
    CHECK(refused_with(doc_with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"allow\": "
                                     "[\"10.1.2.0/24\", \"10.1.2.3/24\"] }"),
                       "links[0].allow[1]", "host bits"));
    CHECK(refused_with(doc_with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"allow\": "
                                     "[\"plant-host\"] }"),
                       "links[0].allow[0]", "address or range"));
    CHECK(refused_with(doc_with_link("{ \"name\": \"a\", \"mode\": \"dial\", \"address\": "
                                     "\"plant host\" }"),
                       "links[0].address", "IP address or a host name"));
    CHECK(refused_with(doc_with_link("{ \"name\": \"a\", \"mode\": \"dial\", \"address\": "
                                     "\"10.1.2.0/24\" }"),
                       "links[0].address", "IP address or a host name"));
    // A listening link binds to a local address: a host name is not accepted.
    CHECK(refused_with(doc_with_link("{ \"name\": \"a\", \"mode\": \"listen\", \"address\": "
                                     "\"plant-host\" }"),
                       "links[0].address", "listening"));
}

TEST_CASE("core.config_default_port") {
    static_assert(cfg::kDefaultPort == 4855, "default port (ADR-0011)");
    cfg::Link l;
    CHECK(cfg::effective_port(l) == 4855);
    l.port = 50123;
    CHECK(cfg::effective_port(l) == 50123);
}

TEST_CASE("core.config_tc201_no_plaintext_option") {
    // SEC-001: there is no way to switch encryption off; such keys are named.
    const char* attempts[] = {
        "{ \"name\": \"a\", \"mode\": \"listen\", \"encryption\": false }",
        "{ \"name\": \"a\", \"mode\": \"listen\", \"tls\": false }",
        "{ \"name\": \"a\", \"mode\": \"listen\", \"plaintext\": true }",
        "{ \"name\": \"a\", \"mode\": \"listen\", \"insecure\": true }",
        "{ \"name\": \"a\", \"mode\": \"listen\", \"cipher_suites\": [\"NULL\"] }",
    };
    for (const char* link : attempts) {
        cfg::Config c;
        cfg::ConfigError e;
        const bool accepted = cfg::parse(doc_with_link(link), &c, &e);
        if (accepted || e.reason.find("encryption cannot be switched off (SEC-001)") ==
                            std::string::npos) {
            std::printf("    %s -> %s\n", link, accepted ? "accepted" : e.to_string().c_str());
            CHECK(false);
        }
    }
    // The same at the top level of the file.
    cfg::Config c;
    cfg::ConfigError e;
    CHECK(!cfg::parse("{\"schema\": 1, \"node\": {\"name\": \"n\", \"role\": \"both\"},"
                      " \"tls\": {\"enabled\": false}}",
                      &c, &e));
    CHECK(e.reason.find("encryption cannot be switched off (SEC-001)") != std::string::npos);
}
