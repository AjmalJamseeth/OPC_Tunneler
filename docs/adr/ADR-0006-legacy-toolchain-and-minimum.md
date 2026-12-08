# ADR-0006 — Legacy tool-chain and legacy minimum

- **Date:** 7 December 2026. **Work package:** WP-0.2. **Status:** legacy minimum **agreed by the owner on 8 December 2026, provisionally** (ADR-0009): Server 2008 SP2 / Vista SP2 and later, XP / 2003 out of R1. Confirmed when the lab reports pass.

## Decision (proposed)

1. **Legacy tool-chain:** platform tool-set v141 (MSVC 14.16.27023, compiler 19.16.27054), x86, static run-time, Windows SDK 10.0.26100.0, `_WIN32_WINNT=0x0600`, sub-system version 6.00 (ADR-0002).
2. **Legacy minimum: Windows Vista SP2 / Server 2008 SP2.** Firm targets: Server 2008 SP2, 2008 R2, 2012, 2012 R2 and the matching desktop versions (Part 2, D3 and PLT-001) — subject to the lab reports.
3. **XP SP3 / Server 2003 SP2: not reached by the current build.** Recommended: keep it out of R1 and decide again only if a real site needs it.

## Evidence

- Both builds and all tests pass on the build laptop (ADR-0005).
- The legacy executables import no run-time DLL and declare sub-system 6.00 (tests `pe.*`).
- The complete list of Windows functions the legacy trial program imports is in `tests/lab/wp-0.2/legacy-imports.txt` (129 functions from `KERNEL32`, `WS2_32`, `bcrypt`, `WINTRUST`; 122 before the thread-safety fix of 8 December 2026 added the seven slim-lock and condition-variable functions, all present since Vista / Server 2008). By the session's reading they all exist on Vista / Server 2008; the lab run on Server 2008 SP2 is the proof, not this reading.

## Why XP / 2003 is not reached, and what it would take

The current legacy build cannot start there, for three independent reasons:
1. sub-system version 6.00 (XP needs 5.01);
2. `bcrypt.dll` (random numbers in Mbed TLS) does not exist on XP / 2003;
3. the v141 static run-time as built here imports functions such as `InitializeCriticalSectionEx` that XP does not have; the XP-compatible tool-set `v141_xp` would be needed, which requires the Windows 7.1A SDK — **not installed** on the build laptop (ADR-0002).

To reach XP / 2003 one would: install the "C++ Windows XP support for VS 2017 (v141) tools" component, if the current Visual Studio installer still offers it; add a third preset (`legacy-xp`); give Mbed TLS its own entropy source (`RtlGenRandom` from `advapi32`); and repeat the lab run. Estimated 2–4 days, with the risk that the component is no longer installable. The design does not change either way (Part 3, risk R-01).

## Owner

- Agree or change the legacy minimum after the lab run (see `docs/PROGRESS.md`, "Owner actions open").
- Say whether XP / 2003 matters for any real site.
