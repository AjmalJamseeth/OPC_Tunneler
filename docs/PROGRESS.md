# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** WP-0.2 desk part merged to `main`, 7 December 2026. The TLS library (Mbed TLS 4.1.2) and the legacy tool-chain work on the build laptop in both builds: 21 of 21 tests pass in each. Decision records ADR-0005 (TLS library), ADR-0006 (legacy tool-chain and minimum), ADR-0007 (code signing) are written as *provisional*.
- **Waiting for the owner:** the WP-0.2 lab run on the legacy systems (see "Owner actions open"). WP-0.2 is not closed until then.
- **In progress:** none.
- **Branch:** main.
- **Next action:** WP-0.5 (COM local server hosted by a service, with run-time class registration and a callback), branch `wp/0.5-com-trial`.

## Gate status

| Gate | Condition | State |
|---|---|---|
| G-0 | WP-0.2, 0.5, 0.6 decided | Open |
| G-1 | Protocol suite, 24 h fuzz, review 1.9 | Open |
| G-2 | First client read through the tunnel on oldest and newest systems | Open |
| G-3 | Equality run TC-315, review 2.13 | Open |
| G-4 | Matrix, performance, soak → R1 | Open |

## Owner actions open

- **WP-0.2 lab run on the legacy systems (needed to pass gate G-0; about 30 minutes in total).**
  1. On the build laptop, in `D:\Dev\OPC_Tunneler`: run `build.cmd`, then `tests\lab\wp-0.2\make-kit.cmd`. The kit appears in `dist\wp02-lab-kit`.
  2. Copy that folder to each test machine (Server 2008 SP2, 2008 R2, 2012, 2012 R2; XP SP3 / 2003 SP2 too if you have them — they are expected to fail) and to one modern machine.
  3. On each machine, follow `README.md` in the kit: run `run-trial.cmd` (step 1), and between the oldest and the newest machine run the two-machine test (step 2).
  4. Put the `report-*.txt` and `two-machine-*.txt` files into `tests\lab\wp-0.2esults\` (or paste them to the next session).
- **Agree the legacy minimum (after the lab run).** Proposal in ADR-0006: Vista SP2 / Server 2008 SP2 and later; XP / 2003 left out of R1 unless a real site needs it. Reply "agree" or say what you want instead.
- **Code-signing certificate (not urgent; before the installer, WP-5.2).** ADR-0007. A purchase, so your decision.

- **GitHub command-line login (5 minutes, optional but useful).** On the build laptop run `gh auth login` once (GitHub.com, HTTPS, log in with a browser). Without it, sessions cannot open pull requests or read CI results, so they merge work packages directly into `main` after the full local test run. Nothing else is blocked.
- **Check the first CI run.** On GitHub, open the repository, tab "Actions", workflow "build", the run for the WP-0.1 merge. Green means both builds passed on a clean GitHub machine. If the legacy step fails with a message about the v141 tool-set, tell the next session (ADR-0004, "Open").
- **Executable names (no action unless you object).** The programs are now called `spancom.exe`, `spancom-cfg.exe`, `spancom-com32.exe` (ADR-0003). Say if you want other names before the installer is built.

- Test lab virtual machines: Server 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP SP3 / Server 2003 SP2 for the stretch trial), a simulation OPC server, at least three OPC clients (WP-0.4, VR-5, VR-6).
- OPC Foundation specifications DA 2.05a and 3.0 to hand before WP-2.2 (VR-1).

## Work package log

| WP | State | Date | Note |
|---|---|---|---|
| 0.2 | Desk part done; lab run open | 7 Dec 2026 | Mbed TLS 4.1.2 vendored; trial program; 21/21 tests in legacy, modern, ASan builds; lab kit ready. ADR-0005, 0006, 0007 provisional |
| 0.1 | Done | 7 Dec 2026 | `build.cmd`: legacy and modern build and test (8/8 each), static analysis clean, AddressSanitizer build 8/8. ADR-0002, 0003, 0004. CI result to be checked by the owner |
