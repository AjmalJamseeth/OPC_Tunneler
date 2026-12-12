# ADR-0035 — Tests allow the test server's first start 30 seconds

- **Date:** 12 December 2026. **Work package:** fix between WP-4.3 and WP-4.4 (`fix/test-server-start-wait`). **Status:** accepted (owner, 12 December 2026, option (b)).

## Context

On the build laptop, Windows sometimes needs 10 to 23 seconds to start the test OPC server when a client asks for it, before the server's first line runs (measured in `docs/reviews/FIX-test-server-start-delay.md`). Started directly, the same program needs 20 ms. The tests waited at most 10 s for the first OPEN, so whichever test happened to start the server failed (TC-212, TC-407, TC-209, the queued-write test). No full run was clean.

The owner already has a Kaspersky exclusion for the whole `D:\Dev\` folder, which did not cure the delay, and chose option (b) on 12 December 2026 08:34.

## Decision

Only how long a test waits for the test server to *start* changes. No expected result changes.

1. **Connector tests** (`tests/opc/test_connector.cpp`, `tests/opc/test_connector_link.cpp`): the wait for the answer to an OPEN is 30 s, the product's call time-out (REL-005, Part 2, 5.6), plus a small margin in the helper. Every other request keeps its 10 s wait.
2. **TC-407** (`tests/facade/test_facade.cpp`): this test sets deliberately short time-outs (1.5 s and 2 s) because it measures how a *hung* call is handled. Before the timed part it now starts the test server through COM, allowed 30 s, and keeps one reference to it until the end, so that the sessions' OPEN finds the server running. The start time is printed. The hang, the refusal, the qualities and the recovery are checked exactly as before.
3. The facade tests already allow 30 s (the product default) and are unchanged.

## Evidence

The measurements are in `docs/reviews/FIX-test-server-start-delay.md`. Worst measured start: 11.3 s in the probe, 23.5 s in a test. The full run with this change is in `docs/PROGRESS.md` and in the merge commit.

## Alternatives considered

- **(a) Security-software exclusion.** Already in place for `D:\Dev\`; the delay remains.
- **Raising every 10 s wait in the tests.** Not taken: it would hide real slowness in calls that do not start a process.
- **Raising TC-407's own time-outs.** Not taken: they are what the test measures.

## Consequences

- A test that fails only because the test server starts in more than 30 s still fails, as the product itself would.
- On a plant computer, a real OPC server meets the same Windows launch path; the product already allows 30 s (no change).

## Owner

Decided by the owner (option (b), 12 December 2026). Nothing further to decide.
