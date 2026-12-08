# ADR-0016 — Shared I/O pool and one timer thread instead of one protocol thread per link

- **Date:** 8 December 2026. **Work package:** WP-1.2 and WP-1.5 (design), recorded in WP-1.9 (review note R-16). **Status:** *provisional*.

## Context

Part 2, 6.4 lists the threads of the service, including "one protocol thread per link". The links built in WP-1.2 to WP-1.7 have no thread of their own:

- received data is decoded and handled on the shared I/O pool (completion ports), at most one callback at a time per connection;
- keep-alives, loss detection, handshake time-outs and reconnect delays run on one shared timer thread;
- each dialing link has a short-lived thread for name lookup and connect only.

The independent review (WP-1.9, R-16) noted that no decision record covers this.

## Decision

Links use the shared I/O pool and the shared timer thread. Two rules follow, now stated in `link.h` and `mux.h`:

1. **Handlers must not block.** Link and Mux handlers, and request completions, run on these shared threads, under the link's callback lock. A handler that blocks (a COM call, a disk write, a wait) delays keep-alives on every link, and reading on its own link; the peer then declares the link lost.
2. **M-06 and M-07 (Phase 2) hand work to their own threads.** These are the COM apartment pool and the connector pool named in Part 2, 6.4.

The intent of 6.4 is kept: per-link order, and no lock held across COM or the network.

## Evidence

- The Phase 1 tests run many links concurrently in one process, with the keep-alive at 250 ms, and show no false link loss: `link.*`, `mux.*`, `peer.*` (including 25 rounds of connection replacement under traffic in `peer.r03_replacement_keeps_order`) and `link.tc106_detection_2s`.
- The review (R-16) found the design sound, provided the rule "handlers must not block" is followed.

## Alternatives considered

- **One thread per link, as written.** It adds a thread and a queue hop for every received message, and makes cross-link timers harder. It brings no ordering guarantee that the per-connection serialisation does not already give.

## Consequences

Phase 2 must not do blocking work in a link or Mux handler. Code review of M-06 and M-07 checks this.

## Owner

A deviation in the internal design from Part 2, 6.4. No visible behaviour changes. You are told; no decision is needed unless you want the original design.
