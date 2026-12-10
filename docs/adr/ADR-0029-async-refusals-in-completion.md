# ADR-0029 — Items refused by a rule in an asynchronous write are reported in its completion

- **Date:** 11 December 2026. **Work package:** WP-3.1. **Status:** *provisional*.

## Context

In DA 2.05a, IOPCAsyncIO2::Write returns a per-item error array at once. Items that fail there get no entry in the later OnWriteComplete. In the tunnel, ASYNC_WRITE is a message: the facade returns at once, without waiting for the server-side node. The item rules (SEC-007) are checked on the server-side node, so the facade cannot know a refusal at the moment the client's call returns. The same gap exists for other immediate per-item errors of asynchronous calls (review 2.13, N-05).

## Decision

- Items of an asynchronous write that the write rule refuses are never sent to the real server.
- They are added to the call's completion (OnWriteComplete) with TUNNEL_E_RULE_DENIED, together with the real server's results for the other items. The master error is then S_FALSE.
- If every item is refused, the server-side node sends the completion itself, and the real server is not called.
- The client therefore gets exactly one completion, with a result for every item it sent.

## Alternatives considered

- **Refuse the whole asynchronous write when any item is refused.** Simple, but it breaks TC-210 ("mixed calls return per-item results"), and it stops allowed items for no reason.
- **Make ASYNC_WRITE a request with an immediate per-item answer.** This matches DA exactly, but costs a round trip before the client's call returns. It may come with the N-05 work (WP-3.x or a later protocol revision); this decision can then be replaced without changing the rules.

## Owner

For information. A client sees the refusal in the completion instead of in the call's own result.
