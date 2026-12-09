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

## Result (9 December 2026)

`build.cmd full`, first run after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 257
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 257
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 257
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

**Test `facade.wp27_discovery_local_and_over_link`:** the test simulation server is listed locally with DA 2.0 and its description. Over the link, the list equals the server-side node's local list item by item, and the test server is marked exposed.

**Found and changed during the package:**
- The first version used the Component Categories Manager. In the 64-bit build it found only the test server: the manager shows a process only its own registry view, and the OPC servers on the build laptop are 32-bit.
- Discovery now reads the category registrations from both machine views and from the current user's classes, and marks the view in each entry.
- On the build laptop, `spancom servers` lists 30 DA servers in 0.6 s, the same 30 in the legacy (32-bit) and the modern (64-bit) build.
- Listing starts no server.

**Owner check (acceptance wording):** compare `spancom servers` with the server list of the reference client on the same computer. The list may be longer than a 32-bit client's when 64-bit servers are installed; those are marked "64-bit".
