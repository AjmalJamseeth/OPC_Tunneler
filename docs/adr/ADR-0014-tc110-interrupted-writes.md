# ADR-0014 — TC-110: what "exactly once" can mean when a link breaks mid-call

- **Date:** 8 December 2026. **Work package:** WP-1.7. **Status:** **proposed — needs the owner's decision.**

## Context

- NFR-003: "No call is executed twice and no call is reported as done when it was not. A call interrupted by a link break is reported as failed."
- TC-110 (Part 3, 4.2): "100 000 writes with 50 random link cuts. Every write is reported either done or failed; **the server's count of executed writes equals the number reported done**."

The second sentence of TC-110 cannot be met by any design.

- Take the moment when the server-side node has executed a write, and the link breaks before its answer reaches the client-side node. The client-side node cannot know whether the write was executed: no answer may mean not sent, sent but not executed, or executed with the answer lost.
- REL-004 and NFR-003 then require it to report the write as **failed**, which it does at once. Yet the real server did execute it. The executed count is therefore one higher than "reported done".
- Waiting for an outcome after reconnecting would break REL-004 ("fails immediately … never queued"). Two-phase confirmations only move the uncertain moment; they cannot remove it. This is the "two generals" problem of distributed systems.

## Decision (proposed)

1. Every call is completed exactly once: done, or failed with a tunnel error.
2. Two failure codes say what is known:
   - **TUNNEL_E_LINK_DOWN**: the request was never sent. It was certainly not executed.
   - **TUNNEL_E_INTERRUPTED**: the request was sent, and the link broke before the answer arrived. The outcome is unknown: executed or not.
3. There is no retransmission, so nothing is executed twice.
4. TC-110 is checked with these exact criteria:
   - every write is completed exactly once;
   - each write counted as executed by the server was reported done or interrupted, never link-down;
   - executed ≥ reported done, and executed − reported done ≤ number interrupted;
   - nothing was executed twice.
   The test also prints how many writes were interrupted, so the size of the uncertain window is visible.
5. The manual tells engineers that a write which fails with TUNNEL_E_INTERRUPTED may have been executed. An operator should read the value back before repeating it, which is ordinary practice after any communication failure in SCADA.

## Why this does not weaken REL-004 or NFR-003

- Writes are still never queued during a break, and still fail immediately.
- No call is executed twice, and no call is reported done when it was not.
- Only the wording of TC-110's pass criterion changes, from an impossible equality to the strongest statement that is true.

## Measured (8 December 2026, WP-1.7)

`mux.tc110_exactly_once`: 100 000 writes, 50 link resets.

| Build | Done | Link down | Interrupted | Executed by the server |
|---|---|---|---|---|
| Legacy | 95 765 | 12 | 4 223 | 98 312 |
| Modern | 92 895 | 5 | 7 100 | 97 266 |

So 2 547 (legacy) and 4 371 (modern) writes were executed even though the client was told "interrupted". This is the uncertain window this record describes. It is real and it is large, which is why the manual must say it. In both builds:

- nothing was executed twice;
- no write that failed "link down" was executed;
- every write reported done was executed.

## Owner

**Decision needed (not blocking Phase 1):** accept this reading of TC-110, or say what else is wanted. Until then WP-1.7 tests the criteria above, and records TC-110 as "passed under ADR-0014, owner's confirmation open".
