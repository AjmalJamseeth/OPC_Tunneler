# WP-2.4 — Asynchronous I/O and callbacks in the facade (M-06)

- **Phase:** 2, under the owner exception ADR-0018. **Requirement:** DA-005.
- **Branch:** `wp/2.4-async-callbacks`. **Depends on:** WP-2.3.
- **Acceptance (Part 3, 3.3):**
  - TC-308 "read, write, refresh, cancel: transaction identifiers preserved; one completion per call";
  - TC-309 "server issues 10 000 updates on one item: client receives them in the same order".

## Rules (DA 2.05a 4.5.6, 4.5.7, 4.6.1; Part 2, 5.2 and 5.4; citations in `tests/citations/da-2.05a.md`)

- **Transactions and cancel:** the client's transaction ID goes to the real server unchanged and comes back in the completion. The facade returns its own cancel ID and maps it to the transaction for CANCEL.
- **Without a connected IOPCDataCallback,** asynchronous calls return CONNECT_E_NOCONNECTION (4.5.6.1).
- **Refresh2** returns E_FAIL for an inactive group or a group without active items (4.5.6.3). The facade knows both, so it answers locally.
- **One completion per call:** the server's completion, or, when the server side cannot carry the call out, a completion with the error (AJTP 6c).
- **Order and threads:** callbacks to a client come from that client's callback thread, in the order the server issued them (Part 2, 5.2; DA-005).
- **SetEnable(FALSE)** stops data-change callbacks to the client (4.5.6.5); completions still arrive.
- **Cache:** reads from the facade's last values follow with link-loss handling (WP-2.8). Until then cache reads stay relayed, which Part 2, 5.4 allows.

## Scope

1. **Group object:** IOPCAsyncIO2 (Read, Write, Refresh2, Cancel2, SetEnable, GetEnable) and the connection point for IOPCDataCallback.
2. **Session:** routing of DATA_CHANGE, READ_COMPLETE, WRITE_COMPLETE and CANCEL_COMPLETE to the group's sink on the client's callback thread, with handles translated back to the client's own.
3. **Test simulation server:** `Control.Burst` (write N: N updates 1..N on `Burst.Int4`, as fast as possible) for TC-309.
4. **Tests:** TC-308 and TC-309 in loop-back.

## Sub-tasks

1. Brief and progress.
2. Facade asynchronous I/O and callbacks; test simulation server burst.
3. TC-308, TC-309; full run; merge.
