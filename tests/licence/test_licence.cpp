// WP-5.1 licence tests (LIC-001..003, TC-601; ADR-0044). Keys are made for
// each test, except where the build's own (test) key is the subject.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/config_store.h"
#include "core/text.h"
#include "licence/licence.h"
#include "security/identity.h"
#include "security/secret_store.h"
#include "test_files.h"
#include "testrunner.h"

namespace lic = spancom::licence;

namespace {

const std::string kFpA(64, 'a');
const std::string kFpB = std::string(32, 'b') + std::string(32, '1');
const std::string kFpC(64, 'c');

lic::Licence sample() {
    lic::Licence l;
    l.id = "L-2027-0001";
    l.licensee = "Example plant";
    l.features = lic::kDA;
    l.nodes = {kFpA, kFpB};
    l.issued = "2026-12-01";
    l.expires = "2027-12-31";
    return l;
}

struct Keys {
    lic::KeyPair k;
    bool ok = false;
    Keys() {
        spancom::Result<lic::KeyPair> r = lic::generate_key();
        ok = r.ok();
        if (ok) k = r.value();
    }
};

std::string signed_text(const std::string& body, const lic::KeyPair& k) {
    spancom::Result<std::string> f = lic::sign(body, k.private_hex);
    return f.ok() ? f.value() : std::string();
}

std::string replace_once(std::string s, const std::string& from, const std::string& to) {
    const std::size_t at = s.find(from);
    if (at != std::string::npos) s.replace(at, from.size(), to);
    return s;
}

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

bool any_line_has(const std::vector<std::string>& lines, const std::string& part) {
    for (const std::string& l : lines) {
        if (contains(l, part)) return true;
    }
    return false;
}

// The reason read() gives, or "accepted".
std::string reason_of(const std::string& text, const std::string& pub) {
    spancom::Result<lic::Licence> r = lic::read(text, pub);
    return r.ok() ? std::string("accepted") : r.error().message();
}

std::wstring temp_file(const wchar_t* name) {
    wchar_t base[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, base);
    return std::wstring(base) + L"spancom-lic-" + std::to_wstring(GetCurrentProcessId()) + L"-" + name;
}

}  // namespace

TEST_CASE("licence.valid_accepted") {
    // TC-601, first case: a valid file is accepted.
    Keys keys;
    CHECK(keys.ok);
    CHECK(keys.k.private_hex.size() == 64);
    CHECK(keys.k.public_hex.size() == 130);
    const std::string text = signed_text(lic::body_text(sample()), keys.k);
    std::printf("%s", text.c_str());
    CHECK(text.compare(0, std::string(lic::kTitle).size(), lic::kTitle) == 0);
    const std::size_t sig = text.find("\nsignature: ");
    CHECK(sig != std::string::npos);
    if (sig != std::string::npos) CHECK(text.size() == sig + 12 + 128 + 1);  // 128 digits and a line end
    spancom::Result<lic::Licence> r = lic::read(text, keys.k.public_hex);
    if (!r.ok()) std::printf("    refused: %s\n", r.error().message().c_str());
    CHECK(r.ok());
    const lic::Licence& l = r.value();
    CHECK_STR_EQ(l.id, "L-2027-0001");
    CHECK_STR_EQ(l.licensee, "Example plant");
    CHECK(l.features == lic::kDA);
    CHECK(l.nodes.size() == 2);
    CHECK(l.lists(kFpA) && l.lists(kFpB) && !l.lists(kFpC));
    CHECK_STR_EQ(l.issued, "2026-12-01");
    CHECK_STR_EQ(l.expires, "2027-12-31");
    CHECK_STR_EQ(lic::refusal(l, "2026-12-12", kFpA), "");
    CHECK_STR_EQ(lic::refusal(l, "2027-12-31", kFpB), "");  // the expiry day itself still counts
}

TEST_CASE("licence.altered_refused") {
    // TC-601, second case: any change after signing is refused.
    Keys keys;
    const std::string text = signed_text(lic::body_text(sample()), keys.k);
    const std::string expect = "the signature does not match";
    const std::string a = reason_of(replace_once(text, "Example plant", "Example plbnt"), keys.k.public_hex);
    std::printf("    licensee changed: %s\n", a.c_str());
    CHECK(contains(a, expect));
    CHECK(contains(reason_of(replace_once(text, "features: DA", "features: DA, HDA"), keys.k.public_hex), expect));
    CHECK(contains(reason_of(replace_once(text, "expires: 2027-12-31", "expires: 2037-12-31"), keys.k.public_hex),
                   expect));
    CHECK(contains(reason_of(replace_once(text, "nodes: " + kFpA, "nodes: " + kFpC), keys.k.public_hex), expect));
    // One digit of the signature changed.
    std::string s = text;
    const std::size_t at = s.find("signature: ") + 11;
    s[at] = s[at] == '0' ? '1' : '0';
    CHECK(contains(reason_of(s, keys.k.public_hex), expect));
    // A line added before the signature.
    CHECK(contains(reason_of(replace_once(text, "\nsignature: ", "\nnote: extra\nsignature: "), keys.k.public_hex),
                   expect));
}

