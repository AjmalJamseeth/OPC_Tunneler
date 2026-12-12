# ADR-0037 — Status items: which items, their types, and where they are answered

- **Date:** 12 December 2026. **Work package:** WP-4.5. **Status:** *provisional*.

## Context

DGN-001 (Part 2, 4.8): "Status items appear to OPC clients under a reserved branch in each proxied server (the branch name is configurable and can be disabled): link state, round-trip time, last error, reconnect count, up-time, peer name and version, queue depth, update rate, clock difference, buffer fill, licence state." Names, data types and the meaning of "update rate" and "buffer fill" are not given. The configuration already holds `remotes[].status_branch`, default `_SpanCOM` (Part 2, Appendix C shows another default name in its example; the product name decided in ADR-0003 is used).

## Decision

1. **Answered by the client-side node (the facade)**, never sent to the real server, so that they work while the link is down.
2. **Items:** `LinkState` (VT_BSTR), `LinkUp` (VT_BOOL, added so that alarms need no text compare), `RoundTripMs`, `ReconnectCount`, `UpTimeS`, `QueueDepth`, `UpdateRate`, `ClockOffsetMs`, `BufferFill` (VT_I4), `LastError`, `PeerName`, `PeerVersion`, `LicenceState` (VT_BSTR). Read-only (OPC_READABLE); a write gives OPC_E_BADRIGHTS (DA 2.05a, IOPCSyncIO::Write errors).
3. **Update rate** is the number of data changes received from the server side in the last second (what an engineer compares against expectations). **Buffer fill**, on the client side, is the number of values received since the link last came up whose timestamps are older than that moment: the values that waited in the store-and-forward buffer. The buffer itself lives on the server side, and its level is not carried by the protocol; buffered values arrive as ordinary data changes with their original timestamps (ADR-0031). **Licence state** reads `not checked` until the licence package.
4. **RoundTripMs** is -1 while the link is down (a measured round trip on one computer is often 0 ms, so 0 cannot mean "down"). **QueueDepth** is in bytes, as the channel layer counts it.
5. **Quality** always good; **timestamp** the local time of the last change of that item.
6. **Name clash:** a real item ID starting with `<branch>.` and naming a status item is shadowed; the branch can be renamed or switched off (empty) per remote.

## Alternatives considered

- **Server-side items (in the connector).** Not taken: they would vanish exactly when the link breaks.
- **Carrying the server-side buffer level in a new message.** Deferred: a protocol addition for one number; can come with the acknowledgement work of ADR-0031.

## Consequences

Every group method of the facade handles two kinds of item: real ones (relayed to the server side) and status ones (answered locally). The facade already gives clients its own item handles, so a status item is an item record marked as local, with no handle on the server side; replays after a link break skip it.

## Owner

For information. Say if your SCADA expects other names or types (for example an integer link state instead of text), or a different default branch name.
