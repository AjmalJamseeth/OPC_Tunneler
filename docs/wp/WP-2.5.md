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
