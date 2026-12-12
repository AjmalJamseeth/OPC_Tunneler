# WP-4.9 — Test client in the command line

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-12 (command line). **Requirement:** DGN-006; Part 2, 7.2 (`test servers|browse|read|subscribe|write`).
- **Branch:** `wp/4.9-test-client`. **Depends on:** WP-2.5, WP-4.1.
- **Acceptance (Part 3, 3.5):** "Lists, browses, reads and subscribes against both simulation servers." As in WP-2.1, the project's own test simulation server stands in for the two third-party simulation servers of WP-0.4 until the owner names them (safety rule: no device gateway is ever used). "Both" is covered here by the test server and its 32-bit in-process variant (WP-2.10); the run is repeated with third-party servers once named.

## What changes, in plain words

So that no third-party OPC client is needed on site (Part 1, F-D05), `spancom` gets a small OPC client. It talks to any OPC DA server on this computer: a real one, or one of the tunnel's local servers (a remote), which is how an engineer checks the whole path.

- `spancom test servers` — exists (WP-2.7).
- `spancom test browse --server <progid> [--branch <a.b>] [--flat]` — the branches and items at the root, inside a branch, or the whole flat list.
- `spancom test read --server <progid> --items <id>[,<id>...] [--cache]` — one read (from the device unless `--cache`): value, data type, quality and timestamp per item.
- `spancom test subscribe --server <progid> --items <id>[,...] [--rate <ms>] [--seconds <n>]` — a subscription (default 1000 ms, 10 s), printing every change with its value, quality and time, then the number of changes. The lines appear when the time is up, because the command line prints its output at the end.
- `spancom test write --server <progid> --item <id> --value <v> [--type i4|r8|bool|string] --enable-write` — one write. **Without `--enable-write` nothing is written** and the command ends with the usage code (DGN-006: "when explicitly enabled"; Part 2's rule that writes are never casual). The type defaults to the item's canonical type.

A 32-bit in-process server is reached from the 64-bit program through the 32-bit helper of WP-2.10, as the service does.

Decision: ADR-0041 (*provisional*): the option names, `--enable-write`, and that the client is local only (no remote DCOM: across computers the tunnel is the way).

## Tests (written first)

- `cli.test_browse`: against the test server: the root's branches include `Static`; `--branch Static` lists `Int4`; `--flat` lists `Static.Int4`; an unknown server is reported.
- `cli.test_read`: `Static.Int4` reads 1234 with good quality; an unknown item gives its error per item.
- `cli.test_subscribe`: `Ramp.Int4` (changes every 100 ms) at 100 ms for 2 s: at least 5 changes, values rising.
- `cli.test_write`: without `--enable-write`, code 2 and nothing written; with it, the write succeeds and a later read gives the new value (`Shared.Int4`, the test server's one item kept for the whole process).
- `cli.test_inproc32`: browse and read the 32-bit in-process test server (directly in the 32-bit build, through the helper in the modern build).

## Sub-tasks

1. Brief, ADR-0041, progress.
2. Tests (they fail: the commands answer "later").
3. The client (connect, browse, read, subscribe, write); the commands.
4. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build; the commands still answer "later"): the five new tests fail (`cli.test_browse`, `_read`, `_subscribe`, `_write`, `_inproc32`). `cli.later_packages_answer_code_3` no longer lists the four `test` commands. The service tests get the paths of the 32-bit test server and helper, as the connector tests have; the client reads the helper's path from `SPANCOM_COM32_HELPER` when set (tests), otherwise next to the program (ADR-0041 addendum below).
- **Correction of a new test before it ever passed:** `cli.test_write` read back `Writable.Int4` from a second connection; the test server keeps that item per connection, so the read gave 0. It now uses `Shared.Int4`, the item the test server keeps for the whole process (documented at the top of `tests/opcsim/opcsim.cpp`). The written and expected value is unchanged (77).
- **Sub-task 3, the client** (`src/cli/cli_test.cpp`): command-line and tool tests `100% tests passed, 0 tests failed out of 27`. Output:
  ```
  Static.Int4 = 1234  VT_I4  good  2026-12-12 10:01:47.488 UTC      (32-bit in-process server, through the helper)
  18 change(s) in 2 s                                                (Ramp.Int4 at 100 ms)
  written: Shared.Int4 = 77 (VT_I4)
  Shared.Int4 = 77  VT_I4  good  2026-12-12 10:01:47.896 UTC
  ```
- **Sub-task 4, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 364
  modern:        100% tests passed, 0 tests failed out of 364
  modern-asan:   100% tests passed, 0 tests failed out of 364
  legacy-analyze: test_cli.cpp(678): warning C6031: Return value ignored: 'CoCreateInstance'
  ```
  The new test now checks that result; then the modern analysis named the item-results loop of the client (`C6001`, the server fills every entry), suppressed as the facade does for the same pattern. Afterwards: all three analysis builds clean; command-line tests `100% tests passed, 0 tests failed out of 21` in legacy, modern and AddressSanitizer.

## Result

Done. DGN-006 holds: lists, browses, reads and subscribes (and, enabled, writes) against the test simulation server and its 32-bit in-process variant. To be repeated with third-party simulation servers once the owner names them. Decision ADR-0041 (*provisional*).
