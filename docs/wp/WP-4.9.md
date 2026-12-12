# WP-4.9 — Test client in the command line

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-12 (command line). **Requirement:** DGN-006; Part 2, 7.2 (`test servers|browse|read|subscribe|write`).
- **Branch:** `wp/4.9-test-client`. **Depends on:** WP-2.5, WP-4.1.
- **Acceptance (Part 3, 3.5):** "Lists, browses, reads and subscribes against both simulation servers." As in WP-2.1, the project's own test simulation server stands in for the two third-party simulation servers of WP-0.4 until the owner names them (safety rule: no device gateway is ever used). "Both" is covered here by the test server and its 32-bit in-process variant (WP-2.10); the run is repeated with third-party servers once named.

## What changes, in plain words

So that no third-party OPC client is needed on site (Part 1, F-D05), `spancom` gets a small OPC client. It talks to any OPC DA server on this computer: a real one, or one of the tunnel's local servers (a remote), which is how an engineer checks the whole path.

- `spancom test servers` — exists (WP-2.7).
- `spancom test browse --server <progid> [--branch <a.b>] [--flat]` — the branches and items at the root, inside a branch, or the whole flat list.
- `spancom test read --server <progid> --items <id>[,<id>...] [--cache]` — one read (from the device unless `--cache`): value, data type, quality and timestamp per item.
- `spancom test subscribe --server <progid> --items <id>[,...] [--rate <ms>] [--seconds <n>]` — a subscription (default 1000 ms, 10 s), printing each change as it arrives, then the number of changes.
- `spancom test write --server <progid> --item <id> --value <v> [--type i4|r8|bool|string] --enable-write` — one write. **Without `--enable-write` nothing is written** and the command ends with the usage code (DGN-006: "when explicitly enabled"; Part 2's rule that writes are never casual). The type defaults to the item's canonical type.

A 32-bit in-process server is reached from the 64-bit program through the 32-bit helper of WP-2.10, as the service does.

Decision: ADR-0041 (*provisional*): the option names, `--enable-write`, and that the client is local only (no remote DCOM: across computers the tunnel is the way).

## Tests (written first)

- `cli.test_browse`: against the test server: the root's branches include `Static`; `--branch Static` lists `Int4`; `--flat` lists `Static.Int4`; an unknown server is reported.
- `cli.test_read`: `Static.Int4` reads 1234 with good quality; an unknown item gives its error per item.
- `cli.test_subscribe`: `Ramp.Int4` (changes every 100 ms) at 100 ms for 2 s: at least 5 changes, values rising.
- `cli.test_write`: without `--enable-write`, code 2 and `Writable.Int4` unchanged; with it, the write succeeds and a read gives the new value.
- `cli.test_inproc32`: browse and read the 32-bit in-process test server (directly in the 32-bit build, through the helper in the modern build).

## Sub-tasks

1. Brief, ADR-0041, progress.
2. Tests (they fail: the commands answer "later").
3. The client (connect, browse, read, subscribe, write); the commands.
4. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build; the commands still answer "later"): the five new tests fail (`cli.test_browse`, `_read`, `_subscribe`, `_write`, `_inproc32`). `cli.later_packages_answer_code_3` no longer lists the four `test` commands. The service tests get the paths of the 32-bit test server and helper, as the connector tests have; the client reads the helper's path from `SPANCOM_COM32_HELPER` when set (tests), otherwise next to the program (ADR-0041 addendum below).
