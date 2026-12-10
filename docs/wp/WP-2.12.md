# WP-2.12 — Conformance and equality (M-06)

- **Phase:** 2, under the owner exception ADR-0018. **Branch:** `wp/2.12-conformance`. **Requirement:** DA-010; equality. **Depends on:** WP-2.6 in the plan; WP-2.6 is parked by the owner, so this package covers DA 2.05a only (ADR-0018).
- **Acceptance (Part 3, 3.3):**
  - TC-313 public groups;
  - TC-314 conformance run with the compliance tool, if available;
  - TC-315 equality run, scripted client, one hour, mixed operations.

## What is still missing in the facade

Earlier packages left four methods returning "not implemented":
- `IOPCServer::CreateGroupEnumerator` (DA 2.05a 4.4.4.6);
- `IOPCItemMgt::CreateEnumerator` with `IEnumOPCItemAttributes` (4.5.2.7, 4.5.8, 6.7.4);
- `IOPCGroupStateMgt::CloneGroup` (4.5.3.4);
- the COM enumerators of the connection points (`EnumConnectionPoints`, `EnumConnections`).

All four are required for a 2.0 server object (4.2.1). The test simulation server lacks the first three as well.

## Design

1. **Public groups (DA-010, TC-313):**
   - the facade offers neither `IOPCServerPublicGroups` nor `IOPCPublicGroupStateMgt`; both are optional in 4.2.1, and a query for them returns E_NOINTERFACE;
   - `CreateGroupEnumerator` for public groups returns an empty enumerator with S_FALSE;
   - ADR-0023 (*provisional*) records why the interfaces are absent rather than present and answering E_NOTIMPL.
2. **Group enumerator:** the client's own groups, as `IEnumUnknown` (the group objects) or `IEnumString` (their names), from the facade's own records. No network call.
3. **Item enumerator:**
   - relayed, so that engineering-unit type and information, canonical type, access rights and blobs are the real server's;
   - new AJTP request ITEM_ATTRIBUTES (0x050F) with response ITEM_ATTRIBUTES_RESULT (0x0510);
   - the connector reads the real group's enumerator;
   - the facade puts the client's handles and its own server handles in place of the remote ones.
4. **CloneGroup:**
   - carried out by the facade as the specification describes it: "as if the same set of AddItems calls had been made for the new group";
   - a new group with the same settings, inactive, then the same items with the same client handles, active flags and requested types;
   - not connected to any sink.
5. **Connection point enumerators:** standard COM enumerators over the one connection point and its one connection.
6. **Test simulation server:** the same three methods, from the citations, so that the equality tests compare like with like.

## Tests

- `opc.sim_*`: the test server's group enumerator, item enumerator and CloneGroup, with expected results from the citations.
- **TC-313:**
  - a query for `IOPCServerPublicGroups` and `IOPCPublicGroupStateMgt` returns E_NOINTERFACE;
  - the public group enumerator is empty (S_FALSE).
- **Equality:** group enumerator, item enumerator and CloneGroup through the tunnel equal to a direct connection, server handles excepted.
- **TC-315:**
  - a scripted client with mixed operations (groups, items, active states, reads, writes, asynchronous calls, refreshes, enumerators), logged as text, run directly and through the tunnel, and compared line by line;
  - the normal test run uses a short version: five scripts of 1 000 operations;
  - the one-hour run is a manual test, listed for the owner.
- **TC-314:** the OPC Foundation compliance tool is not on this laptop (membership and licence: owner). Listed as an owner action.

## Sub-tasks

1. Brief, ADR-0023, progress.
2. Test simulation server: group enumerator, item enumerator, CloneGroup; citations; tests.
3. Facade: enumerators, ITEM_ATTRIBUTES, CloneGroup, connection point enumerators; TC-313; equality tests.
4. TC-315 equality run (short in the suite, one hour manual).
5. Full run; merge.

## Result (10 December 2026)

- **TC-313:** passes. Public-group interfaces are absent (E_NOINTERFACE), and the public group enumerator is empty (S_FALSE). See ADR-0023.
- **Enumerators, CloneGroup, connection-point enumerators:** in the facade and the test server. Through the tunnel they give the same results as a direct connection, server handles excepted. One protocol message was added (ITEM_ATTRIBUTES, ADR-0024).
- **TC-315, short version, in every run:** 0 differences in all three builds.
- **TC-315, one hour (`tests/facade/run-equality-hour.cmd`):**
  - The first run found no behavioural difference. But 11 of 1503 scripts could not start a copy of the test server: COM's start time limit (0x80080005) directly, and the tunnel's call time-out while the server started.
  - **Test change, disclosed:** the equality helper now tries to start the server up to three times, as a client would, and logs every retry. A script that still cannot start counts as a difference. The comparison of results was not changed.
  - The one-hour run is repeated after the merge (WP-2.13 record).
- **TC-314:** the OPC Foundation compliance tool is not on this laptop. Owner action.

`build.cmd full`, at the merge:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 266
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 266
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 266
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```
