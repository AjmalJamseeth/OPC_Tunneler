# ADR-0025 — A write is never carried out late: time limit in the connector's queue

- **Date:** 10 December 2026. **Work package:** WP-2.13 (review finding C-01). **Status:** *provisional*.

## Context

On the plant side, the connector carries out each session's calls one after another, on that session's own thread. While one call to the real OPC server is slow or hangs, the calls that come after it wait in the session's queue.

The review (C-01) found two ways a write could be carried out long after the operator was told it had failed:
- **Link break.** The link breaks while a write is waiting. The operator's side reports "interrupted" at once. Before this fix, the connector still ran the waiting write when the slow call returned.
- **Hung server.** A write waits behind a call that hangs for minutes. The operator's side reports a time-out after the call time-out (30 s by default). When the server recovered, the write ran minutes late.

REL-004 and decision D7 say writes are never queued during a link break. ADR-0014 accepts "outcome unknown" only for a write that is actually in progress at the real server when the link breaks.

## Decision

1. **Link break, or session closed:** the session's queue is emptied at once. Nothing that was waiting is carried out, writes included. Only the call already in progress finishes. After it, the real server's objects are released as before.
2. **Time limit:** a write (WRITE or ASYNC_WRITE) that has waited in the queue longer than the *write wait limit* is refused with TUNNEL_E_TIMEOUT and never carried out.
   - The limit is one third of the link's call time-out (10 s with the default 30 s).
   - It is shorter than the operator side's own time-out. A write that the client was told had timed out is therefore not carried out afterwards, as long as the link takes less than the remaining two thirds to deliver it.
3. **Hung call:** a write that was waiting behind a call when that call was declared hung (suspect) is refused in the same way, whatever its age.
4. Only writes are limited. Reads, browsing and group changes still wait and run in order, because carrying them out late does no harm.

## Alternatives considered

- **Carry the operator side's deadline in the WRITE message.** This is more exact, but it needs a protocol change, and the two computers' clocks are not synchronised. It can be added later without breaking the rule above.
- **A separate setting for the limit.** One more thing to configure, and easy to set wrongly (above the operator side's time-out). Deriving it from the call time-out keeps the two in step.

## Owner

This makes the tunnel stricter, not weaker: a write is refused rather than carried out late. Please confirm "one third of the call time-out", or name another limit.
