# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** WP-0.5 desk part merged to `main`, 7 December 2026. The COM hosting model works on the build laptop: COM starts our program, the client calls it, the program calls back from its own thread (25 of 25 tests pass in both builds). The service variant is built; running it needs administrator rights (owner). ADR-0008 *provisional*. WP-0.2 desk part was merged earlier.
- WP-0.6 licence note written (`docs/legal/WP-0.6-licence-note.md`); the decision is yours.
- **Waiting for the owner:** one lab visit with the Phase 0 lab kit covers both WP-0.2 and WP-0.5 (see "Owner actions open").
- **In progress:** none.
- **Branch:** main.
- **Next action:** WP-0.3 (work-package and decision-record templates), then stop: gate G-0 needs the owner.

## Gate status

| Gate | Condition | State |
|---|---|---|
| G-0 | WP-0.2, 0.5, 0.6 decided | Open |
| G-1 | Protocol suite, 24 h fuzz, review 1.9 | Open |
| G-2 | First client read through the tunnel on oldest and newest systems | Open |
| G-3 | Equality run TC-315, review 2.13 | Open |
| G-4 | Matrix, performance, soak → R1 | Open |

## Owner actions open

- **Phase 0 lab run on the legacy systems — WP-0.2 and WP-0.5 together (needed to pass gate G-0; about 30 minutes in total).**
  1. On the build laptop, in `D:\Dev\OPC_Tunneler`: run `build.cmd`, then `tests\lab\wp-0.2\make-kit.cmd`. The kit appears in `dist\wp02-lab-kit`.
  2. Copy that folder to each test machine (Server 2008 SP2, 2008 R2, 2012, 2012 R2; XP SP3 / 2003 SP2 too if you have them — they are expected to fail) and to one modern machine.
  3. On each machine, follow `README.md` in the kit: open a command prompt **as administrator** and run `run-trial.cmd` (step 1; it also installs and removes a temporary test service), and between the oldest and the newest machine run the two-machine test (step 2). Also run `run-trial.cmd` once as administrator on the build laptop.
  4. Put the `report-*.txt` and `two-machine-*.txt` files into `tests\lab\wp-0.2
esults\` (or paste them to the next session).
- **Agree the legacy minimum (after the lab run).** Proposal in ADR-0006: Vista SP2 / Server 2008 SP2 and later; XP / 2003 left out of R1 unless a real site needs it. Reply "agree" or say what you want instead.
- **WP-0.6 licence decision (needed to pass gate G-0; read `docs/legal/WP-0.6-licence-note.md`, about 15 minutes).** The OPC Foundation page now says the Core Components (proxy/stub) package is under an MIT licence, but the older Redistributables Agreement v1.3 (with an indemnity clause) is still published and the page does not say which applies. Please: (1) log in or create a free account at opcfoundation.org, download the Classic Core Components package and check which licence file is inside and whether OPC interface definition files (IDL / .h) are included — tell the next session; (2) decide: *require* the components on each computer (recommended for now; the pre-flight check will report if missing) or *carry* them in our installer; (3) confirm the Apache-2.0 option for Mbed TLS (ADR-0005).
- **Code-signing certificate (not urgent; before the installer, WP-5.2).** ADR-0007. A purchase, so your decision.

- **GitHub command-line login (5 minutes, optional but useful).** On the build laptop run `gh auth login` once (GitHub.com, HTTPS, log in with a browser). Without it, sessions cannot open pull requests or read CI results, so they merge work packages directly into `main` after the full local test run. Nothing else is blocked.
- **Check the first CI run.** On GitHub, open the repository, tab "Actions", workflow "build", the run for the WP-0.1 merge. Green means both builds passed on a clean GitHub machine. If the legacy step fails with a message about the v141 tool-set, tell the next session (ADR-0004, "Open").
- **Executable names (no action unless you object).** The programs are now called `spancom.exe`, `spancom-cfg.exe`, `spancom-com32.exe` (ADR-0003). Say if you want other names before the installer is built.

- Test lab virtual machines: Server 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP SP3 / Server 2003 SP2 for the stretch trial), a simulation OPC server, at least three OPC clients (WP-0.4, VR-5, VR-6).
- OPC Foundation specifications DA 2.05a and 3.0 to hand before WP-2.2 (VR-1).

## Work package log

| WP | State | Date | Note |
|---|---|---|---|
| 0.3 | Done | 7 Dec 2026 | Templates for briefs and decision records; `docs/README.md` index |
| 0.6 | Note written; owner decision open | 7 Dec 2026 | `docs/legal/WP-0.6-licence-note.md`: findings on the OPC Foundation terms, recommendation "require, do not carry" (provisional) |
| 0.5 | Desk part done; lab run open | 7 Dec 2026 | COM trial: activation, call, callback from a server thread, server exit; 25/25 tests both builds; service mode built, needs administrator run. ADR-0008 provisional |
| 0.2 | Desk part done; lab run open | 7 Dec 2026 | Mbed TLS 4.1.2 vendored; trial program; 21/21 tests in legacy, modern, ASan builds; lab kit ready. ADR-0005, 0006, 0007 provisional |
| 0.1 | Done | 7 Dec 2026 | `build.cmd`: legacy and modern build and test (8/8 each), static analysis clean, AddressSanitizer build 8/8. ADR-0002, 0003, 0004. CI result to be checked by the owner |
