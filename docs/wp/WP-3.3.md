# WP-3.3 — Store-and-forward buffer

- **Phase:** 3, under the owner exception ADR-0027. **Module:** M-10 (buffer), in M-07 (connector). **Requirement:** REL-006; Part 2, 5.8.
- **Branch:** `wp/3.3-buffer`. **Depends on:** WP-2.8.
- **Acceptance (Part 3, 3.4):**
  - TC-409: a 5-minute cut at 100 changes per second, buffer on → all 30 000 changes delivered in order with their original timestamps, then live data;
  - TC-410: a cut longer than the buffer holds → the oldest changes dropped; the dropped count shown and audited.

## What changes, in plain words

Today the plant side ends its sessions when the link breaks, and the client side builds them again afterwards (TUN-006). For an exposure with the buffer switched on (`exposures[].buffer`, off by default, Part 2, 5.8), the plant side now keeps the session through the break ("parked"):
- the real server's groups stay subscribed;
- their data changes go into the buffer instead of over the link.

When the client side rebuilds the session after the reconnection:
- the parked session is taken up again, with the same groups and items;
- the buffered changes are delivered first, in order, with their original timestamps;
- then live data resume.

## Design (ADR-0031, *provisional*)

1. **Buffer (`src/connector/buffer.*`)**, one per parked session:
   - entries are subscription data changes, each item with its value, quality and original timestamp;
   - a memory part (up to 4 MiB); when that is full, the oldest entries move to a disk file in the data folder;
   - a total limit from the configuration (`buffer.max_mb`, 1 to 4096 MiB);
   - **overflow:** the oldest entries are dropped and counted (Part 2, 5.8);
   - lengths are checked when entries are read back from the file.
2. **Parking:**
   - on link loss, a session whose exposure has the buffer on, and which has at least one active group, is parked instead of ended;
   - the buffer does not create subscriptions by itself (Part 2, 5.8);
   - writes and other calls are not kept: nothing but subscription data is buffered (REL-004);
   - a parked session not taken up again within a call time-out and 30 s after the link comes back, or one whose buffer has been full for 10 minutes, is ended normally.
3. **Taking it up again:**
   - an OPEN on the parked session's channel, for the same exposure, takes it up and answers with the current server status;
   - the replayed ADD_GROUP for a group it already has (same client group handle) gets the existing group handle, with the settings updated;
   - the replayed ADD_ITEMS for items it already has (same client handles) get their existing handles and results;
   - the buffered changes are sent before the first REFRESH the client side sends after the rebuild, so history comes before live data;
   - with the buffer emptied, the session runs as before.
4. **Status and audit:**
   - the connector counts buffered entries and dropped entries (`Connector::buffer_stats`), for the status items (WP-4.x);
   - each outage with drops gets one audit record when the session is taken up again (or ended): exposure, dropped count, delivered count.

## Tests

- `buffer.*`: memory and disk parts, order across both, the limit and drop-oldest, reading back a damaged file safely.
- **TC-409:** through a real link with the fault relay, a burst of changes at 100 per second during a cut. The suite uses a 30-second cut (3 000 changes). The 5-minute, 30 000-change run is a manual test (`tests/facade/run-buffer-5min.cmd`), as TC-315's hour run is. All changes arrive in order, with their original timestamps, then live values.
- **TC-410:** a small limit and a long cut: the oldest are dropped, the count is right and is audited, the newest arrive in order.
- Writes during a cut on a buffered exposure are still refused at once (TC-403 unchanged).

## Files allowed to change

`src/connector/**`, `src/service/host.cpp`, `src/facade/**` (only if the rebuild needs it), `tests/opc/**`, `tests/facade/**`, `tests/opcsim/**`, `docs/**`.

## Sub-tasks

1. Brief, ADR-0031, progress.
2. The buffer and its tests.
3. Parking and taking up again in the connector; host wiring.
4. TC-409, TC-410; the 5-minute manual run.
5. Full run; merge.
