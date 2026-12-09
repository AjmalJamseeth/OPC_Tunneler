# ADR-0023 — Public groups: interfaces absent

- **Date:** 9 December 2026. **Work package:** WP-2.12. **Status:** *provisional*.

## Context

DA-010: "Public groups are not supported. The calls return 'not implemented'." DA 2.05a 4.2.1 marks `IOPCServerPublicGroups` (server object) and `IOPCPublicGroupStateMgt` (group object) as optional. A client finds out whether an optional interface exists by asking for it (QueryInterface).

## Decision

- The facade does not offer the two public-group interfaces: QueryInterface returns E_NOINTERFACE, so the client cannot make a public-group call at all.
- `IOPCServer::CreateGroupEnumerator` for public groups returns an empty enumerator with S_FALSE ("nothing to enumerate", 4.4.4.6).
- The manual states that public groups are not supported (DA-010).

## Alternatives considered

- **Offer the interfaces and return E_NOTIMPL from every method.** This follows the wording of DA-010 literally. But a client that checks for the interface would conclude that public groups are supported, then fail later on each call. Leaving the interface out is how DA 2.05a lets a server say that an optional feature is absent.

## Owner

This reads DA-010 as "public groups are not available", not literally "each call returns E_NOTIMPL". Please confirm, or ask for the literal version. Either way is a small change.
