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
