# ADR-0043 — Owner exception: Phase 5 proceeds before the legacy lab runs

- **Date:** 12 December 2026. **Work package:** Phase 5. **Status:** accepted (owner decision). Addendum to ADR-0032.

## Context

ADR-0009, ADR-0027 and ADR-0032 let Phases 1, 3 and 4 go ahead before the legacy lab runs of WP-0.2 and WP-0.5 and before the 24-hour fuzz run. Phase 4 is finished (WP-4.1 to WP-4.10). Gates G-1 and G-2 are still open. Phase 5 (licence, installer, operating-system matrix, performance, client matrix, manuals, network check, pilot) was not covered.

## Decision

The owner's words, 12 December 2026 16:54: "continue phase 5".

1. Phase 5 work packages start in the order of Part 3, 5.4 (5.1 → 5.2 → 5.3 → 5.4 → 5.5 → 5.6 → 5.7 → 5.8) before the legacy lab runs and the 24-hour fuzz run.
2. Packages that need the owner's machines or site (WP-5.3 operating-system matrix, WP-5.5 client matrix, WP-5.8 pilot), and the long runs of WP-5.4 (the 30-day soak), are prepared as far as the build laptop allows: scripts, checklists, the parts that can run here. Their runs go under "Owner actions open", and work continues with the next package.
3. Every condition of ADR-0018, ADR-0027 and ADR-0032 still applies: both builds get the full run, gates G-1 and G-2 stay open until the lab runs and the fuzz run pass, and a problem found there is fixed in the merged code.
4. Nothing leaves the repository without the owner: no purchase (code-signing certificate, ADR-0007), no publishing, no real licence signing key in the repository. WP-5.1 uses a test key and a build setting for the owner's public key (ADR-0044).
5. The project rules are not changed: citations, decision records for deviations, and the owner's decisions for security and safety (SEC-xxx, REL-004, NFR-007).

## Owner

Decided by the owner. Still needed from him for Phase 5: where the licence signing key is kept, the code-signing certificate, and the lab machines (listed under "Owner actions open").
