# WP-3.1 — Exposure list, read-only exposures, item rules, order of checks

- **Phase:** 3, under the owner exception ADR-0027. **Module:** M-09 (security), applied in M-07 (connector). **Requirements:** SEC-005, SEC-006, SEC-007; Part 2, 5.9 "Authorisation".
- **Branch:** `wp/3.1-access-rules`. **Depends on:** WP-2.8.
- **Acceptance (Part 3, 3.4):**
  - TC-208: a peer opens a server not exposed to it → refused; the server is never activated;
  - TC-209: synchronous and asynchronous writes on a read-only exposure → refused at the server-side node; the server is never called;
  - TC-210: read allowed, write denied by pattern → the read succeeds, the write is refused per item, and mixed calls return per-item results.

## What exists already

- WP-2.1 gave the connector an exposure lookup and the read-only flag, from the configuration's `exposures` filtered by link (the host, WP-2.11). WRITE and ASYNC_WRITE on a read-only exposure are already refused before the real server is called.
- The configuration (WP-1.1) already reads `exposures[].rules` with three pattern lists: `browse`, `read` and `write`.

## Design

1. **Order of checks** for every request, on the server-side node (Part 2, 5.9):
   1. link authenticated (TLS and pairing, Phase 1);
   2. exposure allowed for this peer (OPEN; nothing exposed by default);
   3. operation allowed (read-only refuses every write);
   4. item rule;
   5. licence flag (WP-5.x; a placeholder that allows everything until then).
   The first check that fails decides. The real server is called only when all pass.
2. **Item rules (SEC-007), new module `src/security/rules.*`:**
   - The syntax is not given in the specification; ADR-0028 (*provisional*) proposes it:
     - `*` stands for any run of characters (none included), `?` for exactly one;
     - a pattern starting with `!` is a deny pattern;
     - matching ignores upper and lower case.
   - The rule for an operation:
     - no `rules` object on the exposure: everything is allowed;
     - with rules, an item is allowed when it matches at least one allow pattern of that operation's list and no deny pattern;
     - an empty or missing list allows nothing (WP-1.1, SEC-007: "a write to an item with no write rule is refused when rules exist").
   - Limits: at most 1024 patterns per list and 1024 characters per pattern (WP-1.1). Matching takes at most the product of the two lengths: no backtracking explosion on patterns like `*a*a*a*`.
3. **Where each rule applies (connector):**
   - **read:** AddItems and ValidateItems refuse an item that may not be read, per item, with TUNNEL_E_RULE_DENIED. An item never added can be neither read nor subscribed. GetItemProperties and LookupItemIDs check the read rule on their item ID.
   - **write:** WRITE and ASYNC_WRITE check each item's ID. Refused items get TUNNEL_E_RULE_DENIED and are never sent to the server; the others are written, and the result is S_FALSE with per-item errors (TC-210). If no item may be written, the server is not called.
   - **browse:** names returned by BrowseOPCItemIDs are filtered. For a leaf, the full item ID (from GetItemID when the name space is hierarchical) must match the browse rule. Branches are always shown: only items are filtered (a branch name alone gives no access). GetItemID and BrowseAccessPaths check the browse rule on the item ID. An empty result after filtering is S_FALSE, as for an empty browse.
4. **Facade side:** nothing changes. The refusals arrive as per-item errors and results, which the facade passes on unchanged (DA-007).

## Tests

- `security.rules_*`: the matcher (wildcards, deny, case, empty lists, limits, a pattern that would be exponential with naive backtracking).
- TC-208, TC-209, TC-210 through the connector against the test server, with the server's own call counter showing "never called" where required.
- Browse filtering through the tunnel: only allowed leaves appear.

## Files allowed to change

`src/security/**`, `src/connector/**`, `src/service/host.cpp` (passing the rules), `tests/security/**`, `tests/opc/**`, `tests/opcsim/**` (a call counter), `docs/**`.

## Sub-tasks

1. Brief, ADR-0028, progress.
2. The rule matcher and its tests.
3. Read, write and properties rules in the connector; TC-209, TC-210.
4. Browse filtering; TC-208; order of checks.
5. Full run; merge.

## Result (11 December 2026)

- **TC-208** (`connector.tc208_exposure_list`): OPEN of a server registered on the computer but not exposed to the peer is refused with TUNNEL_E_NOT_EXPOSED; no test server process is started.
- **TC-209** (`connector.tc209_read_only_exposure`): synchronous and asynchronous writes on a read-only exposure are refused with TUNNEL_E_READ_ONLY; the server's own write count stays 0.
- **TC-210** (`connector.tc210_item_rules`):
  - AddItems refuses the item that may not be read, per item;
  - a mixed synchronous write gives S_FALSE with [0, TUNNEL_E_RULE_DENIED];
  - a mixed asynchronous write gives one completion with a result for each item (ADR-0029);
  - a write of only refused items never reaches the server (write count 2 of 2 allowed writes);
  - properties of a non-readable item are refused.
- **Browse rule** (`connector.browse_rule_filters_items`): items under a denied pattern are left out of flat and leaf browsing (S_FALSE when nothing is left, DA 4.4.8.3, cited); their IDs are refused; branches are shown.
- **Order of checks** (`connector.order_of_checks_read_only_before_rules`): a read-only exposure refuses a write as read-only even where its rules would allow it.
- **Matcher** (`security.rules_*`, ADR-0028): wildcards, deny, case, empty lists; a 300-star pattern against 1024 characters takes 0 ms.
- **Decision records:** ADR-0028 (pattern syntax) and ADR-0029 (refusals of asynchronous writes in the completion), both *provisional*.
- **Disclosed:**
  - Sub-tasks 3 and 4 were committed together; they share `src/connector/connector.cpp` and one full run.
  - The new connector tests use the new `Exposure::rules` field, so they cannot be compiled against the code before this package.
  - One run of `build.cmd` (before sub-task 4) stopped on TC-407 in the legacy step (it could not open its first session), as in four earlier runs directly after a fresh build. TC-407 does not use the rules. It passed in the run below, and every time it was run alone or in a re-run without rebuilding. See "Owner actions open".

`build.cmd full`, at the merge:

```
===== modern-com32: configure, build, test
100% tests passed, 0 tests failed out of 7
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 287
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 287
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 287
===== legacy-analyze: static analysis build
===== modern-com32-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```
