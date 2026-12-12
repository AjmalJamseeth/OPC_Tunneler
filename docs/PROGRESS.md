# Progress — SpanCOM OPC Tunneler

## Current position

**12 December 2026: WP-4.4 (changes applied while running) finished and merged. Next: WP-4.5 (status items) on branch `wp/4.5-status-items`.**

- **Now:** WP-4.5, sub-task 1 (brief).
- **Next action:** WP-4.5 brief, tests first, then the status items (DGN-001, TC-504).
- **WP-4.4 in plain words:** an exposure added to the configuration can be opened by clients about one second after the file is saved, without a restart; clients on other exposures are not touched. A removed exposure, or one whose read-only flag or item rules change, ends its open sessions with an OPC shutdown request ("The tunnel's configuration for this server changed"); clients reconnect under the new rules. A broken file is refused and the service runs on. Links, remotes, node name, role and service account wait for a restart, and the tool shows "Restart needed". Decision ADR-0036 (*provisional*; see "Owner actions open"). Full run: 337/337 in legacy, modern and AddressSanitizer, com32 7/7, analysis clean after one fix in a test helper.
- **Done today:** the tests now allow the test server's first start 30 seconds (ADR-0035, your option (b)). Full run on the fix branch: modern-com32 7/7, legacy 325/325, modern 325/325, all three analysis builds clean. AddressSanitizer 322/325: `codec.r07_value_memory_budget` (time-out at 120 s), `peer.fuzz_frames_over_tls` (34 connections, at least 50 required) and `facade.tc307_50000_items_two_sessions` (the 25 000-item read slower than the 30 s call limit). These are speed limits under AddressSanitizer, which makes the program several times slower; none of them touches the changed test code. Run again on their own straight after: `100% tests passed, 0 tests failed out of 3`. The previously failing first opens (TC-209, TC-212, TC-407, the queued-write test) passed in every build.
- **Finished:**
  - Phase 0 desk work; WP-1.1 to WP-1.9; WP-2.11; WP-2.1 to WP-2.5; WP-2.7; WP-2.8; WP-2.9; WP-2.12; WP-2.13; WP-2.10; WP-3.1; WP-3.2; WP-3.3; WP-4.1; WP-4.2; WP-4.3; the allow-list fix; the test-server start fix; WP-4.4.
- **Last full run (WP-4.4 merge):** modern-com32 7/7; legacy, modern and AddressSanitizer 337/337; analysis clean. Details in `docs/wp/WP-4.4.md`.
- **Weekend runs for you:**
  - the service-mode run (WP-2.11);
  - the facade administrator run (WP-2.2);
  - the discovery comparison (WP-2.7);
  - the legacy lab run;
  - the 24-hour fuzz run;
  - the COM security check of review M-09 (see "Owner actions open").

## Gate status

| Gate | Condition | State |
|---|---|---|
| G-0 | WP-0.2, 0.5, 0.6 decided | Partly: licence and legacy minimum decided (ADR-0009); lab run open. Phase 1 allowed by owner exception |
| G-1 | Protocol suite, 24 h fuzz, review 1.9 | Open, waiting only for the owner: protocol suite clean (216/216 in all builds), review 1.9 closed (WP-1.9). Missing: the 24-hour fuzz run (TC-114) and, under ADR-0009, the legacy lab runs |
| G-2 | First client read through the tunnel on oldest and newest systems | Open |
| G-3 | Equality run TC-315, review 2.13 | **Passed** 10 Dec 2026: TC-315 one hour, 0 differences; review 2.13 closed or recorded (M-09 waits for an owner lab check) |
| G-4 | Matrix, performance, soak → R1 | Open |

## Owner actions open

- **Live configuration changes, ADR-0036 (not urgent; 5 minutes).** When an exposure's read-only flag or item rules change while clients are connected, their sessions on it are ended with an OPC shutdown request and they reconnect under the new rules. Reply "accept ADR-0036", or say if running sessions should keep the old rules until the client disconnects.
- **Pairing wizard on two machines, TC-501 (with the lab runs; about 15 minutes; time yourself).** On two machines with the WP-4.2 copies of `spancom.exe` and `spancom-cfg.exe`, follow Part 2, 7.3 using only the tool's Pairing tab:
  - on the server machine: Pre-flight check, export, Show and Apply firewall rule;
  - on the client machine: Read the file, compare the fingerprint, Import, start the service, Test link.

  Note the minutes from the start to "The link is up". TC-501 passes under 15 minutes. Tell the next session the time and anything that was unclear.
