# WP-4.2 — Configuration tool

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-13. **Requirement:** CFG-002; Part 2, 7.1.
- **Branch:** `wp/4.2-config-tool`. **Depends on:** WP-4.1.
- **Acceptance (Part 3, 3.5):**
  - runs on the oldest and newest targets;
  - shows the equivalent command for each action.

## What changes, in plain words

A windowed program, `spancom-cfg.exe` (ADR-0003), for engineers who prefer not to type commands. It has one tab per window of Part 2, 7.1. Every button builds a command of the command line (WP-4.1) and shows it in an "Equivalent command" box, which can be copied into a script. It then runs that same command and shows its answer. So the tool can never do something the command line cannot (CFG-003), and the two cannot drift apart.

## Design

1. **Action layer (`src/cfgtool/actions.*`, no windows):**
   - turns what was entered in a form into a command (a list of words);
   - writes it as text, quoted the way the Windows command prompt reads it;
   - reads the configuration and status file into the rows the Overview shows.

   All of this is tested without a screen.
2. **Windows (`src/cfgtool/ui.*`, plain Win32, no frameworks):**
   - a main window with a tab control;
   - per tab, the fields of Part 2, 7.1 and buttons;
   - at the bottom of every tab: the equivalent command and the answer.

   Only functions present on the oldest target are used: common controls version 5 and no newer window functions.
3. **Tabs:**

   | Tab | Content in this package | Later |
   |---|---|---|
   | Overview | Role, service state, links (state, peer, last error), exposures and remotes; Refresh | Session and item counts with the status items (WP-4.5) |
   | Role and service | Node name, role, log level; service install, start, stop, remove | Account test and firewall rule (WP-4.3) |
   | Pairing | Export (link, address, hours, file) and import (file, link name) | The guided wizard and link test (WP-4.3) |
   | Exposures | List; add (link, ProgID, read-write, buffer); remove; item rules | Discovered servers with pre-flight result (WP-4.3) |
   | Remote servers | List; add (link, server, local ProgID); remove | — |
   | Link settings | Per link: keep-alive, missed, time-out, reconnect, compression, address, port, allow-list; values outside range are refused with the range (by the command) | — |
   | Security | Authorised peers with fingerprints; revoke | Revoke closing the link at once (WP-4.4) |
   | Monitor, Diagnostics, Licence | Name the package that brings them | WP-4.10, WP-4.6 to WP-4.8, WP-5.1 |

4. **Self-test switch** `spancom-cfg --self-test --data <folder>`. It creates every tab without showing the window, fills each from the configuration, and ends with code 0 when all succeeded. This is how the tests, and the lab run on the oldest system, check that the windows build there.

## Tests

- `cfgtool.*` (written first):
  - command text and quoting;
  - every action's command is accepted by the command line and does what the form asked, against a temporary data folder;
  - the overview rows from a sample configuration and status file;
  - the self-test of the real program.
- **Lab (owner, with the open lab runs, ADR-0032 point 4):** start `spancom-cfg.exe` on the oldest system (Server 2008 SP2) and on a modern one; run `--self-test`, then open the tool and look at each tab.

## Sub-tasks

1. Brief, progress.
2. Tests, with an empty action layer and program (the tests fail).
3. Action layer and overview rows.
4. The windows and the self-test.
5. Full run in all builds, results, merge; lab item for the owner.

## Result

**12 December 2026: acceptance met on the build laptop.**
- Every action of the tool shows its equivalent command and runs it through the command line (`cfgtool.*`, 4 tests).
- The tool's windows are built and checked by the self-test.
- The check on the oldest target joins the open lab runs (see "Owner actions open").

Before the implementation the new tests failed: `0% tests passed, 4 tests failed out of 4`.

**Full run, reported as it happened.**
1. `build.cmd full`:
   ```
   ===== modern-com32: configure, build, test
   100% tests passed, 0 tests failed out of 7
   ===== legacy: configure, build, test
   100% tests passed, 0 tests failed out of 318
   ===== modern: configure, build, test
   302/318 Test #302: facade.tc407_hung_server ...***Exception: SegFault  4.17 sec
     FAILED ...test_facade.cpp(1300): open_session(...Hang.Read...)
   99% tests passed, 1 tests failed out of 318
   BUILD OR TEST FAILED - see the output above.
   ```
   This is the recorded TC-407 pattern straight after a fresh build: the first session is not opened. This time the test then also crashes, because it goes on to use the session that was never opened. The test was not changed.
2. The modern tests were then re-run three times without rebuilding:
   - TC-407 passed each time;
   - `connector.tc212_audit_failure_refuses_writes` failed each time: `99% tests passed, 1 tests failed out of 318`.
3. **Investigation of TC-212:**
   - it passes alone (5 of 5) and in a run of tests 270 to 287;
   - its failure is the first OPEN to the test server, which takes longer than the 10 s the test waits;
   - started back to back, the test takes 0.3 to 4.4 s; started 3 s after the previous test, it takes 0.3 s every time (6 of 6);
   - the same slow start appears in other tests (TC-211 once took 7.3 s);
   - it was already there before this package: in the WP-4.1 run TC-212 passed in 9.37 s in the legacy build.

   The WP-4.2 changes touch neither the connector nor the test server. The cause is being looked for in the fix package that follows this one (`fix/test-server-start-delay`). The test was not changed.
4. The remaining steps of `build.cmd full`, run by hand with the same commands:
   ```
   ===== modern-asan: configure, build, test
   100% tests passed, 0 tests failed out of 318
   ===== legacy-analyze / modern-com32-analyze / modern-analyze: static analysis build
   ```
   The first legacy analysis build found two warnings in the new tool, and both are fixed:
   - C6287: two equal notification codes were compared;
   - C28251: missing annotations on `wWinMain`.

   After the fix, all three analysis builds are clean, and `cfgtool.*` and `cli.*` pass in the legacy and modern builds: `100% tests passed, 0 tests failed out of 16` in each.
