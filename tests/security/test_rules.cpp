// WP-3.1: item rule patterns (SEC-007, ADR-0028).
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "security/rules.h"
#include "testrunner.h"

namespace sec = spancom::security;

namespace {

sec::ItemRules rules(const std::vector<std::string>& browse, const std::vector<std::string>& read,
                     const std::vector<std::string>& write) {
    return sec::ItemRules::from_lists(browse, read, write);
}

}  // namespace

TEST_CASE("security.rules_wildcards") {
    CHECK(sec::wildcard_match(L"*", L""));
    CHECK(sec::wildcard_match(L"*", L"Plant.Tank1.Level"));
    CHECK(sec::wildcard_match(L"A.B", L"A.B"));
    CHECK(!sec::wildcard_match(L"A.B", L"A.BC"));
    CHECK(!sec::wildcard_match(L"A.BC", L"A.B"));
    CHECK(sec::wildcard_match(L"A*C", L"AC"));
    CHECK(sec::wildcard_match(L"A*C", L"ABBC"));
    CHECK(!sec::wildcard_match(L"A*C", L"ACB"));
    CHECK(sec::wildcard_match(L"TANK?.LEVEL", L"TANK1.LEVEL"));
    CHECK(!sec::wildcard_match(L"TANK?.LEVEL", L"TANK12.LEVEL"));
    CHECK(!sec::wildcard_match(L"TANK?.LEVEL", L"TANK.LEVEL"));
    CHECK(sec::wildcard_match(L"*.LEVEL", L"PLANT.TANK1.LEVEL"));
    CHECK(sec::wildcard_match(L"PLANT.*.LEVEL", L"PLANT.A.B.LEVEL"));
    CHECK(!sec::wildcard_match(L"PLANT.*.LEVEL", L"PLANT.LEVEL"));
    CHECK(sec::wildcard_match(L"**", L"X"));
    CHECK(sec::wildcard_match(L"?*", L"X"));
    CHECK(!sec::wildcard_match(L"?*", L""));
}

TEST_CASE("security.rules_allow_deny_case") {
    const sec::ItemRules r = rules({"*"}, {"*"}, {"*", "!Plant.Breaker*"});
    CHECK(r.allows(sec::RuleOp::write, L"Plant.Valve1"));
    CHECK(!r.allows(sec::RuleOp::write, L"Plant.Breaker1"));
    CHECK(!r.allows(sec::RuleOp::write, L"plant.breaker2"));  // case is ignored (ADR-0028)
    CHECK(!r.allows(sec::RuleOp::write, L"PLANT.BREAKER3"));
    CHECK(r.allows(sec::RuleOp::read, L"Plant.Breaker1"));    // the lists are separate
    CHECK(r.allows(sec::RuleOp::browse, L"Plant.Breaker1"));
    // Non-ASCII letters too.
    const sec::ItemRules u = rules({}, {"\xC3\x84*"}, {});
    CHECK(u.allows(sec::RuleOp::read, L"\u00E4bc"));
}

TEST_CASE("security.rules_empty_lists_allow_nothing") {
    // SEC-007: with rules present, a missing or empty list allows nothing;
    // a deny pattern alone allows nothing either.
    const sec::ItemRules r = rules({"*"}, {"*"}, {});
    CHECK(r.allows(sec::RuleOp::read, L"Any.Item"));
    CHECK(!r.allows(sec::RuleOp::write, L"Any.Item"));
    const sec::ItemRules d = rules({}, {"!X"}, {});
    CHECK(!d.allows(sec::RuleOp::read, L"Y"));
    CHECK(!d.allows(sec::RuleOp::read, L"X"));
    CHECK(!d.allows(sec::RuleOp::browse, L"Y"));
}

TEST_CASE("security.rules_no_backtracking_explosion") {
    // A pattern with many stars against a long item ID that almost matches:
    // naive backtracking takes exponential time here.
    std::string p;
    for (int i = 0; i < 300; ++i) p += "*a";
    p += "*b";
    const sec::ItemRules r = rules({}, {p}, {});
    const std::wstring text(1024, L'a');
    const ULONGLONG t0 = GetTickCount64();
    CHECK(!r.allows(sec::RuleOp::read, text));
    const ULONGLONG took = GetTickCount64() - t0;
    std::printf("    300-star pattern against 1024 characters: %llu ms\n", took);
    CHECK(took < 200);
}
