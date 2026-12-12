// WP-1.6: pairing file, enrolment store, authorised-peer list (SEC-002,
// SEC-003; TC-205 local half).
#include <windows.h>

#include <cstdio>
#include <string>

#include "core/log.h"
#include "security/pairing.h"
#include "security/secret_store.h"
#include "test_files.h"
#include "testrunner.h"

namespace sec = spancom::security;
using spancom::test::TempDir;

namespace {

const std::uint64_t kHour = 3600ull * 1000ull * sec::kHundredNsPerMs;

sec::PairingFile sample(std::uint64_t now) {
    sec::PairingFile f;
    f.node_name = "plant-gw-1";
    f.link = "to-plant";
    f.address = "plant-host.site.example";
    f.port = 4855;
    f.fingerprint = std::string(64, 'a');
    f.token = std::string(64, '0');
    f.expires_utc = now + 24 * kHour;
    return f;
}

}  // namespace

TEST_CASE("security.pairing_file_round_trip") {
    const std::uint64_t now = spancom::current_time_utc();
    const sec::PairingFile f = sample(now);
    const std::string text = sec::write_pairing_file(f);
    std::printf("%s", text.c_str());
    sec::PairingFile back;
    std::string why;
    CHECK(sec::read_pairing_file(text, now, &back, &why));
    CHECK(back.node_name == f.node_name && back.link == f.link && back.address == f.address);
    CHECK(back.port == 4855 && back.fingerprint == f.fingerprint && back.token == f.token);
    CHECK(back.expires_utc / 10000000 == f.expires_utc / 10000000);  // to the second
    // Damaged or foreign files are refused with a reason.
    struct Bad {
        std::string text;
        const char* reason;
    };
    const Bad bad[] = {
        {"not json", "not valid JSON"},
        {"{\"other\": 1}", "not a SpanCOM pairing file"},
        {text.substr(0, text.size() / 2), "not valid JSON"},
    };
    for (const Bad& b : bad) {
        CHECK(!sec::read_pairing_file(b.text, now, &back, &why));
        std::printf("    refused: %s\n", why.c_str());
        CHECK(why.find(b.reason) != std::string::npos);
    }
    sec::PairingFile g = f;
    g.fingerprint = "xyz";
    CHECK(!sec::read_pairing_file(sec::write_pairing_file(g), now, &back, &why));
    CHECK(why.find("fingerprint") != std::string::npos);
    g = f;
    g.token = std::string(63, '1');
    CHECK(!sec::read_pairing_file(sec::write_pairing_file(g), now, &back, &why));
    CHECK(why.find("token") != std::string::npos);
    g = f;
    g.address = "bad host name";
    CHECK(!sec::read_pairing_file(sec::write_pairing_file(g), now, &back, &why));
    CHECK(why.find("address") != std::string::npos);
    g = f;
    g.port = 0;
    CHECK(!sec::read_pairing_file(sec::write_pairing_file(g), now, &back, &why));
    CHECK(why.find("port") != std::string::npos);
}

TEST_CASE("security.pairing_file_expired") {
    const std::uint64_t now = spancom::current_time_utc();
    sec::PairingFile f = sample(now);
    f.expires_utc = now - kHour;
    sec::PairingFile back;
    std::string why;
    CHECK(!sec::read_pairing_file(sec::write_pairing_file(f), now, &back, &why));
    std::printf("    %s\n", why.c_str());
    CHECK(why.find("expired") != std::string::npos);
    CHECK(why.find(sec::format_utc(f.expires_utc)) != std::string::npos);
    CHECK(sec::format_utc(f.expires_utc).find(" UTC") != std::string::npos);
}

TEST_CASE("security.enrolment_once_and_expiry") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\enrolments.dat";
    const std::string me = sec::current_account_sid().value();
    const std::uint64_t now = spancom::current_time_utc();
    std::string token;
    {
        sec::EnrolmentStore s(path, me);
        CHECK(s.load().ok());
        auto t = s.create("to-plant", now, kHour);
        CHECK(t.ok() && t.value().size() == 64);
        token = t.value();
        CHECK(s.open_for("to-plant", now));
        CHECK(!s.open_for("other-link", now));
    }
    // Only the hash is stored: the file does not contain the token.
    auto raw = sec::read_secret_file(path);
    CHECK(raw.ok() && raw.value().find(token) == std::string::npos);
    // Reloaded from the file, the token works once.
    sec::EnrolmentStore s(path, me);
    CHECK(s.load().ok());
    CHECK(s.consume("other-link", token, now) == sec::EnrolResult::invalid);
    CHECK(s.consume("to-plant", std::string(64, 'f'), now) == sec::EnrolResult::invalid);
    CHECK(s.consume("to-plant", token, now) == sec::EnrolResult::ok);
    CHECK(s.consume("to-plant", token, now) == sec::EnrolResult::used);
    CHECK(!s.open_for("to-plant", now));
    // Expiry.
    auto t2 = s.create("to-plant", now, kHour);
    CHECK(t2.ok());
    // An expired token stays listed for a day, so that an importer who comes
    // late gets the precise reason (TC-205) instead of a bare TLS refusal;
    // the token itself is refused all the same.
    CHECK(s.open_for("to-plant", now + 2 * kHour));
    CHECK(s.consume("to-plant", t2.value(), now + 2 * kHour) == sec::EnrolResult::expired);
    CHECK(s.consume("to-plant", t2.value(), now + 2 * kHour) == sec::EnrolResult::expired);
    // Purged 24 hours after it expired.
    CHECK(!s.open_for("to-plant", now + 26 * kHour));
    CHECK_STR_EQ(sec::enrol_check(sec::EnrolResult::used), "enrol.used");
    CHECK_STR_EQ(sec::enrol_check(sec::EnrolResult::expired), "enrol.expired");
    CHECK_STR_EQ(sec::enrol_check(sec::EnrolResult::invalid), "enrol.invalid");
    // Two tokens are never the same.
    auto a = s.create("x", now, kHour);
    auto b = s.create("x", now, kHour);
    CHECK(a.ok() && b.ok() && a.value() != b.value());
}

