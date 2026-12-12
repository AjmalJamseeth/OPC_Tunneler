# WP-4.5 — Status items under a configurable branch

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-11 (diagnostics), served by M-06 (facade). **Requirement:** DGN-001.
- **Branch:** `wp/4.5-status-items`. **Depends on:** WP-2.5.
- **Acceptance (Part 3, 4.5):** **TC-504**: link cut and restored; link state, reconnect count and round-trip time change accordingly.

## What changes, in plain words

Every OPC server that the client-side node offers locally (each remote) shows an extra branch, by default `_SpanCOM` (the remote's `status_branch`; empty switches it off). An OPC client can browse it, add its items to groups, read them and subscribe to them like any other item. They are answered by the client-side node itself, so they keep working while the link is down: that is when they matter most. They are never sent to the real server and cannot be written.

| Item | Type | Meaning |
|---|---|---|
| `_SpanCOM.LinkState` | text | `up`, `connecting`, `down`, … as in `spancom check link` |
| `_SpanCOM.LinkUp` | Boolean | true while the link is up |
| `_SpanCOM.RoundTripMs` | 4-byte integer | last measured keep-alive round trip, ms; -1 while the link is down |
| `_SpanCOM.LastError` | text | the link's last error, empty when none |
| `_SpanCOM.ReconnectCount` | 4-byte integer | times the link came up again since the service started |
| `_SpanCOM.UpTimeS` | 4-byte integer | seconds since the link last came up; 0 while down |
| `_SpanCOM.PeerName` | text | the server-side node's name |
| `_SpanCOM.PeerVersion` | text | the server-side node's program version |
| `_SpanCOM.QueueDepth` | 4-byte integer | bytes waiting to be sent on the link |
| `_SpanCOM.UpdateRate` | 4-byte integer | data changes received from the server side in the last second |
| `_SpanCOM.ClockOffsetMs` | 4-byte integer | the peer's clock minus this computer's, ms (REL-010) |
| `_SpanCOM.BufferFill` | 4-byte integer | values received since the link last came up that had waited in the store-and-forward buffer (timestamps older than the reconnection) |
| `_SpanCOM.LicenceState` | text | `not checked` until the licence package (Phase 5) |

Quality is always good: the items describe the tunnel, which the node always knows. Timestamps are this computer's time at the change. A subscribed status item is sent when its value changes, at the group's update rate, like a real item.

The item IDs are the branch name, a dot and the item name. A real item that happens to start with the branch name and a dot is hidden behind the status item of the same name; this is why the branch is configurable (DGN-001).

Decisions: ADR-0037 (*provisional*): the item list and types above; "update rate" read as changes received per second; "buffer fill" read on the client side as the buffered values received since the last reconnection, because the buffer itself is on the server side; licence state a placeholder until the licence package.

## Tests (written first)

- `facade.status_items_browse`: the branch appears at the root of the browse tree next to the real server's branches; inside it, the 13 items; `GetItemID` gives the full ID; with the branch switched off, no branch.
- `facade.status_items_read_and_add`: added to a group together with real items, the status items get their own handles, the real items still work; synchronous read from cache and device; asynchronous read and refresh; writes refused with `OPC_E_BADRIGHTS`; item properties (type, value, quality, timestamp, rights read-only); the item enumerator lists them.
- `facade.status_items_validate_and_remove`: validate, set active, set client handles, set data types (converted as for real items), remove.
- `service.status_items_through_host`: two nodes; through the client-side node's local server, `_SpanCOM.PeerName` reads the server-side node's name and `_SpanCOM.LinkState` reads `up` (the default branch from the configuration).
- `facade.tc504_status_items_follow_link` (acceptance): a subscription to LinkState, LinkUp, ReconnectCount and RoundTripMs; the link is cut (the relay used by the link tests): LinkState and LinkUp change to down and RoundTripMs to -1 within the detection time; the link comes back: LinkUp true, ReconnectCount one higher, RoundTripMs 0 or more again.

## Sub-tasks

1. Brief, ADR-0037, progress.
2. Tests with the status source and branch in place but no items (the tests fail).
3. The status source: a snapshot of the link, mux and facade counters (M-11).
4. Items in groups: add, validate, remove, state, client handles, data types, enumerator.
5. Reads (sync, async, refresh), writes refused, subscriptions with OnDataChange.
6. Browse and properties.
7. Host wiring: each remote's branch from the configuration.
8. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build; status source, `create_factory` with a branch, and the item list as empty functions): `0% tests passed, 4 tests failed out of 4`.
- **Sub-task 3, status source:** `status_of` (link and channel layer), the item list, and two facade counters (data changes per second; buffered values since the link came up). Facade tests touched by the change still pass (`server_object_loopback`, TC-303 to TC-306, TC-408: 3/3).
- **Sub-tasks 4 to 6, the status items in groups, reads, subscriptions, browse and properties** (written together and committed as one step). Each group call splits its handles: status items are answered by the facade, the rest are relayed as before, and the results are merged in the client's order; a group without status items takes exactly the old path. One timer thread for all groups sends changed status items at each group's update rate. A link loss reports bad quality only for real items. In the modern build: `100% tests passed, 0 tests failed out of 4` for the new tests, and all facade tests `100% tests passed, 0 tests failed out of 30`. TC-504 output:

  ```
  before: LinkUp -1, LinkState up, ReconnectCount 0, RoundTripMs 1
  cut: after 1484 ms LinkUp 0, LinkState waiting, RoundTripMs -1
  restored: LinkUp -1, LinkState up, ReconnectCount 1, RoundTripMs 0
  ```
  (-1 and 0 are how a Boolean prints as a number: true and false.)
- **Sub-task 7, host wiring:** each remote's factory gets its `status_branch`, and the facade reads the link and its channel layer. Test first: `service.status_items_through_host` failed (AddItems refused, no branch); with the wiring: `through node B: PeerName node-a, LinkState up`, and service and command-line tests `100% tests passed, 0 tests failed out of 25`.
- **Sub-task 8, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        99% tests passed, 4 tests failed out of 342
                 peer.conformance_oversized_frame, _bad_sequence, _truncated_hello, _unknown_response (SEGFAULT)
  ```
  Each of the four could not connect: `Windows error 10048: Only one usage of each socket address ... is normally permitted` — the laptop had run out of local ports after the fuzz tests just before (thousands of connections in seconds). The test helper then used the missing connection (an old weakness of that test, not of the product; noted for a later fix). Run again alone: `100% tests passed, 0 tests failed out of 4`. The rest of the run, repeated from the legacy build on:
  ```
  legacy:       100% tests passed, 0 tests failed out of 342
  modern:       100% tests passed, 0 tests failed out of 342
  modern-asan:  100% tests passed, 0 tests failed out of 342
  legacy-analyze / modern-analyze: facade.cpp(1674): warning C6011: Dereferencing NULL pointer 'sr'
  ```
  The analysis finding was in the new merge of item results; a null check now guards it, and one analyser false positive in the new test is suppressed as elsewhere in that file. Afterwards: all three analysis builds clean; facade and status tests `100% tests passed, 0 tests failed out of 31` in legacy, modern and AddressSanitizer.

## Result

Done. DGN-001 holds; TC-504 passes. Decision ADR-0037 (*provisional*).
