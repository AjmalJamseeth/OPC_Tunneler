# ADR-0017 — Merge rule: a newer value replaces a waiting one at once

- **Date:** 8 December 2026. **Work package:** WP-1.7 (behaviour), recorded in WP-1.9 (review note R-16). **Status:** *provisional*.

## Context

Part 2, 5.5 "Flow control": "Data-change messages that wait longer than the group's update period are merged so that only the latest value per item is sent, unless store-and-forward is on, in which case nothing is merged."

The channel layer (WP-1.7, `Mux::send` with a merge key) merges at once. While a message waits for credit, a newer message with the same key replaces it, however long the older one has waited.

The independent review (WP-1.9, R-16) asked for confirmation that this is the intended reading.

## Decision

The channel layer merges at once, as built. Two reasons:

- The channel layer knows nothing of OPC groups or their update periods; those arrive with M-06/M-07 in Phase 2.
- A value that is still waiting when a newer one for the same item arrives would reach the client after the newer value is already known. OPC DA delivers at most one value per item per update period anyway.

Store-and-forward (no merging) is a later feature. That work package passes no merge key.

The same WP-1.9 review added one change: merged messages now count against the queue limits (R-11).

## Evidence

`mux.tc109_flow_control` and `mux.r11_keyed_messages_count_against_queue_limits`.

## Alternatives considered

- **Merge only after the group's update period.** The channel layer would need each group's period for every keyed message. Values that will be superseded within the period would still use queue space.

## Consequences

Phase 2 attaches merge keys only to data-change messages of groups that allow merging. Store-and-forward attaches none.

## Owner

A reading of Part 2, 5.5. Please confirm it, or say that merging must wait for the update period. Not urgent: it matters from WP-2.x (data changes).
