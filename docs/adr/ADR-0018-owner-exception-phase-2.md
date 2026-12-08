# ADR-0018 — Owner exception: Phase 2 proceeds before the legacy lab runs

- **Date:** 8 December 2026. **Work package:** Phase 2. **Status:** accepted (owner decision).

## Context

ADR-0009 allowed Phase 1 before the legacy lab runs of WP-0.2 and WP-0.5, on the condition that no Phase 2 package starts until those runs pass. Phase 1 is finished (WP-1.9 merged). The owner can run tests on the lab machines only at weekends.

## Decision

The owner's words, 8 December 2026: "let us not wait for the older build. Let us continue phase 2."

1. Phase 2 work packages may start before the legacy lab runs of WP-0.2 and WP-0.5, and before the 24-hour fuzz run (gate G-1).
2. Each package is still built and tested in both builds (legacy x86 v141 and modern x64), with the full run, and merged as usual.
3. Gate G-1 is still not closed, and gate G-2 not passed, until the lab runs and the 24-hour fuzz run pass. If a lab run finds a problem, it is fixed in the code already merged.
4. The project rules are not changed by this exception:
   - Expected results from the OPC specifications are still transcribed with citations, never written from memory.
   - The COM interface definitions are taken from the specification or from the OPC Foundation's published definitions, never from memory.
   - Packages that need the specification (WP-2.1 to WP-2.8 and WP-2.12) start their OPC parts only when it is available (VR-1).

## Consequences

- **Order:** work starts with the Phase 2 parts that need no OPC specification, beginning with WP-2.11 (service host: roles, console mode, recovery, watchdog, crash dump). This is out of the R1 sequence of Part 3, 5.4, where WP-2.11 follows WP-2.3; it has no dependency on the OPC packages.
- **Risk:** a defect found later on the oldest systems may need rework in more code. The legacy build and its static analysis run on every change, which limits this.

## Owner

Decided by the owner. Still needed from him for the OPC packages:
- the OPC DA 2.05a and 3.0 specifications (VR-1);
- an OPC DA simulation server on the build laptop, for the tests of WP-2.1.

The lab runs and the 24-hour fuzz run are still needed for gates G-1 and G-2, at a weekend.
