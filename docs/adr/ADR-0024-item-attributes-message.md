# ADR-0024 — AJTP message ITEM_ATTRIBUTES for the item enumerator

- **Date:** 9 December 2026. **Work package:** WP-2.12. **Status:** *provisional*.

## Context

`IOPCItemMgt::CreateEnumerator` (DA 2.05a 4.5.2.7) returns each item's attributes (6.7.4), including engineering-unit type and information that only the real server knows. Part 2, Appendix B has no message for it. The facade knows the rest from AddItems, but not the engineering units.

## Decision

AJTP gets one request and its response in the item range:
- ITEM_ATTRIBUTES (0x050F): the server group;
- ITEM_ATTRIBUTES_RESULT (0x0510): the result, and each item's access path, item ID, active flag, client handle, access rights, blob, requested and canonical types, EU type and EU information.

The connector reads the real group's enumerator. The facade puts the client's handles and its own server handles in place of the remote ones. Every count, string and blob is checked against the codec limits (NFR-004), and the message is in the fuzz corpus. Documented in `docs/protocol/AJTP.md`, section 5 and 6c.

## Alternatives considered

- **Build the attributes in the facade, and get EU type and information as item properties 7 and 8 (GET_PROPERTIES).** That needs no new message, but one round trip per item. It also depends on the server offering those properties, and differs from a direct connection where a server fills the enumerator but not the properties.

## Owner

A protocol addition inside the existing ranges; no behaviour changes for anything else. For information. It is recorded because Part 2, Appendix B lists the message codes.
