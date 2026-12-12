# WP-4.7 — DCOM-hardening checker

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-11 (diagnostics). **Requirement:** DGN-004; Part 2, 7.2 (`check dcom`).
- **Branch:** `wp/4.7-dcom-checker`. **Depends on:** WP-4.1.
- **Acceptance (Part 3, 4.5):** **TC-505**: a machine with the hardening events present, and one without: the checker explains the failure on the first and reports nothing wrong on the second (DGN-004; Microsoft KB5004442).
- **Source:** `tests/citations/kb5004442-dcom-hardening.md` (read 12 December 2026). The event source name is **[confirm]** there.

## What changes, in plain words

Since the Windows updates of 2022 and 2023, Windows refuses DCOM connections whose authentication level is below "packet integrity". Old OPC clients on older computers, or ones that set a low level themselves, then fail with "access denied", and Windows writes events 10036 (on the server computer) or 10037 / 10038 (on the client computer) into the System log. This is the most common reason classic OPC stopped working across computers, and the tunnel exists to avoid it.

`spancom check dcom [--days N]` (and a button on the tool's Diagnostics tab) reads the System log of the last N days (7 by default) and the hardening setting in the registry, and reports in plain words:
- **10036 found** (problem): "This computer refused DCOM activations from other computers because they asked for too low an authentication level", with how many, the newest time, and the users and client addresses named in the events. Remedy: bring the client computers up to the November 2022 updates or later, or ask the client's vendor to use packet integrity, or connect them through the tunnel, so that DCOM stays on one computer.
- **10037 or 10038 found** (problem): "An application on this computer was refused by a DCOM server because it asked for too low an authentication level", with how many and the newest time. Remedy as above, from the client's side.
- **None found** (ok): "No DCOM hardening refusals in the System log in the last N days". On Server 2008, 2008 R2 and 2012, which do not write these events, the check says so (warning) instead of claiming there are none.
- **The registry value** `RequireIntegrityActivationAuthenticationLevel`: absent or 1, ok ("hardening on, as Windows intends"); 0, a warning: "set to off; since the March 2023 updates this no longer switches hardening off, and it weakens older systems".

The command ends with 1 when there is a problem, like `check preflight`.

Decision: ADR-0039 (*provisional*): which events, how many days, the wording of the remedies, and that no event is ever written or changed by the checker (it only reads).

## Tests (written first)

- `dcom.analyse_server_events`: synthetic records 10036 (two users, two addresses) give one problem naming both, with the count and the newest time.
- `dcom.analyse_client_events`: 10037 and 10038 give one problem on the client side.
- `dcom.analyse_none`: no records on a system that writes them: ok, nothing wrong (TC-505, second machine); on a system that does not write them: a warning saying the log cannot tell.
- `dcom.registry_setting`: absent, 1 and 0 give ok, ok and warning.
- `dcom.read_system_log`: reading this computer's System log for the last 7 days succeeds and returns only records with the three IDs.
- `cli.check_dcom`: the command runs and prints the findings; its exit code matches the findings.
- **Owner, lab (TC-505):** on a machine where an old client was refused (events present), `spancom check dcom` explains it; on a clean machine it reports nothing wrong. Confirms the event source name.

## Sub-tasks

1. Brief, ADR-0039, citation, progress.
2. Tests with empty functions (they fail).
3. Reading the System log and the registry; the analysis.
4. `check dcom`; the tool's button.
5. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `0% tests passed, 6 tests failed out of 6`. `cli.later_packages_answer_code_3` no longer lists `check dcom`. The order of the insertion strings of event 10036 (domain, user, SID, address) is assumed from the article's description of what the event contains; **[confirm]** in the lab.
- **Sub-tasks 3 and 4, checker, command and tool button** (committed together): DCOM, command-line and tool tests `100% tests passed, 0 tests failed out of 26`. On the build laptop (Windows 11, no refusals): `[ok] System log: No DCOM hardening refusals in the System log in the last 7 days` and `[ok] RequireIntegrityActivationAuthenticationLevel: not set: hardening on, as Windows intends` — the "machine without" half of TC-505. With synthetic records of a refused client:
  ```
  [problem] Activations refused here (server side): This computer refused 3 DCOM activation(s) in the last 7 days
  because the client asked for too low an authentication level (event 10036); newest 2026-12-11 10:00 UTC;
  from PLANT\opcuser at 10.1.2.3, PLANT\scada at 10.1.2.4 | remedy: Bring the client computers named here up to
  the Windows updates of November 2022 or later, or have the OPC client use the authentication level "packet
  integrity"; or connect those clients through the tunnel, so that DCOM stays on one computer (Microsoft KB5004442).
  ```
- **Sub-task 5, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 355
  modern:        100% tests passed, 0 tests failed out of 355
  modern-asan:   100% tests passed, 0 tests failed out of 355
  ALL STEPS PASSED (full)
  ```

## Result

Done, with TC-505 half open: the "machine without events" case passes on the build laptop; the "machine with events" case is the owner's lab run, which also confirms the event source name and the order of the names in event 10036. Decision ADR-0039 (*provisional*).
