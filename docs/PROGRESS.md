# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** WP-0.1 complete and merged to `main`, 7 December 2026. Both builds (legacy x86 v141, modern x64 v145) build and test with one command, `build.cmd`; 8 of 8 tests pass in each, including the check that no run-time DLL is imported.
- **In progress:** none.
- **Branch:** main.
- **Next action:** WP-0.2 (TLS library and legacy tool-chain trial), branch `wp/0.2-tls-trial`.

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
