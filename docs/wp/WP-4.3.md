# WP-4.3 — Pairing wizard, firewall rule, pre-flight check

- **Phase:** 4, under the owner exception ADR-0032. **Modules:** M-13, M-12. **Requirements:** CFG-004, CFG-005, CFG-006; Part 2, 5.3 and 7.1 to 7.3.
- **Branch:** `wp/4.3-pairing-wizard`. **Depends on:** WP-4.1, WP-1.6.
- **Acceptance (Part 3, 3.5 and 4):**
  - **TC-501:** a first-time user pairs two machines and the link is up in under 15 minutes (owner's timing, lab);
  - **TC-502:** after "Apply", the firewall rule exists and matches the port;
  - **TC-503:** each of these is reported with its remedy: a service account without access to the OPC server, a proxy/stub that is not registered, a port in use.

## What changes, in plain words

1. **Pre-flight check** (`spancom check preflight`, and the Diagnostics tab of the tool). Before pairing, it reports, each with a plain remedy:
   - **OPC components:** whether the OPC proxy/stub components are registered for the OPC interfaces, in each view (32-bit and 64-bit) the node uses.
   - **Each exposed OPC server:** whether it is installed, whether it is 32-bit or 64-bit, and whether the service account may launch and access it under its DCOM permissions. Servers set to run as "the interactive user" are named, because they work only while somebody is logged on (Part 2, 5.3).
   - **Each listening port:** whether it is free or already in use, and by which program.
   - **Clock:** the computer's time (UTC) and whether the Windows Time service is running. The peer's clock difference is shown once a link is up (REL-010).
   - **Operating system:** name, version, build, service pack and update revision.
   Each finding is "ok", "warning" or "problem". The command ends with 1 when there is a problem.
2. **Firewall rule** (CFG-005).
   - `spancom check firewall` shows the exact inbound rule each listening link needs, as the `netsh` command an administrator would type, and says whether it is in place.
   - `spancom service firewall` applies it through the Windows Firewall interface, which needs administrator rights.
   - Dialing links need no inbound rule (NET-003).
3. **Pairing wizard** (CFG-004). The Pairing tab of the tool becomes a guided sequence.
   - **Export side:**
     1. pre-flight summary;
     2. address, port and validity;
     3. firewall rule shown, with "Apply";
     4. save the file;
     5. this node's fingerprint, to read out to the other side.
   - **Import side:**
     1. open the file;
     2. the peer's name, address and fingerprint are shown for confirmation; an expired file is named as such;
     3. import;
     4. "Test link" waits for the link to come up and reports the state and last error.

   Every step is a command and shows it, as in WP-4.2.

Decisions: ADR-0034 (*provisional*).

## Tests (written first)

- `preflight.*`:
  - the proxy/stub check, against a registered interface and an unregistered one;
  - DCOM permissions, using a test registration of the test server with launch rights for SYSTEM and Administrators only: the service account `NetworkService` is reported without access, with the remedy, and `SYSTEM` is reported with access;
  - "interactive user" detection;
  - a port held by the test: reported "in use" with the program's name;
  - the clock and OS rows are present.
- `cli.preflight_and_firewall`:
  - `check preflight` returns its exit codes;
  - `check firewall` prints the netsh rule with the port and program.
- `cfgtool.wizard_steps`: the commands of the wizard steps, and the peer details read from a pairing file before import.
- **Manual, administrator** (`tests\service\run-as-service.cmd`), `manual.tc502_firewall_apply`: apply, then read the rule back through the firewall interface (port and program), then remove it.
- **Owner, lab:** TC-501 on two machines, timed.

## Sub-tasks

1. Brief, ADR-0034, progress.
2. Tests, with empty pre-flight and firewall functions (the tests fail).
3. Pre-flight library and `check preflight`.
4. Firewall rule: `check firewall`, `service firewall`.
5. Wizard in the tool.
6. Full run, results, merge; owner items TC-501 and TC-502.

## Result

**12 December 2026: acceptance met on the build laptop for TC-502 (code) and TC-503.** TC-501 (timed pairing on two machines) and the administrator run of TC-502 are owner items.

Before the implementation the new tests failed: `0% tests passed, 7 tests failed out of 7`.

**What the pre-flight check found on the build laptop:**
- every OPC proxy/stub is registered in both views;
- an exposed server that is not installed is a problem, with its remedy;
- the first run showed a defect of the check itself, now fixed: `IConnectionPointContainer` is registered by Windows as a bare file name (`combase.dll`), and the check looked for it in the current folder instead of the system folder.

**Test changes (disclosed):**
- `cli.later_packages_answer_code_3` no longer lists `check preflight`, as ADR-0033 point 3 provides;
- `cli.preflight_and_firewall` now starts Windows sockets: without them its free-port helper returned 0, so the check used the default port 4855.

**Full run, reported as it happened:**
1. `build.cmd full`:
   ```
   ===== modern-com32: configure, build, test
   100% tests passed, 0 tests failed out of 7
   ===== legacy: configure, build, test
   99% tests passed, 2 tests failed out of 325
     294 - connector.tc212_audit_failure_refuses_writes (Failed)   first open of the test server
     309 - facade.tc407_hung_server (SEGFAULT)                     first open of the test server
   BUILD OR TEST FAILED
   ```
2. Remaining steps by hand, with the same commands:
   ```
   ===== legacy: test re-run without rebuilding
   99% tests passed, 2 tests failed out of 325      (the same two)
   ===== modern: configure, build, test
   99% tests passed, 1 tests failed out of 325      (connector.tc212..., first open)
   ===== modern-asan: configure, build, test
   99% tests passed, 1 tests failed out of 325      (connector.tc212..., first open)
   ```
3. Then `ctest -R "^connector\."` alone: `89% tests passed, 2 tests failed out of 18`.
   - The failures were now `connector.queued_write_dropped_on_link_loss` (23.5 s) and `connector.tc209_read_only_exposure` (13.2 s), each on its first open of the test server.
   - TC-212 passed in 0.53 s.

   **Every failure is the first open of the test server timing out.** The delay hits whichever test happens to start the server, and it has grown since the investigation (`docs/reviews/FIX-test-server-start-delay.md`). No WP-4.3 code is in that path, and no test was changed.
4. The first analysis build found C6031 (an ignored `StringFromGUID2` result) and C28020 (the listener-table size call), both in the new pre-flight code, and both are fixed. After the fix:
   - all three analysis builds are clean;
   - the WP-4.3, command-line and tool tests pass in both builds: `100% tests passed, 0 tests failed out of 23`.

**Consequence:** until the owner decides (a) or (b) in "Owner actions open", the full run on this laptop cannot give a clean result. The continuous run stops after this merge.