- **Firewall rule, TC-502 (with the service-mode run).** It is now part of `tests\service\run-as-service.cmd` (administrator): the rule is applied, read back (port and program) and removed. `RESULT: PASS` covers it.
- **Configuration tool on the oldest and newest systems, WP-4.2 (with the lab runs; about 5 minutes per machine).** Copy `build\legacy\src\cfgtool\Release\spancom-cfg.exe` and `build\legacy\src\service\Release\spancom.exe` to the Server 2008 SP2 machine, and the `build\modern` pair to a modern machine. On each:
  1. In a command prompt, run `spancom-cfg --self-test --data C:\SpanComTest`, then `echo %errorlevel%`. It must show `0`.
  2. Run `spancom-cfg --data C:\SpanComTest` and look at each tab. Press "status" on "Role and service" and check that the "Equivalent command" box shows the command.
  3. Tell the next session what you saw, or send a screenshot of any tab that looks wrong.
- **Phase 0 lab run on the legacy systems — WP-0.2 and WP-0.5 together (needed to pass gate G-0; about 30 minutes in total).**
  1. On the build laptop, in `D:\Dev\OPC_Tunneler`: run `build.cmd`, then `tests\lab\wp-0.2\make-kit.cmd`. The kit appears in `dist\wp02-lab-kit`.
  2. Copy that folder to each test machine (Server 2008 SP2, 2008 R2, 2012, 2012 R2; XP SP3 / 2003 SP2 too if you have them — they are expected to fail) and to one modern machine.
  3. On each machine, follow `README.md` in the kit: open a command prompt **as administrator** and run `run-trial.cmd` (step 1; it also installs and removes a temporary test service), and between the oldest and the newest machine run the two-machine test (step 2). Also run `run-trial.cmd` once as administrator on the build laptop.
  4. Put the `report-*.txt` and `two-machine-*.txt` files into `tests\lab\wp-0.2\results\` (or paste them to the next session).
- **Agree the legacy minimum (after the lab run).** Proposal in ADR-0006: Vista SP2 / Server 2008 SP2 and later; XP / 2003 left out of R1 unless a real site needs it. Reply "agree" or say what you want instead.
- **WP-0.6 licence decision (needed to pass gate G-0; read `docs/legal/WP-0.6-licence-note.md`, about 15 minutes).** The OPC Foundation page now says the Core Components (proxy/stub) package is under an MIT licence, but the older Redistributables Agreement v1.3 (with an indemnity clause) is still published and the page does not say which applies. Please: (1) log in or create a free account at opcfoundation.org, download the Classic Core Components package and check which licence file is inside and whether OPC interface definition files (IDL / .h) are included — tell the next session; (2) decide: *require* the components on each computer (recommended for now; the pre-flight check will report if missing) or *carry* them in our installer; (3) confirm the Apache-2.0 option for Mbed TLS (ADR-0005).
- **OWNER REPLY, 8 December 2026 08:21: done** (9 December 2026). Mbed TLS Apache-2.0 recorded in ADR-0005; port 4855 decided in ADR-0011; empty allow-list now admits nobody (fix package `fix/allow-list-empty-admits-nobody`, ADR-0011 addendum). Lab: Windows Server 2012 VM at the weekend.
- **OPC DA specifications — status 8 December 2026 (checked by the SCADA session):**
  - **DA 2.05a: in place** — `D:\Dev\OPC_Specs\OPC-DA specifications 2.05A.pdf`, the OPC Data Access Custom Interface Specification 2.05A of 28 June 2002, 194 pages (encrypted against copying; opens without a password). It holds the interfaces of server, group and item, the sync / async I/O 1 and 2 and the data callback, browsing (IOPCBrowseServerAddressSpace), item properties with Appendix D, the error codes, the data conversion rules (4.2.13) and the IDL (from page 180). **Enough for WP-2.1 and the DA 2.05a parts of the following packages.**
  - Not in it: IOPCServerList (OPC Common definitions: finding servers on a computer; OPCEnum is installed with the Core Components) and everything of DA 3.0 (IOPCBrowse, IOPCItemIO, IOPCSyncIO2 / IOPCAsyncIO3, deadband and sampling management). **DA 3.0: the owner is trying to obtain the 3.0 specification**; the DA 3.0 parts wait for it.
  - **Simulation server:** none of the common free simulators is registered on this laptop. DA servers found: Industrial Gateway OPC Server 7.615 (DA 2 + 3; has a Simulator driver), National Instruments Variable Engine OPC Server (DA 2 + 3), and gateways to real devices (PCM600 SPA / LON / IEC 61850 instances, RSLinx) — **never use the gateways to real devices as test partners.** Recommendation: a Simulator channel in the Industrial Gateway Server (owner configures it), or a free simulator installed by the owner.
- **Third-party test server (not urgent; 2 minutes).** "National Instruments.OPCDemo" is registered on the laptop and looks like a demonstration server. Reply "OPCDemo is safe to test against" (or name another simulator) and the WP-2.1 acceptance is repeated with it. Under your rule, no device gateway is ever used.
- **OPC DA 3.0 specification and third-party simulation servers (not urgent).**
  - Put the DA 3.0 specification next to the 2.05a one in `D:\Dev\OPC_Specs` when you have borrowed it. WP-2.6 is parked until then (owner, 9 December 2026).
  - Install one or two third-party OPC DA simulation servers when convenient. WP-2.1 uses its own test server for now; the acceptance is repeated with third-party servers once they are installed.
- **Service-mode run, WP-2.11 (weekend; about 5 minutes; needs administrator rights).**
  1. Run `build.cmd` and check that it ends with `ALL STEPS PASSED`.
  2. Open a command prompt with "Run as administrator", go to `D:\Dev\OPC_Tunneler`, and run `tests\service\run-as-service.cmd`.
  3. It installs a test service named SpanComTest, starts it, links to it, checks the Windows recovery actions, and removes it; then it does the same with the new commands `spancom service install|start|status|stop|remove` (WP-4.1). `RESULT: PASS` at the end means the acceptance test of WP-2.11 passed in service mode. Paste the output to the next session.
- **Facade administrator run, WP-2.2 (weekend; about 3 minutes; needs administrator rights).**
  1. In a command prompt opened with "Run as administrator", in `D:\Dev\OPC_Tunneler`, run `tests\facade\run-as-admin.cmd`.
  2. It installs a test service, checks that its OPC server is registered machine-wide (TC-301), stops the service and connects a client, which must make Windows start it (TC-302), removes the registration again, and uninstalls. `RESULT: PASS` at the end; paste the output to the next session.
  3. Optional: while a client-side node runs as a service, check that its OPC server appears in your reference OPC client's server list (the other half of TC-301).
- **Discovery comparison, WP-2.7 (2 minutes, any time).** In a command prompt in `D:\Dev\OPC_Tunneler`, run `build\modern\src\service\Release\spancom.exe servers`, and compare its list with the server list of the OPC client you use for testing on the same computer. They should name the same servers. Any 64-bit server appears in our list marked "64-bit"; a 32-bit client may not show it. Tell the next session about any difference.
- **TC-108 intermittent (for information).** The reconnect-timing test failed twice in 4 full runs on the build laptop during a working day (a few hundred milliseconds late), and passed in every run alone. Nothing changed in the link. Proposal: leave the test as specified and watch it on the lab machines.
- **24-hour fuzz run (TC-114; needed for gate G-1; start it when the laptop can run for a day untouched).**
  1. Run `build.cmd full` and check that it ends with `ALL STEPS PASSED (full)`.
  2. In a command prompt in `D:\Dev\OPC_Tunneler`, run `tests\fuzz\run-24h.cmd`. It runs for 24 hours.
  3. The report appears in `tests\fuzz\results\fuzz-24h-<computer>-<date>.txt`. Commit it, or paste its last lines to the next session.
  `RESULT: PASS` at the end means TC-114 passed. Any `FINDING` line comes with a saved input file: keep it for the next session.
- **OWNER REPLY, 10 December 2026: "continue phase 3"** — recorded in ADR-0027. Phase 3 goes ahead before the lab runs; gates G-1 and G-2 stay open until they pass.
- **COM security check, review M-09 (weekend, with the service-mode run; about 10 minutes; administrator).** The reviewer suspects that the facade's "local clients only" permission is not enforced by Windows unless the service sets it for itself. The fix could refuse callbacks from older OPC servers that call back without authentication, so it must be checked on a real machine first. The next session will prepare a script for this check; until then nothing changes.
- **Item rule syntax (not urgent; read `docs/adr/ADR-0028-item-rule-patterns.md`, 5 minutes).** How allow and deny patterns for browse, read and write are written: `*` and `?` as wildcards, `!` in front for a deny pattern, upper and lower case treated alike. Confirm, or say how your site writes such rules.
- **Decisions from review 2.13 (not urgent; read the files).**
  - `docs/adr/ADR-0025-queued-write-time-limit.md`: a write that waited more than a third of the call time-out (10 s by default) on the plant side is refused instead of carried out late. Confirm, or name another limit.
  - No shutdown notice reaches OPC clients when the tunnel service itself stops; they see a communication error (review O-04). Say if your clients need a notice.
- **OPC compliance tool, TC-314 (not urgent; your decision).** The OPC Foundation compliance test tool needs a membership and a licence. It is not on this laptop. If you have it, or can get it, install it and tell the next session; the conformance run is then added. Until then, TC-314 is recorded as not run.
- **Small decisions (not urgent; about 10 minutes; read the three files).**
  - `docs/adr/ADR-0015-enrolment-grace-after-expiry.md`: after a pairing token expires, unknown certificates can still reach the enrolment step for 24 hours, so that a late importer is told "expired". Choose (a) keep 24 hours, (b) 1 hour (recommended), or (c) close at expiry.
  - `docs/adr/ADR-0017-merge-rule-reading.md`: confirm that a newer value may replace a waiting one at once (recommended), rather than only after the group's update period.
  - `docs/adr/ADR-0019-default-service-account.md`: confirm LocalSystem as the default service account (recommended), or name another.
  - `docs/adr/ADR-0021-quality-on-server-failure.md`: confirm "bad, communication failure" (0x18) as the quality shown while a real OPC server is hung or down (recommended), or name the sub-status your systems expect.
  - `docs/adr/ADR-0022-server-state-on-link-loss.md`: confirm "suspended" as the server state the facade reports while the link is down (recommended), or name the state your clients handle best.
  - `docs/adr/ADR-0023-public-groups-absent.md`: confirm that public groups are simply absent (the interfaces are not offered; recommended), or ask for interfaces that answer "not implemented" to every call.
  - `docs/adr/ADR-0024-item-attributes-message.md`: for information. One protocol message added for the item enumerator, so that engineering units come from the real server.
  - `docs/adr/ADR-0016-shared-io-and-timer-threads.md`: for information only. The links share threads instead of one thread per link; nothing visible changes.
- **OWNER REPLY, 12 December 2026: "Continue phase 4"** — recorded in ADR-0032. Phase 4 goes ahead before the lab runs; gates G-1 and G-2 stay open until they pass.
- **Store-and-forward: changes in the detection window (for information; a later decision).** When the cable is cut, the plant side notices only after the keep-alive detection time (about 1.6 s in the test). Data changes it sent in that time are lost; the buffer keeps everything after it. The test showed exactly one gap of 100 values. Closing this needs the client side to acknowledge received data: a protocol addition, which a later work package can take up (ADR-0031). Say if it is needed for R1.
- **Store-and-forward, 5-minute run (TC-409, any time; about 6 minutes).** In a command prompt in `D:\Dev\OPC_Tunneler`, after `build.cmd`, run `tests\facade\run-buffer-5min.cmd`, and paste the line starting "TC-409".
- **Audit with two Windows accounts, TC-211 (weekend; about 10 minutes; administrator).** The automated test proves the records carry the account each write brings, and that the facade reads the real caller's account. A run with two real Windows users needs a second local user. When convenient: create a local user, run your OPC test client once as yourself and once as that user (Run as different user), write a value each time through the tunnel, and look at `data\audit.log` on the server-side node: each write must show the right account. A later session will prepare a script for this.
- **Slow start of the test OPC server: done** (owner reply 12 December 2026, option (b); ADR-0035). The Kaspersky exclusion for `D:\Dev\` was already in place and did not cure the delay.
- **TC-110 "exactly once" (decision needed; not blocking Phase 1; about 10 minutes; read `docs/adr/ADR-0014-tc110-interrupted-writes.md`).**
  - The problem: TC-110 asks that the real server's count of executed writes equal the count reported as done, even with 50 link cuts. No design can promise that. When the link breaks after the plant-side node has executed a write but before the answer is back, the operator's side cannot know whether the write happened.
  - What the tunnel guarantees instead (NFR-003):
    - nothing is executed twice;
    - nothing is reported done that was not done;
    - a write that was never sent fails with "link down";
    - a write that was sent but not answered fails with "interrupted", meaning it may have been executed.
  - Writes are still never queued (REL-004).
  - Reply "accept ADR-0014" or say what you want instead.
- **Compression library (optional).** ADR-0013: the tunnel uses its own small compressor, so no new licence is needed. If you accept LZ4 (BSD-2-Clause), it can replace the compressor later without breaking older nodes.
- **Code-signing certificate (not urgent; before the installer, WP-5.2).** ADR-0007. A purchase, so your decision.

- **GitHub command-line login (5 minutes, optional but useful).** On the build laptop run `gh auth login` once (GitHub.com, HTTPS, log in with a browser). Without it, sessions cannot open pull requests or read CI results, so they merge work packages directly into `main` after the full local test run. Nothing else is blocked.
- **Check the first CI run.** On GitHub, open the repository, tab "Actions", workflow "build", the run for the WP-0.1 merge. Green means both builds passed on a clean GitHub machine. If the legacy step fails with a message about the v141 tool-set, tell the next session (ADR-0004, "Open").
- **Executable names (no action unless you object).** The programs are now called `spancom.exe`, `spancom-cfg.exe`, `spancom-com32.exe` (ADR-0003). Say if you want other names before the installer is built.

- Test lab virtual machines (WP-0.4; VMware Player is on the build laptop, if that is what you use): Server 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP SP3 / Server 2003 SP2 for the stretch trial), a simulation OPC server, at least three OPC clients (WP-0.4, VR-5, VR-6).
- OPC Foundation specifications DA 2.05a and 3.0 to hand before WP-2.2 (VR-1).

## Work package log

| WP | State | Date | Note |
|---|---|---|---|
| 4.4 | Done | 12 Dec 2026 | Changes applied while running (CFG-007): the host reloads config.json when it changes; exposures and logging level apply at once; sessions of a removed or changed exposure end with a shutdown request (ADR-0036); other settings wait for a restart, shown as `restart_needed`. Full run 337/337 in all three builds |
| fix | Done | 12 Dec 2026 | Test-server start wait raised to 30 s for the first open (ADR-0035, owner option (b)); no expected result changed. Full run: legacy and modern 325/325, com32 7/7, analysis clean; AddressSanitizer 322/325 on speed limits, the three passing when run again alone |
| 3.3 | Done (5-minute run open) | 11 Dec 2026 | Store-and-forward (REL-006): a buffered exposure keeps its plant-side session through a link break (parked), its data changes in a memory-and-file buffer (drop oldest, counted and audited), delivered in order with original timestamps when the facade rebuilds the session, then live data. TC-409 (30 s cut, one gap: the detection window, ADR-0031) and TC-410 pass. Full run 299/299 in all three builds |
| 3.2 | Done (two-account lab run open) | 11 Dec 2026 | Audit log on the server-side node (SEC-008): one record per written item with peer, calling Windows account, server, item, value and result; a write is refused when the log cannot be written (TC-212); link and pairing events. The account travels in WRITE and ASYNC_WRITE (ADR-0030). TC-211, TC-212 pass. Full run 293/293 in all three builds |
| 3.1 | Done | 11 Dec 2026 | Exposure list, read-only exposures and item rules on the server-side node (SEC-005 to SEC-007): TC-208 to TC-210 pass; browse filtering; order of checks. ADR-0028 (pattern syntax) and ADR-0029 (refusals of asynchronous writes in the completion), provisional. Full run 287/287 in all three builds |
| 2.10 | Done | 10 Dec 2026 | 32-bit helper `spancom-com32.exe` for 32-bit in-process servers in the modern build (TUN-007); third preset modern-com32 (ADR-0026). Found and fixed: the connector's stop did not wait for sessions stopping after a link loss; the initial callback after a late Advise was lost through the tunnel (DA 4.5.6.3), which explains the intermittent TC-407 failures. Full run 278/278 in all three builds |
| 2.13 | Done | 10 Dec 2026 | Independent review of COM, threading and lifetime: 3 critical, 11 major, 10 minor, 6 notes. Closed: queued writes never carried out late (ADR-0025), refused sends kept and resent, handles bound to the session generation, rebuild retries, exactly-once completions, exception guards, bounded callback queue, and more; M-09 waits for an owner lab check. TC-315 one hour: 0 differences. Full run 275/275 in all three builds |
| 2.12 | Done (TC-314 open: tool) | 10 Dec 2026 | Conformance for DA 2.05a. Public groups are absent (TC-313, ADR-0023). Group and item enumerators added (item attributes come from the real server, ADR-0024), plus CloneGroup and the connection-point enumerators. TC-315: the short version gives 0 differences in every run; the one-hour run now retries server start-up, logged (test change disclosed in the brief). Full run 266/266 in all three builds |
| 2.8 | Done | 9 Dec 2026 | Link loss: bad quality once (TC-401), sessions kept and status "suspended" (TC-402, ADR-0022), writes refused at once (TC-403), automatic rebuild with no client call (TC-404), 50 000 items rebuilt well under 30 s on the bench (TC-405), clock difference shown, timestamps unchanged (TC-406). Full run 262/262 in all three builds |
| 2.9 | Done | 9 Dec 2026 | Real-server supervision: stable handles and session record in the connector; hang guard (suspect state), status poll, bad quality (ADR-0021), automatic reconnect and rebuild. TC-407 and TC-408 pass. Full run 259/259 in all three builds |
| 2.7 | Done (owner comparison open) | 9 Dec 2026 | Discovery of installed DA servers from the category registrations in both registry views (TUN-005); LIST_SERVERS over the link with the exposed flag; `spancom servers`. Full run 257/257 in all three builds |
| 2.5 | Done | 9 Dec 2026 | Browse and item properties through the tunnel: TC-310, 83 lines identical to a direct connection, vendor property included; browsing offered only when the real server has it. Found and fixed a late COM release in the connector (crash). Full run 256/256 in all three builds |
| 2.4 | Done | 9 Dec 2026 | Facade asynchronous read, write, refresh, cancel; callbacks on the client's own thread. TC-308: one completion per call, transaction IDs preserved; TC-309: 10 000 updates in order. Full run 254/254 in all three builds |
| 2.3 | Done | 9 Dec 2026 | Facade groups, items, synchronous read and write through the tunnel: TC-303 to TC-306 equal to a direct connection line by line; TC-307 with 50 000 items, no handle confused. Found and fixed: the connector decoded requests on the link thread. Full run 252/252 in all three builds |
| 2.2 | Done (administrator run open) | 9 Dec 2026 | Facade skeleton: registration per DA 5.1/5.2 with local-only permissions; server object with the required interface set (DA 4.2.1, DA-001 confirmed); GetStatus, error texts, shutdown notices through the tunnel; roles in the host. End to end through an alias. Found and fixed a connector session leak. Full run 250/250 in all three builds |
| 2.1 | Done (third-party servers open) | 9 Dec 2026 | DA connector: OPC DA 2.05a definitions transcribed and checked against the Core Components registration (ADR-0020); own test simulation server (per-user, hang on command); session messages with limits and a fuzz target (found and fixed a null-string ambiguity); connector with one COM thread per session. Acceptance over a real link passes. Full run 244/244 in all three builds |
| 2.11 | Done (service-mode run open) | 8 Dec 2026 | Service host, under ADR-0018 ahead of sequence: start-up order, identity created at first start, links from the configuration, status file, console mode, service mode, install with recovery actions (restart 5 s / 30 s / 60 s), watchdog, crash dumps (at most 5, protected folder). 7 tests; the service-mode run needs administrator rights (owner). Full run 225/225 in all three builds |
| 1.9 | Done | 8 Dec 2026 | Independent review by a fresh-context reviewer: 0 critical, 7 major, 7 minor, 2 notes. All closed: 14 fixed with new tests (link liveness, bounded close, ordered link state, stop() from a handler, queue-full handling, value memory budget, handshake table, listener refill, idempotent enrolment, channel checks, authentication back-off, audit hooks, robustness items); notes recorded; ADR-0015 to ADR-0017 provisional. Full run 216/216 in all three builds |
| 1.8 | Done (24-hour run open) | 8 Dec 2026 | Fuzzer with 7 targets, shown to find a planted bug; found and fixed a JSON-writer defect; scripted peer confirms every protocol check on the wire; link-level fuzz over TLS. Short runs pass in all builds. The 24-hour TC-114 run is an owner action. Full run 197/197 in all three builds |
| 1.7 | Done | 8 Dec 2026 | Channels, request table (exactly one completion), credit flow control, merge rule, bounded queues, compression (own compressor, ADR-0013). TC-109, TC-113 pass; TC-110 passes under ADR-0014 (owner to confirm). Full run 173/173 in all three builds |
| 1.6 | Done | 8 Dec 2026 | Pairing: pairing file with one-time token (hash only stored, expiry, single use), authorised-peer list in protected files, ENROL on the link, revoke. TC-203 to TC-206 pass. Full run 161/161 in all three builds |
| 1.5 | Done | 8 Dec 2026 | Link state machine: HELLO exchange with version and capability negotiation, keep-alive with round-trip time, loss detection, reconnection with spread, replacement of a stale connection. TC-105 to TC-108 pass (TC-106: 40 nodes in 4.0 to 6.1 s; TC-107: 0.55 to 0.80 s). Full run 148/148 in all three builds |
| 1.4 | Done | 8 Dec 2026 | Codec: frames with named limit checks, values bit-exact through COM VARIANTs (cited from the Windows SDK headers), link-level messages, tunnel error facility 0x0A5 (ADR-0012), protocol description. TC-111, TC-112 pass. The sanitizer found a dangling reference in the reader (fixed). Full run 135/135 in all three builds |
| 1.3 | Done | 8 Dec 2026 | TLS session on the transport with the fixed policy and fingerprint pinning; node identity (P-256, self-signed); secret files protected by the data-protection service (machine scope) and a protected access list. TC-201, TC-202, TC-207 pass. Repeated runs found and fixed two races in the WP-1.2 code (an operation started as the connection aborted; colliding local port on dial). Full run 118/118 in all three builds |
| 1.2 | Done | 8 Dec 2026 | Transport: completion-port I/O service, connections with bounded send queue, dual-stack listener with allow-list checked before any byte, dialer with name resolution; default port 4855 (ADR-0011). TC-101 (transport part), TC-102, TC-103, TC-104 pass. One test written first was corrected (Windows lists a dual-stack socket twice). Full run 97/97 in all three builds |
| 1.1 | Done | 8 Dec 2026 | Core library: errors, logging base, strict JSON (own code, ADR-0010), configuration model with line/field/reason errors, store with atomic save, backup at start-up, notification. 46 new tests; the kill-during-save test was shown to fail against a deliberately broken save. Full run 72/72 in all three builds |
| Fix | Done | 8 Dec 2026 | TLS library made thread-safe (ADR-0005 addendum): parallel handshakes failed about 1 in 1 000 before; new test `tls.stress_parallel`; full run 26/26 in legacy, modern, ASan; analysis clean |
| 0.3 | Done | 7 Dec 2026 | Templates for briefs and decision records; `docs/README.md` index |
| 0.6 | Note written; owner decision open | 7 Dec 2026 | `docs/legal/WP-0.6-licence-note.md`: findings on the OPC Foundation terms, recommendation "require, do not carry" (provisional) |
| 0.5 | Desk part done; lab run open | 7 Dec 2026 | COM trial: activation, call, callback from a server thread, server exit; 25/25 tests both builds; service mode built, needs administrator run. ADR-0008 provisional |
| 0.2 | Desk part done; lab run open | 7 Dec 2026 | Mbed TLS 4.1.2 vendored; trial program; 21/21 tests in legacy, modern, ASan builds; lab kit ready. ADR-0005, 0006, 0007 provisional |
| 0.1 | Done | 7 Dec 2026 | `build.cmd`: legacy and modern build and test (8/8 each), static analysis clean, AddressSanitizer build 8/8. ADR-0002, 0003, 0004. CI result to be checked by the owner |