TEST_CASE("licence.expired_refused_with_reason") {
    // TC-601, third case: an expired file is refused with the reason.
    Keys keys;
    lic::Licence l = sample();
    l.expires = "2026-11-30";
    spancom::Result<lic::Licence> r = lic::read(signed_text(lic::body_text(l), keys.k), keys.k.public_hex);
    CHECK(r.ok());  // it reads; it is not in force
    const std::string why = lic::refusal(r.value(), "2026-12-12", kFpA);
    std::printf("    expired: %s\n", why.c_str());
    CHECK_STR_EQ(why, "the licence expired on 2026-11-30");
    // "never" expires.
    l.expires.clear();
    const std::string body = lic::body_text(l);
    CHECK(contains(body, "\nexpires: never\n"));
    spancom::Result<lic::Licence> n = lic::read(signed_text(body, keys.k), keys.k.public_hex);
    CHECK(n.ok());
    CHECK(n.value().expires.empty());
    CHECK_STR_EQ(lic::refusal(n.value(), "2099-01-01", kFpA), "");
}

TEST_CASE("licence.other_node_refused") {
    Keys keys;
    lic::Licence l = sample();
    // Fingerprints may be written with ':' and in upper case.
    std::string colons;
    for (std::size_t i = 0; i < 64; i += 2) {
        if (i) colons += ':';
        colons += "CC";
    }
    l.nodes = {kFpA, colons};
    spancom::Result<lic::Licence> r = lic::read(signed_text(lic::body_text(l), keys.k), keys.k.public_hex);
    CHECK(r.ok());
    if (r.ok()) {
        CHECK(r.value().lists(kFpC));
        const std::string why = lic::refusal(r.value(), "2026-12-12", kFpB);
        std::printf("    other node: %s\n", why.c_str());
        CHECK(contains(why, "this licence is for other nodes"));
        CHECK(contains(why, kFpB));
    }
}

TEST_CASE("licence.other_key_refused") {
    Keys k1;
    Keys k2;
    const std::string text = signed_text(lic::body_text(sample()), k1.k);
    CHECK(contains(reason_of(text, k2.k.public_hex), "the signature does not match"));
    const std::string bad = reason_of(text, "04abcd");
    std::printf("    bad key: %s\n", bad.c_str());
    CHECK(contains(bad, "public key"));
}

TEST_CASE("licence.format_limits") {
    Keys keys;
    const std::string pub = keys.k.public_hex;
    const std::string body = lic::body_text(sample());
    auto check_reason = [&](const std::string& text, const std::string& part) {
        const std::string why = reason_of(text, pub);
        std::printf("    %s\n", why.c_str());
        CHECK(contains(why, part));
    };
    // The title line.
    check_reason(signed_text(replace_once(body, lic::kTitle, "Some other licence"), keys.k), "not a SpanCOM licence");
    // Each required field, missing.
    for (const char* field : {"format", "id", "licensee", "features", "nodes", "issued", "expires"}) {
        std::string b = body;
        const std::size_t at = b.find(std::string("\n") + field + ": ");
        CHECK(at != std::string::npos);
        const std::size_t end = b.find('\n', at + 1);
        b.erase(at, end - at);
        check_reason(signed_text(b, keys.k), std::string("\"") + field + "\" is missing");
    }
    // A repeated field.
    check_reason(signed_text(replace_once(body, "\nid: ", "\nid: X\nid: "), keys.k), "\"id\" appears twice");
    // A newer format.
    check_reason(signed_text(replace_once(body, "format: 1", "format: 2"), keys.k), "newer");
    // Bad values.
    check_reason(signed_text(replace_once(body, "expires: 2027-12-31", "expires: 2027-13-01"), keys.k), "expires");
    check_reason(signed_text(replace_once(body, "issued: 2026-12-01", "issued: 1 Dec 2026"), keys.k), "issued");
    check_reason(signed_text(replace_once(body, kFpA, "abc"), keys.k), "fingerprint");
    {
        lic::Licence many = sample();
        many.nodes.assign(lic::kMaxNodes + 1, kFpA);
        check_reason(signed_text(lic::body_text(many), keys.k), "nodes");
    }
    // The signature line.
    check_reason(body, "no signature");
    check_reason(body + "signature: 12zz\n", "signature");
    check_reason(signed_text(body, keys.k) + "extra: after\n", "after the signature");
    // Size.
    check_reason(std::string(lic::kTitle) + "\n" + std::string(lic::kMaxFileBytes, 'x'), "larger");
    check_reason(std::string(), "empty");
}

