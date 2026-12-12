# ADR-0042 — Live monitor: fed by the status file

- **Date:** 12 December 2026. **Work package:** WP-4.10. **Status:** *provisional*.

## Context

DGN-007 (Part 2, 4.8): "A live monitor in the configuration tool shows peers, sessions, groups, items and rates." Part 2, 7.1 places it in the tool's Monitor tab. Part 3: counts equal the status items. The tool is a separate program; the service already writes `data\status.json` every second (WP-2.11).

## Decision

1. **The status file carries the monitor's numbers**, per link: `rtt_ms`, `reconnects`, `queue_bytes`, `up_time_s`; client side `sessions`, `groups`, `items`, `update_rate`; server side `peer_sessions`, `parked`, `buffered`. They come from the same sources as the status items (ADR-0037), so the two agree.
2. **The monitor reads the file**, once a second while its tab is shown. No new interface into the service: nothing to secure, nothing that can block the service.
3. **Stale file** (older than 10 s): the monitor says "not running", as the overview does.
4. **Groups and items** count those of local OPC clients on the client side, status items included (they are items the client added).

## Alternatives considered

- **A local pipe or COM interface into the service.** Not taken for R1: a new attack surface and more code; one second of delay is enough for a monitor.

## Owner

For information.
