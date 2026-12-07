# Phase 0 lab kit — TLS trial (WP-0.2) and COM trial (WP-0.5) on the target systems

This kit answers four questions for each Windows version: does a program from the **legacy build** start, does it make a correct **TLS connection**, can Windows **check its code signature**, and can **COM start our program as a service** and let it call back into a client (the way the product will serve OPC clients).

What it changes on the machine, all temporary and removed by the script itself: a per-user COM registration (under the current user's registry), and — only when run as administrator — a test service `SpanCOMComTrial` with its COM registration. If a run is interrupted, `legacy\spancom-comtrial.exe service-remove` (as administrator) and `legacy\spancom-comtrial.exe unregister-user` remove them. The two-machine TLS test opens one TCP port while it runs.

## What you need

- The kit folder `wp02-lab-kit`, made on the build laptop with `tests\lab\wp-0.2\make-kit.cmd` (it appears in `dist\wp02-lab-kit`). Copy the whole folder to each test machine, for example to `C:\wp02`.
- Test machines: Server 2008 SP2, 2008 R2, 2012, 2012 R2 (the firm targets) and, if available, XP SP3 and Server 2003 SP2 (the stretch target — expected to fail at the moment, see below). At least one modern machine (Windows 10 / 11 or Server 2016+), which can be the build laptop.

## Step 1 — on every machine (about 1 minute)

1. Open a command prompt **as administrator** (right-click "Command Prompt" → "Run as administrator"). Without administrator rights everything runs except the service test, which the report then marks as SKIPPED.
2. `cd C:\wp02`
3. `run-trial.cmd`
4. The script writes `report-<COMPUTERNAME>.txt` in the same folder. Keep it.

On a legacy machine it uses the legacy (x86) program; on a 64-bit modern machine it also runs the modern (x64) program.

If a window appears saying the program "is not a valid Win32 application" or that an entry point was not found, write down the exact text — that is a result too.

About the code-signature line: the kit programs are signed with a throw-away **test** certificate (`test-signing.cer`), not a real one. The expected good answer is `SIGNED-UNTRUSTED-ROOT`: Windows checked the SHA-256 signature and the file, but does not trust the test certificate — correct, because nobody told it to. An answer such as `NOT-SIGNED`, `BAD-DIGEST` or `ALGORITHM-NOT-SUPPORTED` on an old system means it cannot check SHA-256 signatures without an update. Do not import the test certificate on any machine outside the lab.

## Step 2 — between the oldest and the newest machine (about 5 minutes)

This proves acceptance of WP-0.2: a TLS 1.2 connection between the oldest and the newest system.

1. On the **oldest** machine (Server 2008 SP2): `cd C:\wp02` then `legacy\spancom-tlstrial.exe server --port 47100 --tls 1.2`
   - Windows Firewall may ask to allow it; allow it on this lab network only. If no question appears and step 2 cannot connect, add an inbound rule for TCP 47100 for the test and remove it afterwards.
   - It prints a line `server fingerprint: …` (64 letters and digits).
2. On the **newest** machine: `cd C:\wp02` then
   `modern\spancom-tlstrial.exe client --host <IP of the oldest machine> --port 47100 --tls 1.2 --pin <the fingerprint from step 1>`
3. Both windows end with `RESULT: PASS` or `RESULT: FAIL`. Copy both windows' text into a file (select, Enter, paste into Notepad) named `two-machine-<old>-<new>.txt`.
4. Repeat once with the roles swapped (server on the newest, client on the oldest) and once without `--tls 1.2` (lets them choose; TLS 1.3 is expected).

## Step 3 — send the results

Put all `report-*.txt` and `two-machine-*.txt` files in the repository folder `tests/lab/wp-0.2/results/` (or send them in the chat to the next session). The next session reads them, completes the decision records ADR-0005 to ADR-0008 and closes WP-0.2 and WP-0.5.

## What the report contains

Windows version and service pack, list of installed updates (from `systeminfo`), the trial program's self-test results (handshake with TLS 1.2 and 1.3, refusal of TLS 1.1, of static-RSA key exchange, of CBC suites, of a wrong certificate pin and of a client without certificate) the code-signature check, and the COM trial (per user, and as a service started by COM). No secret or personal data. The computer name appears in the file name and the `systeminfo` output; rename or remove it if it is sensitive.

## XP SP3 and Server 2003 SP2

The current legacy build is linked for Windows Vista / Server 2008 and later (sub-system version 6.00), and the TLS library uses a random-number function that XP and 2003 do not have. On those systems the program is **expected not to start**. Running step 1 there anyway records the exact error, which is useful for the decision on the stretch target (ADR-0006).