TEST_CASE("licence.windows_line_ends") {
    Keys keys;
    std::string text = signed_text(lic::body_text(sample()), keys.k);
    std::string crlf;
    for (char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    CHECK_STR_EQ(reason_of(crlf, keys.k.public_hex), "accepted");
    // Without a line end after the signature, too.
    text.pop_back();
    CHECK_STR_EQ(reason_of(text, keys.k.public_hex), "accepted");
}

TEST_CASE("licence.feature_flags") {
    // LIC-003: the flags gate feature groups; unknown names are ignored.
    std::vector<std::string> unknown;
    CHECK(lic::parse_features("DA, hda,UA,MQTT", &unknown) == (lic::kDA | lic::kHDA | lic::kUA));
    CHECK(unknown.size() == 1 && unknown[0] == "MQTT");
    unknown.clear();
    CHECK(lic::parse_features("AE, REDUNDANCY, ONE-WAY", &unknown) == (lic::kAE | lic::kRedundancy | lic::kOneWay));
    CHECK(unknown.empty());
    CHECK_STR_EQ(lic::feature_text(lic::kDA | lic::kAE), "DA, AE");
    CHECK_STR_EQ(lic::feature_text(lic::kAllFeatures), "DA, HDA, AE, REDUNDANCY, ONE-WAY, UA");
    CHECK_STR_EQ(lic::feature_text(0), "none");
    Keys keys;
    lic::Licence l = sample();
    l.features = lic::kHDA;
    l.unknown_features = {"MQTT"};
    const std::string body = lic::body_text(l);
    CHECK(contains(body, "\nfeatures: HDA, MQTT\n"));
    spancom::Result<lic::Licence> r = lic::read(signed_text(body, keys.k), keys.k.public_hex);
    CHECK(r.ok());
    if (r.ok()) {
        CHECK(r.value().features == lic::kHDA);
        CHECK(r.value().unknown_features.size() == 1);
    }
    // In force: the licence's flags when valid; every flag in the trial; none after it.
    lic::NodeLicence n;
    n.valid = true;
    n.licence = l;
    CHECK(lic::features_in_force(n, false) == lic::kHDA);
    CHECK(lic::features_in_force(n, true) == lic::kHDA);
    n.valid = false;
    CHECK(lic::features_in_force(n, false) == lic::kAllFeatures);
    CHECK(lic::features_in_force(n, true) == 0);
}

TEST_CASE("licence.trial_state") {
    // LIC-002, TC-602: the trial clock and what a link shows.
    const lic::Trial t(1000, lic::kTrialMs);
    CHECK(!t.ended(1000 + lic::kTrialMs - 1));
    CHECK(t.ended(1000 + lic::kTrialMs));
    CHECK(t.left_ms(1000 + 60000) == lic::kTrialMs - 60000);
    CHECK_STR_EQ(lic::duration_text(lic::kTrialMs), "2 h");
    CHECK_STR_EQ(lic::duration_text(lic::kTrialMs - 60000), "1 h 59 min");
    CHECK_STR_EQ(lic::duration_text(60000), "1 min");
    CHECK_STR_EQ(lic::duration_text(45000), "45 s");
    CHECK_STR_EQ(lic::duration_text(6000), "6 s");
    lic::NodeLicence none;
    CHECK_STR_EQ(lic::link_state_text(none, false, t, 1000), "trial: 2 h left");
    CHECK_STR_EQ(lic::link_state_text(none, false, t, 1000 + lic::kTrialMs), "trial ended");
    lic::NodeLicence n;
    n.present = true;
    n.valid = true;
    n.licence = sample();
    CHECK(lic::link_covered(n, {kFpB}));
    CHECK(lic::link_covered(n, {kFpC, kFpB}));
    CHECK(!lic::link_covered(n, {kFpC}));
    CHECK(!lic::link_covered(n, {}));
    CHECK(!lic::link_covered(none, {kFpB}));
    CHECK_STR_EQ(lic::link_state_text(n, true, t, 1000 + lic::kTrialMs),
                 "licensed to Example plant (DA), until 2027-12-31");
    CHECK_STR_EQ(lic::link_state_text(n, false, t, 1000),
                 "trial: 2 h left (the licence does not list this link's peer)");
    n.licence.expires.clear();
    CHECK_STR_EQ(lic::link_state_text(n, true, t, 1000), "licensed to Example plant (DA), no expiry");
    const std::string msg = lic::trial_ended_message(lic::Trial(0, 6000));
    std::printf("    %s\n", msg.c_str());
    CHECK_STR_EQ(msg,
                 "The trial session ended after 6 s: this link is not covered by a licence. Load a licence "
                 "(spancom licence load <file>) and restart the service, or restart the service for a new "
                 "trial session.");
}

TEST_CASE("licence.expiry_warning") {
    // ADR-0044 point 7: warned from 30 days before the expiry date.
    CHECK(lic::days_between("2026-12-12", "2027-01-11") == 30);
    CHECK(lic::days_between("2027-02-28", "2027-03-01") == 1);
    CHECK(lic::days_between("2028-02-28", "2028-03-01") == 2);
    CHECK(lic::days_between("x", "2027-03-01") == 0);
    CHECK(lic::today_utc().size() == 10);
    Keys keys;
    lic::Licence l = sample();
    l.expires = "2027-01-01";
    const std::wstring path = temp_file(L"warn.lic");
    CHECK(spancom::test::write_all(path, signed_text(lic::body_text(l), keys.k)));
    lic::NodeLicence n = lic::check_node(path, kFpA, "2026-12-12", keys.k.public_hex);
    CHECK(n.present && n.valid);
    CHECK(n.days_left == 20);
    std::vector<std::string> lines = lic::show_lines(n);
    for (const std::string& s : lines) std::printf("    | %s\n", s.c_str());
    CHECK(any_line_has(lines, "Example plant"));
    CHECK(any_line_has(lines, "L-2027-0001"));
    CHECK(any_line_has(lines, kFpB));
    CHECK(any_line_has(lines, "expires in 20 days"));
    // Far from the expiry: no warning.
    n = lic::check_node(path, kFpA, "2026-11-01", keys.k.public_hex);
    CHECK(!any_line_has(lic::show_lines(n), "expires in"));
    // Missing, altered and other-node files.
    n = lic::check_node(temp_file(L"none.lic"), kFpA, "2026-12-12", keys.k.public_hex);
    CHECK(!n.present && !n.valid);
    lines = lic::show_lines(n);
    for (const std::string& s : lines) std::printf("    | %s\n", s.c_str());
    CHECK(any_line_has(lines, "no licence"));
    CHECK(any_line_has(lines, "trial"));
    CHECK(spancom::test::write_all(path, replace_once(signed_text(lic::body_text(l), keys.k), "plant", "plans")));
    n = lic::check_node(path, kFpA, "2026-12-12", keys.k.public_hex);
    CHECK(n.present && !n.valid);
    CHECK(contains(n.problem, "the signature does not match"));
    CHECK(any_line_has(lic::show_lines(n), "the signature does not match"));
    CHECK(spancom::test::write_all(path, signed_text(lic::body_text(l), keys.k)));
    n = lic::check_node(path, kFpC, "2026-12-12", keys.k.public_hex);
    CHECK(n.present && !n.valid);
    CHECK(contains(n.problem, "other nodes"));
    n.test_key = true;
    CHECK(any_line_has(lic::show_lines(n), lic::kTestKeyWarning));
    DeleteFileW(path.c_str());
}

TEST_CASE("licence.product_key") {
    // ADR-0044 point 4: until the owner's key is set, the build trusts the
    // test key, and says so.
    const std::string text = spancom::test::read_all(SPANCOM_TEST_LICENCE_KEY_FILE);
    const std::size_t at = text.find("public: ");
    CHECK(at != std::string::npos);
    const std::string pub = at == std::string::npos ? std::string() : text.substr(at + 8, 130);
    std::printf("    product key: %s...\n", lic::product_public_key().substr(0, 16).c_str());
    if (lic::product_public_key() != pub) {
        std::printf("    this build trusts another key (the owner's): nothing more to check\n");
        CHECK(!lic::product_key_is_test_key());
        return;
    }
    CHECK(lic::product_key_is_test_key());
    // The test key signs licences the product accepts.
    const std::size_t p = text.find("private: ");
    CHECK(p != std::string::npos);
    spancom::Result<std::string> f = lic::sign(lic::body_text(sample()), text.substr(p + 9, 64));
    CHECK(f.ok());
    CHECK(lic::read(f.value(), lic::product_public_key()).ok());
}

TEST_CASE("licence.certificate_fingerprint") {
    auto id = spancom::security::NodeIdentity::create("node-x");
    auto sid = spancom::security::current_account_sid();
    CHECK(id.ok() && sid.ok());
    const std::wstring folder = temp_file(L"id");
    CreateDirectoryW(folder.c_str(), nullptr);
    CHECK(id.value()->save(folder, sid.value()).ok());
    spancom::Result<std::string> fp = lic::certificate_fingerprint(folder + L"\\node.crt");
    CHECK(fp.ok());
    CHECK_STR_EQ(fp.value(), id.value()->fingerprint());
    CHECK(!lic::certificate_fingerprint(folder + L"\\missing.crt").ok());
    DeleteFileW((folder + L"\\node.crt").c_str());
    DeleteFileW((folder + L"\\node.key").c_str());
    RemoveDirectoryW(folder.c_str());
}
