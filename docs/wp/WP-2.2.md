# WP-2.2 — Facade skeleton (M-06)

- **Phase:** 2, under the owner exception ADR-0018. **Module:** M-06, plus the role wiring in M-01. **Requirements:** TUN-004, DA-001, SEC-009; and TUN-001 in the host (roles).
- **Branch:** `wp/2.2-facade-skeleton`. **Depends on:** WP-2.1, WP-2.11.
- **Acceptance (Part 3, 3.3):**
  - TC-301 "Registration — the ProgID appears in a reference client's server list; removing the exposure removes it";
  - TC-302 "Activation — client connects while the service is stopped: COM starts the service; connection succeeds".

## Sources (cited in `tests/citations/da-2.05a.md`)

- **DA 2.05a, 4.2.1 (page 17):** the interfaces a version 2.0 server must provide.
  - Server object, required: IOPCServer, IOPCCommon, IConnectionPointContainer, IOPCItemProperties. Optional: IOPCServerPublicGroups, IOPCBrowseServerAddressSpace.
  - Group object, required: IOPCItemMgt, IOPCGroupStateMgt, IOPCSyncIO, IOPCAsyncIO2, IConnectionPointContainer. Optional: IOPCPublicGroupStateMgt.
  - IOPCAsyncIO and IDataObject belong to version 1.0 only (DA-008, R2).

  This confirms the list of DA-001 (its **[confirm]** is closed).
- **DA 2.05a, 5.1 and 5.2 (page 148):** the categories, and the minimum registry entries:
  - ProgID key with description, CLSID and OPC subkeys, and `OPC\Vendor` (optional);
  - CLSID key with description and ProgID subkey;
  - at least one of `LocalServer32` / `InprocServer32`.

## Scope

1. **Registration** (`src/facade/registration`), per remote server made available (config `remotes`):
   - **Class identifier:** derived from the node and the local ProgID, so it stays the same across restarts and reinstalls.
   - **ProgID and CLSID keys** as in section 5.2. The ProgID defaults to the remote one; an alias may be set (TUN-004).
   - **Category:** CATID_OPCDAServer20 (5.1).
   - **AppID:**
     - service mode: `LocalService` = the service, and `LocalServer32` = the program;
     - console and test mode: only `LocalServer32` = the program with its data folder, registered for the current user (no administrator rights).
   - **Local only (SEC-009):** the AppID's launch and access permissions allow local activation and local calls only, for interactive and service accounts, SYSTEM and Administrators.
   - **Removal:** everything is removed when the remote is removed or the service is uninstalled.
2. **Facade server object** (`src/facade`):
   - **Class factory:** one per remote. A server object per client connection; free-threaded.
   - **Session:** OPEN over the client-side link on a channel of its own, through M-05 only (never M-07).
   - **Interfaces:** QueryInterface answers every interface of the required set above.
   - **Implemented now:**
     - IOPCCommon (locale, client name);
     - IOPCServer::GetStatus (from the remote server through STATUS);
     - IOPCServer::GetErrorString;
     - IConnectionPointContainer for IOPCShutdown, fed by SHUTDOWN_NOTICE and by the loss of the session.
   - **Groups** (AddGroup and the group object) are WP-2.3; until then those methods return E_NOTIMPL. **Browse and properties** are WP-2.5. **Public groups** return E_NOTIMPL by design (DA-010).
3. **Roles in the host** (TUN-001):
   - server-side: a connector on each link, serving the exposures configured for it;
   - client-side: a facade for each configured remote; registration at start, class objects registered with COM, removed at stop;
   - both: both on the same node, meeting only through links (M-06 and M-07 never call each other).
4. **Tests:**
   - registration content, category membership through the Component Categories Manager, removal;
   - end to end with two `spancom console` processes (server side with the test simulation server, client side with a remote under an alias), and a test client that connects to the alias by ProgID and reads the remote server's status through the tunnel.
5. **Owner, administrator:** `tests/facade/run-as-admin.cmd`:
   - TC-301: machine-wide registration seen by OPCEnum, the list a reference client shows; removal removes it;
   - TC-302: the service stopped, a client connects, COM starts the service.

## Sub-tasks

1. Brief, citations, progress.
2. Registration and its tests.
3. Facade server object, class factory, session over the link; tests in loop-back.
4. Roles in the host; end-to-end test with two console processes.
5. Administrator script (TC-301, TC-302); full run; merge.
