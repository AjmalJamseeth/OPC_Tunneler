# ADR-0027 — Owner exception: Phase 3 proceeds before the legacy lab runs

- **Date:** 10 December 2026. **Work package:** Phase 3. **Status:** accepted (owner decision).

## Context

ADR-0018 let Phase 2 go ahead before the legacy lab runs of WP-0.2 and WP-0.5 and before the 24-hour fuzz run. Phase 2 is finished, apart from WP-2.6 (DA 3.0, parked by the owner) and WP-2.10 (32-bit helper, closing). Gate G-3 is passed. Gates G-1 and G-2 are still open.

## Decision

The owner's words, 10 December 2026: "continue phase 3".

1. Phase 3 work packages (WP-3.1 onward, in the order of Part 3, 5.4) may start before the legacy lab runs and the 24-hour fuzz run.
2. Every condition of ADR-0018 still applies: both builds are tested with the full run, gates G-1 and G-2 stay open until the lab runs and the fuzz run pass, and a problem found there is fixed in the merged code.
3. The project rules are not changed: citations for OPC behaviour, decision records for deviations, and the owner's decisions for security and safety (SEC-xxx, REL-004, NFR-007).

## Owner

Decided by the owner.
