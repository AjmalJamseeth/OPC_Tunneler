# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** WP-0.2 sub-task 6 (lab kit with test signing; dry run on the build laptop: all results as expected; legacy server and modern client connect with TLS 1.2 as two processes), 7 December 2026.
- **In progress:** WP-0.2 — TLS library and legacy tool-chain trial. Brief: `docs/wp/WP-0.2.md`.
- **Branch:** `wp/0.2-tls-trial`.
- **Next action:** WP-0.2 sub-task 7 (decision records, owner actions, merge).

WP-0.2 sub-tasks:

- [x] 1. Brief and progress entry
- [x] 2. Vendor Mbed TLS (pinned, checksum, licence); third-party register
- [x] 3. Build the library in both variants with the cipher policy
- [x] 4. Tests first for the trial program
- [x] 5. Trial program; tests pass in both variants
- [x] 6. Lab kit; code-signing test script
- [ ] 7. Decision records (provisional); owner actions; merge

## Gate status

| Gate | Condition | State |
|---|---|---|
| G-0 | WP-0.2, 0.5, 0.6 decided | Open |
| G-1 | Protocol suite, 24 h fuzz, review 1.9 | Open |
| G-2 | First client read through the tunnel on oldest and newest systems | Open |
| G-3 | Equality run TC-315, review 2.13 | Open |
| G-4 | Matrix, performance, soak → R1 | Open |

## Owner actions open

- **GitHub command-line login (5 minutes, optional but useful).** On the build laptop run `gh auth login` once (GitHub.com, HTTPS, log in with a browser). Without it, sessions cannot open pull requests or read CI results, so they merge work packages directly into `main` after the full local test run. Nothing else is blocked.
- **Check the first CI run.** On GitHub, open the repository, tab "Actions", workflow "build", the run for the WP-0.1 merge. Green means both builds passed on a clean GitHub machine. If the legacy step fails with a message about the v141 tool-set, tell the next session (ADR-0004, "Open").
- **Executable names (no action unless you object).** The programs are now called `spancom.exe`, `spancom-cfg.exe`, `spancom-com32.exe` (ADR-0003). Say if you want other names before the installer is built.

- Test lab virtual machines: Server 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP SP3 / Server 2003 SP2 for the stretch trial), a simulation OPC server, at least three OPC clients (WP-0.4, VR-5, VR-6).
- OPC Foundation specifications DA 2.05a and 3.0 to hand before WP-2.2 (VR-1).

## Work package log

| WP | State | Date | Note |
|---|---|---|---|
| 0.1 | Done | 7 Dec 2026 | `build.cmd`: legacy and modern build and test (8/8 each), static analysis clean, AddressSanitizer build 8/8. ADR-0002, 0003, 0004. CI result to be checked by the owner |
