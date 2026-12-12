# ADR-0032 — Owner exception: Phase 4 proceeds before the legacy lab runs

- **Date:** 12 December 2026. **Work package:** Phase 4. **Status:** accepted (owner decision).

## Context

ADR-0027 let Phase 3 go ahead before the legacy lab runs of WP-0.2 and WP-0.5 and before the 24-hour fuzz run. Phase 3 is finished (WP-3.1, WP-3.2, WP-3.3; WP-2.10 closed with it). Gates G-1 and G-2 are still open.

## Decision

The owner's words, 12 December 2026: "Continue phase 4".

1. Phase 4 work packages (WP-4.1 onward, in the order of Part 3, 5.4) may start before the legacy lab runs and the 24-hour fuzz run.
2. Every condition of ADR-0018 and ADR-0027 still applies: both builds are tested with the full run, gates G-1 and G-2 stay open until the lab runs and the fuzz run pass, and a problem found there is fixed in the merged code.
3. The project rules are not changed: citations for OPC behaviour, decision records for deviations, and the owner's decisions for security and safety (SEC-xxx, REL-004, NFR-007).
4. Phase 4 packages whose acceptance needs the oldest target (WP-4.2: "runs on the oldest and newest targets") are merged on the build laptop's results, and their legacy check joins the open lab runs.

## Owner

Decided by the owner.
