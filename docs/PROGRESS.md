# Progress — SpanCOM OPC Tunneler

## Current position

- **Last finished:** repository reset to the complete specification (docs/spec, Parts 1–3); product named SpanCOM OPC Tunneler (ADR-0001), 7 December 2026.
- **In progress:** none.
- **Branch:** main.
- **Next action:** WP-0.1 (repository, CMake project, legacy and modern presets, static run-time, static analysis). Verify on the build laptop that MSVC 14.52, MSVC 14.16 (v141), CMake and the Windows SDK work, and record the versions.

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
