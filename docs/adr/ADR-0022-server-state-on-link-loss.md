# ADR-0022 — Server state reported by the facade during a link break

- **Date:** 9 December 2026. **Work package:** WP-2.8. **Status:** *provisional*.

## Context

Part 2, 5.4 asks for a "communication fault" state during link loss "where the specification defines one", to be confirmed in WP-2.8. DA 2.05a 6.7.5 defines five server states: running, failed, no configuration, suspended and test. It defines no communication-fault state.

## Decision

While the link is down, `IOPCServer::GetStatus` on a facade server object succeeds and reports:
- state **suspended**;
- the start time, versions and vendor text from the last status the real server sent;
- the facade node's current time;
- the number of groups the client holds.

Item qualities stay as Part 2, 5.4 fixes them: 0x18, last value kept.

## Alternatives considered

- **Failed.** DA 2.05a describes this as a fatal error inside the server with a vendor-specific recovery. That is wrong for a link break, where recovery is automatic. Some clients release and re-create the server object on "failed", which would throw away the session the tunnel keeps (REL-002).
- **A failed call (a tunnel code).** A client polling the status would then treat the server as gone, with the same problem.
- **The DA 3.0 value for "communication fault".** It is not in DA 2.05a, and a 2.05a client may not know it.

The suspended state has a mismatch: DA 2.05a says items then have quality "out of service". Here the items keep 0x18, as Part 2, 5.4 requires.

## Owner

Please confirm "suspended", or say which state your clients handle best during a network break. It can change in one place.
