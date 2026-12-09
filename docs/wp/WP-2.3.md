# WP-2.3 — Groups, items, synchronous I/O in the facade (M-06)

- **Phase:** 2, under the owner exception ADR-0018. **Requirements:** DA-006, DA-007.
- **Branch:** `wp/2.3-groups-items`. **Depends on:** WP-2.2.
- **Acceptance (Part 3, 3.3):** TC-303 to TC-307.
  - TC-303 groups, TC-304 items, TC-305 synchronous read, TC-306 synchronous write: per-item results "equal to a direct connection";
  - TC-307: 50 000 items, handles never confused across sessions.

## Rules (Part 2, 5.4; DA 2.05a; citations in `tests/citations/da-2.05a.md`)

- **Handles:** the client gets the facade's own server handles for groups and items. They map to the remote ones, and a remote handle never reaches the client.
- **Results:** call results and per-item results pass through unchanged (DA-007). The facade adds its own codes only for its own failures: a handle it does not know (OPC_E_INVALIDHANDLE, as the server would answer), or the link being down.
- **Group settings:** update rate, deadband, time bias and locale are passed to the server, and its revised values are returned (DA-006).
- **Cache reads:** "answered from the facade's last values when the group is active and subscribed; otherwise relayed". Subscriptions are WP-2.4, so in this package every read is relayed. A device read is always relayed.
- **Writes:** always relayed; refused locally when the link is down (REL-004).

## Scope

1. **Group object** with the required interfaces (DA 4.2.1): IOPCItemMgt, IOPCGroupStateMgt, IOPCSyncIO, IOPCAsyncIO2 and IConnectionPointContainer.
   - Asynchronous I/O and callbacks are WP-2.4; those methods return E_NOTIMPL until then.
   - The item enumerator and CloneGroup are completed in WP-2.12 (conformance).
2. **Server object:** AddGroup, GetGroupByName and RemoveGroup.
3. **Connector:** VALIDATE_ITEMS (IOPCItemMgt::ValidateItems).
4. **Tests:**
   - TC-303 to TC-306 as equality tests: the same client calls against the test simulation server directly and through the tunnel (facade, link, connector), with the results compared item by item;
   - TC-307 with 50 000 items in two sessions.

## Sub-tasks

1. Brief and progress (also: WP-2.6 parked).
2. Connector: VALIDATE_ITEMS. Facade: group object, AddGroup, GetGroupByName, RemoveGroup, item management with handle maps, synchronous read and write.
3. Equality tests TC-303 to TC-306; TC-307.
4. Full run; merge.

## Result (9 December 2026)

`build.cmd full`, after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 252
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 252
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 252
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

**TC-303 to TC-306 (`facade.tc303_to_tc306_equal_to_direct`):** every line of the transcript was the same directly and through the tunnel. Among them:

- `AddGroup rate 10: 0004000D revised 100`;
- `AddGroup duplicate name: C004000C`;
- `GetState: 00000000 rate 100 active 1 name eq client 7 handle matches 1`;
- `SetState rate 2000: 00000000 revised 2000`;
- `AddItems: 00000001 [00000000 vt3 r1] [00000000 vt3 r3] [C0040007 vt0 r0] [C0040008 vt0 r0] [00000000 vt3 r1]` (valid, valid, unknown, invalid, duplicate);
- `ValidateItems: 00000001 [00000000 vt5] [C0040007 vt0]`;
- device and cache reads, with one item made inactive;
- `Write: 00000001 [00000000] [C0040004] [C0040006]` (good, bad type, read-only), then the value read back;
- `RemoveItems: 00000001 [00000000] [C0040001]`;
- `RemoveGroup: 00000000`.

Timestamps were not compared: the two runs use separate server instances. The tunnel carries timestamps unchanged; that is covered by the codec round trip of WP-1.4.

**TC-307:**
- modern build: `session 1: 25000 items added and read back in 156 ms; client handles wrong: 0`, and the same for session 2;
- AddressSanitizer build: 11.8 s for one session, also with no handle wrong.

**Found and fixed:** the connector decoded each request on the link's thread. With 25 000 items in the AddressSanitizer build, this held up keep-alives until the link was declared lost (TC-307). Requests are now decoded on the session's thread (ADR-0016).

**Disclosed test changes:**
- WP-2.2's `facade.server_object_loopback` checked that AddGroup returned E_NOTIMPL, a placeholder that its brief said WP-2.3 would replace. It now checks that AddGroup and RemoveGroup succeed.
- In the new equality script, GetState was first called with some output pointers empty. Through COM's proxy (the direct run) that is refused before the server is called. The script now passes every pointer, as a client must.
- The test bench's call time-out was raised from 10 s to the product default of 30 s (Part 2, 5.6), for the AddressSanitizer build.

**Intermittent under load, recorded:**
- One full run failed `peer.fuzz_frames_over_tls` in the AddressSanitizer build: fewer than 50 TLS connections in 20 s, on a busy laptop. Run alone afterwards it made 85 and 82, as in WP-1.8 (86). The threshold was not changed.
- With TC-108 (WP-2.2), these are throughput and timing tests that dip when the laptop is busy; to be watched on the lab machines.
- Another full run stopped in static analysis on a VARIANT in the test server that was not initialized on every path. It was fixed.
- The final run above passed throughout.

**Still to come:** cache reads from the facade's last values, which need subscriptions (WP-2.4); the item enumerator and CloneGroup (WP-2.12).
