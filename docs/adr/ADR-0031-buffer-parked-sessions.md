# ADR-0031 — Store-and-forward by parking the plant-side session

- **Date:** 11 December 2026. **Work package:** WP-3.3. **Status:** *provisional*.

## Context

REL-006 and Part 2, 5.8: while the link is down, the server-side node keeps the subscription updates of a buffered exposure, and delivers them in order with their original timestamps after the reconnection. Until now the plant side ends every session at a link loss, and the client side rebuilds it afterwards (TUN-006, WP-2.8): the real server's groups, and with them the subscriptions, are gone during the break.

## Decision

- For a buffered exposure, the plant side **keeps the session through the break** ("parked"): the groups stay subscribed, and their data changes go into the session's buffer instead of over the link.
- The client side's rebuild is unchanged. The plant side recognises it:
  - an OPEN on the same channel for the same exposure takes the parked session up again;
  - ADD_GROUP and ADD_ITEMS for groups and items it already has return their existing handles.
- The buffered changes go out before the client side's first REFRESH after the rebuild, then live data continue.
- Only subscription data is buffered. Writes, asynchronous calls and their completions are not (REL-004, D7).
- A parked session that is not taken up again soon after the link returns (a call time-out plus 30 s) is ended normally. So is one whose buffer has stayed full for 10 minutes: its client is probably gone, and the real server should not be held without need.
- A group the client removed during the break (the facade removes it locally) is not replayed. It stays in the parked session until the session ends.

## Limit: the detection window

The plant side learns of a break only when the link's keep-alive detects it (keep-alive interval × missed answers, a few seconds). Data changes sent in that window go into the broken connection and are lost: they are not in the buffer. The buffer therefore holds every change from the moment the break is detected. TC-409 asks for every change of the cut. That needs the client side to acknowledge what it has received, so that the plant side can keep and send again what was not acknowledged: a protocol addition, proposed for a later work package. Until then, the test checks every change from the detection on, and the loss in the window is reported.

## Alternatives considered

- **A separate buffering subscription on the plant side, independent of the client's groups.** It would need its own item list in the configuration, and Part 2, 5.8 says the buffer does not create subscriptions by itself.
- **Buffer on the client side.** It cannot: with the link down, the client side receives nothing.

## Owner

For information. The buffer stays off by default (Part 2, 5.8: advised for data-logging clients only).
