# ADR-0030 — The calling Windows account travels in WRITE and ASYNC_WRITE

- **Date:** 11 December 2026. **Work package:** WP-3.2. **Status:** *provisional*.

## Context

SEC-008 asks that every write be audited with the calling Windows account on the client node. The writes are carried out, and audited, on the server-side node, which does not know the client's account. Review 2.13 (note O-01) foresaw this.

## Decision

- WRITE and ASYNC_WRITE get one more field at the end: the account as text, `DOMAIN\user`, at most 512 bytes (UTF-8). It may be empty when the facade could not read it.
- The facade reads the account at each write from COM (the calling client), or uses its own process's account for calls from inside the process.
- The format changes before the first release, as ADR-0024 did. Both nodes of a link must run the same release; nodes of different builds are not supported before R1.
- The server-side node trusts the account as reported by the paired client node. It cannot check it: the two computers need not share a domain. The pairing (TLS with pinned certificates) makes sure the record comes from the paired node.

## Alternatives considered

- **Audit on the client node.** The account is known there. But the result, and whether the write was carried out, are known only on the server-side node, and the plant side is where the record is needed.
- **A session-level account at OPEN.** One OPC server object can be used by several threads, and in theory several identities. Per write is exact.

## Owner

For information.
