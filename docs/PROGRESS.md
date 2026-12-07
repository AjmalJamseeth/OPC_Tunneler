# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** WP-0.1 sub-task 5 (static analysis clean in both builds and proven to stop the build on a planted null dereference; AddressSanitizer build passes 8 of 8), 7 December 2026.
- **In progress:** WP-0.1 — repository, CMake project, two builds, static run-time, static analysis. Brief: `docs/wp/WP-0.1.md`.
- **Branch:** `wp/0.1-build`.
- **Next action:** WP-0.1 sub-task 6 (build.cmd, CI workflow, executable names).

WP-0.1 sub-tasks:

- [x] 1. Brief and progress entry
- [x] 2. Verify the tool-chain; ADR-0002 with the versions
- [x] 3. Tests first (runner, version, PE checks)
- [x] 4. CMake project, presets, flags, skeleton executable
- [x] 5. Static analysis and sanitiser presets clean
- [ ] 6. `build.cmd`, CI workflow, executable names (ADR-0003)
- [ ] 7. Full run reported verbatim; merge; progress updated

## Gate status

| Gate | Condition | State |
|---|---|---|
| G-0 | WP-0.2, 0.5, 0.6 decided | Open |
| G-1 | Protocol suite, 24 h fuzz, review 1.9 | Open |
| G-2 | First client read through the tunnel on oldest and newest systems | Open |
| G-3 | Equality run TC-315, review 2.13 | Open |
| G-4 | Matrix, performance, soak → R1 | Open |

## Owner actions open

- Test lab virtual machines: Server 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP SP3 / Server 2003 SP2 for the stretch trial), a simulation OPC server, at least three OPC clients (WP-0.4, VR-5, VR-6).
- OPC Foundation specifications DA 2.05a and 3.0 to hand before WP-2.2 (VR-1).

## Work package log

| WP | State | Date | Note |
|---|---|---|---|
| — | — | — | — |
