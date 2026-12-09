# WP-2.7 — Discovery of installed OPC servers (M-08)

- **Phase:** 2, under the owner exception ADR-0018. **Requirement:** TUN-005. **Branch:** `wp/2.7-discovery`. **Depends on:** WP-2.1.
- **Acceptance (Part 3, 3.3):** "The list equals what a reference OPC client shows on the same computer."

## Approach

- **Source:** reference clients find local servers through OPCEnum, whose interface (IOPCServerList) belongs to the OPC Common specification, which is not to hand. OPCEnum itself reads the component categories that servers register under (DA 2.05a 5.1). Discovery reads them directly, through the Windows Component Categories Manager:
  - CATID_OPCDAServer10 and CATID_OPCDAServer20;
  - for each class: ProgID, description, and the versions it registered.
- **Safety:** listing never starts a server.
- **Over the link:** LIST_SERVERS (request) and SERVER_LIST (response), answered by the server-side node.
  - Each entry says whether the server is exposed on that link.
  - Listing is information only: access is governed by the exposure list (SEC-005, WP-3.1).
- **Test simulation server:** registers itself under CATID_OPCDAServer20, as a real server does (5.1).

## Tests

- The local list contains the test simulation server, with version 2.0. It matches the Component Categories Manager's own list, read independently.
- Over the link, the list equals the server-side node's local list, with the exposed flag set for the exposed server.
- **Owner:** compare the list with the reference client on the build laptop (the acceptance wording). A small command prints the list: `spancom servers` (local).

## Sub-tasks

1. Brief and progress.
2. Discovery, LIST_SERVERS, `spancom servers`; tests; full run; merge.
