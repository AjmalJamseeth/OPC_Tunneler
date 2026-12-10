# WP-3.2 — Audit log with the calling Windows account

- **Phase:** 3, under the owner exception ADR-0027. **Module:** M-09 (security), used by M-06 (facade) and M-07 (connector). **Requirement:** SEC-008; Part 2, 5.9 "Audit".
- **Branch:** `wp/3.2-audit`. **Depends on:** WP-3.1.
- **Acceptance (Part 3, 3.4):**
  - TC-211: 100 writes by two Windows accounts → 100 records with the right account, item, value and result;
  - TC-212: audit file made unwritable → writes refused; reads continue.

## Design

1. **The calling account (client node, facade).** At each synchronous and asynchronous write, the facade reads the calling client's Windows account from COM: `CoImpersonateClient`, then the thread's token user as `DOMAIN\user`, then `CoRevertToSelf`. A call from inside the facade's own process (tests) has no COM caller; the process's own account is used.
2. **Protocol (ADR-0030, *provisional*).** WRITE and ASYNC_WRITE carry the account as one more text field (at most 512 bytes). Like ADR-0024, this changes the message format before the first release; both nodes must be the same release.
3. **The audit log (server-side node, new module `src/security/audit.*`).**
   - An append-only text file, `audit.log` in the data folder: one line per record, UTF-8 with CRLF, fields separated by tabs and escaped.
   - The file is opened for appending only, for each record, and closed again. A file that cannot be opened, or a full disk, shows at once.
   - **Writes (Part 2, 5.9):**
     - before a write is carried out, the log is checked: the file must open for appending;
     - if it does not, the write is refused with TUNNEL_E_AUDIT_FAILED for every item, and the real server is not called;
     - after the write, one record per item: time (UTC), peer, account, server, item, value and result;
     - the records are written before the result goes back to the client;
     - if writing the record fails after the write was carried out, the failure is counted (`Connector::audit_failures`) and the result still goes back: the write cannot be undone.
   - **Other events (SEC-008):** link up and down, and certificates refused by pairing, through the hooks that Phase 1 left for this. Configuration changes are recorded with WP-4.4 (changes while running); until then the configuration is read only at start.
   - **Reads continue** when the audit log fails (TC-212).
4. **Order of checks** (Part 2, 5.9, extended by WP-3.1): exposure → read-only → item rule → audit ready → licence flag (later) → the real server.

## Tests

- `security.audit_*`: record format and escaping, append-only, a read-only file refuses, recovery when the file can be written again.
- Codec: WRITE and ASYNC_WRITE with the account, round trip and limits; fuzz targets updated.
- **TC-211:** 100 writes through the connector with two account names, 50 each: 100 records with the right account, item, value and result. Facade: a write through the tunnel records this process's own account. The run with two real Windows accounts is an owner lab action (it needs a second local user).
- **TC-212:** the audit file made read-only: synchronous and asynchronous writes refused with TUNNEL_E_AUDIT_FAILED and never carried out (the server's write count is unchanged); reads continue; once the file is writable again, writes work.

## Files allowed to change

`src/security/**`, `src/codec/session.*`, `src/facade/**`, `src/connector/**`, `src/service/host.cpp`, `tests/security/**`, `tests/codec/**`, `tests/fuzz/**`, `tests/opc/**`, `tests/facade/**`, `docs/**`.

## Sub-tasks

1. Brief, ADR-0030, progress.
2. The audit log module and its tests.
3. The account in WRITE and ASYNC_WRITE; the facade reads it; codec tests.
4. The connector writes the records and refuses writes when the log fails; host wiring and other events; TC-211, TC-212.
5. Full run; merge.

## Result (11 December 2026)

- **TC-211** (`connector.tc211_audit_of_writes`): 100 writes with two account names, 50 each, give 100 records, each with the right peer, account, server, item, value and result.
- **Facade** (`facade.write_audited_with_caller_account`): a synchronous and an asynchronous write through the tunnel are recorded on the server-side node with the calling Windows account (this process's own, for a call from inside it). The asynchronous one is recorded at its completion, before the completion goes on.
- **TC-212** (`connector.tc212_audit_failure_refuses_writes`):
  - with the audit file read-only, a synchronous write is refused with TUNNEL_E_AUDIT_FAILED for each item, and an asynchronous one completes with it;
  - neither is carried out (the server's write count is unchanged);
  - reads continue;
  - once the file is writable again, writes work.
- **Audit module** (`security.audit_*`): record format and escaping, append-only, refusal of an unwritable file, recovery.
- **Also recorded:**
  - link up and down, and certificates refused by pairing; written off the network threads (ADR-0016);
  - writes refused as read-only or by an item rule (they are write attempts).
- **Decision record:** ADR-0030 (*provisional*), the account in WRITE and ASYNC_WRITE.
- **Open, for the owner:** TC-211 with two real Windows accounts needs a second local user (lab action).
- **Disclosed:**
  - The first full run stopped on TC-407 in the legacy step, straight after the fresh build; the re-run passed legacy and stopped on TC-407 in the modern step, again straight after its fresh build; the modern tests then passed when re-run without rebuilding. This is the pattern already recorded in "Owner actions open".
  - The AddressSanitizer run then passed, and static analysis found an unchecked `CoRevertToSelf` in the new facade code. Fixed: no account is given if the impersonation cannot be ended.
  - The final run below is a single clean run.

`build.cmd full`, at the merge:

```
===== modern-com32: configure, build, test
100% tests passed, 0 tests failed out of 7
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 293
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 293
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 293
===== legacy-analyze: static analysis build
===== modern-com32-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```
