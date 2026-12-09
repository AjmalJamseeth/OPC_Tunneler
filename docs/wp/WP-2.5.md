# WP-2.5 — Browse and item properties (M-06, M-07)

- **Phase:** 2, under the owner exception ADR-0018. **Requirement:** DA-003. **Branch:** `wp/2.5-browse-properties`. **Depends on:** WP-2.3.
- **Acceptance (Part 3, 3.3):** TC-310 "Browse and properties — full address space of both simulation servers: identical tree and properties, including vendor properties" (equality).

## Rules (DA 2.05a 4.4.6, 4.4.8, Appendix D; citations in `tests/citations/da-2.05a.md`)

- **Browse position:** held by the real server per server object. The facade relays every call to the same session, so the position stays where the client put it.
- **Return codes:**
  - BrowseOPCItemIDs returns S_FALSE with an empty enumerator when there is nothing to enumerate;
  - BrowseAccessPaths may return E_NOTIMPL;
  - all results pass unchanged (DA-007).
- **Properties:**
  - properties 1 to 6 are the item's OPC data (canonical type, value, quality, timestamp, access rights, scan rate); 100 and up are recommended properties; vendor properties have higher IDs;
  - LookupItemIDs answers OPC_E_INVALID_PID for properties 1 to 6;
  - all results and values pass unchanged.
- **Optional interface (4.2.1):** IOPCBrowseServerAddressSpace is optional. The facade offers it only when the real server does. OPEN_ACK gains a field naming the real server's optional interfaces.
- **Cache:** the optional browse cache of Part 3 is not done here. Every call is relayed.

## Scope

1. **Protocol:**
   - BROWSE / BROWSE_RESULT carry the five browse operations;
   - GET_PROPERTIES / PROPERTIES carry the three property operations;
   - OPEN_ACK gains an interfaces field;
   - all with limits; fuzz seeds; AJTP 6c.
2. **Connector:** the browse and property calls on the real server.
3. **Facade:**
   - IOPCBrowseServerAddressSpace and IOPCItemProperties, with an IEnumString of its own;
   - IOPCBrowseServerAddressSpace is offered only when the real server has it.
4. **Test simulation server:** a hierarchical address space (branches Static, Writable, Ramp, Hang, Control, Burst), browsing with filters, the six standard properties, and one vendor property (5001).
5. **Test TC-310:**
   - the whole tree is walked directly and through the tunnel: branches, leaves, flat list, item IDs;
   - every item's properties are read the same way, vendor property included;
   - the two results are compared line by line.

## Sub-tasks

1. Brief and progress.
2. Protocol and codec; test simulation server browse and properties.
3. Connector and facade; TC-310; full run; merge.

## Result (9 December 2026)

`build.cmd full`, first run after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 256
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 256
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 256
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

**TC-310 (`facade.tc310_browse_and_properties_equal`):** `83 lines compared, 0 different`. The walk covered:

- the organization (hierarchical) and the branches `[Burst,Control,Hang,Ramp,Static,Writable]`;
- each branch's leaves and their full item IDs;
- flat listings, with name, type and access-right filters;
- the refused moves (up at the root, down to an unknown branch), and S_FALSE with an empty enumerator for leaves at the root;
- BrowseAccessPaths returning E_NOTIMPL;
- for every item: the available properties, their values (the vendor property 5001 and an unknown property ID included), and LookupItemIDs (OPC_E_INVALID_PID);
- the invalid and the unknown item.

Two values were compared by type only, because separate server instances naturally differ there: the item timestamp (property 4) and the moving ramp's value.

**Found and fixed:**
- **A crash after a session ended.** The connector kept the real server's browse and properties interfaces and released them only in the session's destructor, on another thread, after COM had ended on the session thread. It crashed the test program, but only when the test server had just been rebuilt; earlier rounds passed by luck. All interfaces are now released on the session thread.
- **Two static-analysis warnings** on server-filled arrays: suppressed at single lines, with the reason, as in WP-2.1.

**Protocol:** BROWSE, BROWSE_RESULT, GET_PROPERTIES, PROPERTIES; OPEN_ACK gained the interfaces field. The fuzz target covers them, with no findings.
