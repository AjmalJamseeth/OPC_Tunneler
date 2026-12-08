# WP-2.1 — DA connector (M-07)

- **Phase:** 2, under the owner exception ADR-0018.
- **Module:** M-07, with a part of M-05 (the session messages).
- **Requirements:** none closed alone. It prepares DA-001 to DA-007, TUN-006 and REL-005 for WP-2.2 to WP-2.9.
- **Branch:** `wp/2.1-da-connector`. **Depends on:** WP-1.7, WP-2.11.
- **Acceptance (Part 3, 3.3):** "Reads, writes and subscriptions against both simulation servers from a scripted peer."

## Sources

- **OPC DA 2.05a specification** (owner's copy, outside the repository: `D:\Dev\OPC_specs`). Interfaces and identifiers from Appendix B; error codes from Appendix A; behaviour from sections 4.2 to 4.6 and 6.
- **IOPCCommon and IOPCShutdown** (OPC Common): methods as described in DA 2.05a sections 4.4.3 and 4.6.2. Identifiers as registered by the OPC Core Components on the build laptop.
- **DA 3.0:** not yet available (VR-1). DA 3.0 is WP-2.6.

Every definition and expected result taken from these sources is cited in `tests/citations/da-2.05a.md` (section, page). No specification text is copied (CLAUDE.md).

## Scope

1. **OPC DA definitions** (`src/opc/`): the custom interfaces, structures, constants and error codes of DA 2.05a, transcribed as C++ declarations (ADR-0020).
2. **Test simulation server** (`tests/opcsim/`, not shipped). A local COM server, registered for the current user (no administrator rights needed), implementing the DA 2.05a custom interface for a small address space: static, changing and writable items of each data type, and one item that hangs on command (Part 3, 4.1 "a simulation server that can hang on command"). It stands in for the two third-party simulation servers of WP-0.4 until they exist. The acceptance with third-party servers is repeated then.
3. **Session messages** (M-05, ADR-0012 continued): connect to a server, add group, add items, remove, read, write, refresh, data change, server status, and disconnect. Defined in `docs/protocol/AJTP.md` and in the codec, with limits on every count.
4. **Connector** (M-07):
   - local activation of real servers;
   - groups and items, with handle maps;
   - synchronous read and write;
   - subscriptions through IOPCDataCallback, falling back to IOPCAsyncIO2 refresh where needed;
   - IOPCShutdown;
   - every COM call made on the connector's own threads, never under a lock and never on the link's threads (ADR-0016).
5. **Tests:**
   - the connector against the test simulation server, directly;
   - then from a scripted peer over a real link (acceptance).

## Safety rule (owner, 8 December 2026)

Never use the gateways to real devices on the build laptop as test partners: the device-gateway servers, RSLinx and the like. Automated tests use only the project's own test simulation server.

A third-party server is used only after the owner has confirmed it by name. "National Instruments.OPCDemo" is registered on the laptop and looks like a demonstration server; it is proposed to the owner, not used.

## Not in this package

- Browse and properties: WP-2.5.
- DA 3.0: WP-2.6.
- Hang guard and server supervision: WP-2.9. This package only proves that a hanging call does not stop other servers' calls.
- The facade: WP-2.2.

## Sub-tasks

1. Brief, ADR-0020 and progress entry.
2. OPC DA definitions and citations; a test checks every identifier and method count against the Core Components' registration.
3. Test simulation server: activation, groups, items, synchronous read and write.
4. Test simulation server: subscriptions (IOPCDataCallback), IOPCAsyncIO2, shutdown, hang on command.
5. Session messages: protocol description, codec, limits; fuzz target.
6. Connector: activation, groups, items, read, write, subscriptions; tests against the test simulation server.
7. Connector behind a link, driven by a scripted peer (acceptance); full run; merge.
