# ADR-0021 — Quality reported when a real OPC server fails or hangs

- **Date:** 9 December 2026. **Work package:** WP-2.9. **Status:** *provisional*.

## Context

REL-005: when a real OPC server stops or hangs, the server-side node reports it "as bad quality". Part 2, 5.4 fixes the quality for link loss: bad, communication failure (0x18), last value kept. It names no value for a failed real server. DA 2.05a 6.8 lists the bad sub-statuses, among them "not connected" (0x08), "device failure" (0x0C) and "communication failure" (0x18).

## Decision

While a real server is suspect (hung) or down, the connector reports every active item of the affected sessions with quality **bad, communication failure (0x18)**, and the last value it has. It reports once when the condition starts. When the server answers again, a refresh brings current values and their real quality.

## Alternatives considered

- **Bad, not connected (0x08) or bad, device failure (0x0C).** These describe the item's own source. Here the tunnel cannot reach the server at all, which matches link loss, and one value for "the tunnel cannot get the data" is simpler for operators and alarm rules.

## Owner

A provisional choice in a SCADA-visible behaviour. Please confirm 0x18, or name the sub-status your systems expect for "OPC server not available". Not urgent: it can change in one place.
