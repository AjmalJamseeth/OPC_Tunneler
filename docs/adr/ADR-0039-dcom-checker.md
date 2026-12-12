# ADR-0039 — DCOM-hardening checker: what it reads and reports

- **Date:** 12 December 2026. **Work package:** WP-4.7. **Status:** *provisional*.

## Context

DGN-004 (Part 2, 4.8) asks for a checker that recognises the DCOM hardening of KB5004442 and explains it. The facts used are in `tests/citations/kb5004442-dcom-hardening.md`. The article does not name the event source.

## Decision

1. **Reads only.** The System log (events 10036, 10037, 10038 from the source "DistributedCOM", **[confirm]** in the lab) and the registry value `HKLM\SOFTWARE\Microsoft\Ole\AppCompat\RequireIntegrityActivationAuthenticationLevel`. It never writes events or changes the registry.
2. **Period:** the last 7 days by default (`--days`, 1 to 365): old refusals that were fixed long ago should not alarm.
3. **Findings** in the pre-flight format (area "DCOM", severity ok / warning / problem, detail, remedy):
   - 10036: problem on the server side, with the count, the newest time, and the users and addresses the events name;
   - 10037 / 10038: problem on the client side, with the count and the newest time;
   - none on Windows 8.1 / Server 2012 R2 and later: ok;
   - none on Server 2008, 2008 R2 and 2012: warning, "this Windows version does not record these refusals";
   - registry value 0: warning (no longer effective after the March 2023 updates; lowers protection on older update levels); absent or 1: ok.
4. **Remedies** name the three ways out: update the client computers (November 2022 or later), have the client use packet integrity, or keep DCOM on one computer by using the tunnel.
5. **Exit code** 1 when there is a problem, as for `check preflight` (ADR-0034).

## Alternatives considered

- **Writing test events into the System log to prove the check.** Not taken: it needs administrator rights and leaves false records in the owner's System log. The analysis is tested with synthetic records; the real case is the owner's lab run (TC-505).
- **Changing the registry value as a "fix".** Not taken: it lowers security and no longer works after March 2023.

## Owner

For information. TC-505 needs a lab machine where an old OPC client was refused; confirm the event source name there.