TEST_CASE("security.authorised_peers_store") {
    TempDir dir;
    const std::wstring path = dir.path() + L"\\peers.dat";
    const std::string me = sec::current_account_sid().value();
    const std::string fa(64, 'a');
    const std::string fb(64, 'b');
    {
        sec::PeerStore s(path, me);
        CHECK(s.load().ok());
        sec::AuthorisedPeer p;
        p.fingerprint = fa;
        p.name = "node A";
        p.link = "to-a";
        p.added_utc = 1;
        CHECK(s.add(p).ok());
        p.fingerprint = fb;
        p.name = "node B";
        p.link = "to-b";
        CHECK(s.add(p).ok());
        CHECK(s.contains("to-a", fa) && s.contains("to-b", fb));
        CHECK(!s.contains("to-a", fb));  // per link
    }
    sec::PeerStore s(path, me);
    CHECK(s.load().ok());
    CHECK(s.list().size() == 2 && s.contains("to-a", fa));
    CHECK(s.remove(fa).ok());
    CHECK(!s.contains("to-a", fa));
    CHECK(s.remove(fa).code() == spancom::ErrorCode::not_found);
    sec::PeerStore again(path, me);
    CHECK(again.load().ok() && again.list().size() == 1);
    // A damaged file is an error and the list stays empty.
    DeleteFileW(path.c_str());  // the protected file cannot be opened for writing
    CHECK(spancom::test::write_all(path, "garbage"));
    sec::PeerStore damaged(path, me);
    CHECK(!damaged.load().ok());
    CHECK(damaged.list().empty() && !damaged.contains("to-b", fb));
}

TEST_CASE("security.pending_tokens_store") {
    // WP-4.1: the importing node's waiting tokens, one per link, protected
    // like the other identity files; expired entries are not offered.
    TempDir dir;
    const std::wstring path = dir.path() + L"\\pending.dat";
    const std::string me = sec::current_account_sid().value();
    const std::uint64_t now = spancom::current_time_utc();
    {
        sec::PendingStore s(path, me);
        CHECK(s.load().ok());  // missing file: empty
        sec::PendingEnrolment a;
        a.link = "to-plant";
        a.fingerprint = std::string(64, 'A');
        a.token = std::string(64, 'b');
        a.expires_utc = now + kHour;
        CHECK(s.put(a).ok());
        sec::PendingEnrolment old = a;
        old.link = "to-old";
        old.expires_utc = now - 1;
        CHECK(s.put(old).ok());
        sec::PendingEnrolment bad = a;
        bad.token = "short";
        CHECK(!s.put(bad).ok());
        a.token = std::string(64, 'c');
        CHECK(s.put(a).ok());  // replaces the entry of the same link
    }
    sec::PendingStore s(path, me);
    CHECK(s.load().ok());
    CHECK(s.list().size() == 2);
    sec::PendingEnrolment found;
    CHECK(s.find("to-plant", now, &found));
    CHECK_STR_EQ(found.token, std::string(64, 'c'));
    CHECK_STR_EQ(found.fingerprint, std::string(64, 'a'));  // normalised
    CHECK(!s.find("to-old", now, &found));                  // expired
    CHECK(s.remove("to-plant").ok());
    CHECK(s.remove("to-none").ok());
    CHECK(!s.find("to-plant", now, &found));
    // Protected like the other secret files (SEC-010): nothing for Users.
    const auto acl = sec::file_access_list(path);
    CHECK(acl.ok());
    CHECK(acl.ok() && acl.value().find(";;;BU)") == std::string::npos);
    // A damaged file: an error, and nothing is offered.
    CHECK(sec::write_secret_file(path, "[ { \"link\": 1 } ]", me).ok());
    sec::PendingStore d(path, me);
    CHECK(!d.load().ok());
    CHECK(d.list().empty());
}
