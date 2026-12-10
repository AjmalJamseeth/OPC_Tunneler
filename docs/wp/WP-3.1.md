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
   - **browse:** names returned by BrowseOPCItemIDs are filtered. For a leaf, the full item ID (from GetItemID when the name space is hierarchical) must match the browse rule. For a branch, the branch is shown when the browse rule could match something below it (the deny patterns are applied to leaves only). GetItemID and BrowseAccessPaths check the browse rule on the item ID.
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
