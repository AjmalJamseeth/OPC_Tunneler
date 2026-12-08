# WP-1.5 — Link state machine: handshake, versions, keep-alive, round-trip time, reconnect

- **Phase:** 1. **Module:** M-05 (Part 2, 6.5 and 6.6). **Requirements closed:** NET-002, REL-001. The link part of REL-003: automatic reconnection with increasing delay and spread; rebuilding sessions is Phase 2.
- **Branch:** `wp/1.5-link`. **Model:** Opus. **Depends on:** WP-1.3, WP-1.4.

## Scope

Built:

1. **Timer service** (`src/link/timer.h`): one thread running callbacks at their due time, with cancellation. It is used for keep-alives, detection and reconnect delays.
2. **Reconnect policy** (`src/link/reconnect.h`, Part 2, 5.6).
   - The delay starts at the first delay and doubles up to the maximum, with ±20 % random spread.
   - It returns to the first delay after the link has been up.
   - After an authentication failure the next delay is the maximum. Part 2, 6.6 says "never retry authentication failures faster than the maximum delay".
3. **Link** (`src/link/link.h`): the state machine of Part 2, 6.6: closed → connecting → handshaking → up → down → waiting → connecting …
   - **Dial mode:** dial, then TLS client, then HELLO exchange, then up. After a failure or a loss, wait for the reconnect delay and dial again.
   - **Listen mode:** accept, then TLS server, then HELLO exchange, then up. A new authenticated connection from the peer replaces an old one: the peer has seen the loss before this side did. The listening side never dials.
   - **HELLO exchange (NET-002, Part 2, 5.5 steps 3–4):**
     - Each side sends HELLO as soon as TLS is up, adopts the highest version in common, and answers with HELLO_ACK carrying that version and the agreed capabilities (bitwise AND).
     - The link is up when the peer's HELLO_ACK confirms the same version.
     - With no common version, each side sends ERROR `version.none`, naming both version lists in plain language, and closes. Both sides report that reason.
   - **Keep-alive (REL-001, Part 2, 5.6):**
     - Each side sends KEEPALIVE every interval. The peer answers with KEEPALIVE_ACK carrying the same token, which gives the round-trip time.
     - Any frame received counts as a sign of life. When nothing has arrived for interval × missed, the link is down with the reason "no data from the peer for … ms".
   - **Protocol errors:** a frame the decoder refuses, or a message out of place, closes the link with an ERROR naming the check (Part 2, 5.5 "Robustness").
   - **Status:** state, round-trip time (last and smoothed), last error, reconnect count, time up, peer node identifier, build and version, and clock difference (REL-010, measured at connection, never applied to data).
   - **Interface for the layers above** (channels in WP-1.7, sessions in Phase 2): send a message (type, channel, payload) and receive messages. Messages on channels other than 0 are passed up once the link is up.

Not built here:

- channels, credit and compression (WP-1.7);
- pairing and the authorised-peer list (WP-1.6: the peer check is still the configured fingerprint);
- the call time-out of individual requests (the request table, WP-1.7);
- the audit record of link up and down (WP-3.2: the link reports the events).

**Ports:** in this package a listening port serves one link. Several links on one port, told apart by the peer's certificate, are planned with the authorised-peer list in WP-1.6.

## Acceptance (Part 3, 3.2)

TC-105 to TC-108.

| Test case | How it is proven |
|---|---|
| TC-105 Version negotiation | Nodes with versions {1, 2} and {2, 3}: version 2 is adopted on both sides. Nodes with {1} and {2}: both sides close, and both report `version.none` with both version lists |
| TC-106 Link-loss detection | 20 link pairs run at once, each through a fault-injecting relay. The relay "cuts the cable": it silently drops everything in both directions and keeps the sockets open. With keep-alive 2 s and 3 missed, every node of every pair must report "down" between 4 s and 6.5 s after the cut: 40 measurements, each inside the window |
| TC-107 Fast detection | The same with keep-alive 250 ms and 3 missed: every node down within 1 s of the cut, 40 measurements |
| TC-108 Reconnect delay | (a) With the defaults, the policy gives 10 delays inside the bands 1, 2, 4, 8, 16, 30, 30, 30, 30, 30 s ± 20 %. This is checked for 1 000 different random seeds, and the spread must actually vary. (b) In real time, a dialing node keeps meeting a peer that refuses: the TCP connection is accepted and closed at once. With the first delay 200 ms and the maximum 1 600 ms, the measured gaps between attempts must lie inside their ± 20 % bands, plus at most 100 ms for the attempt itself. (c) After an authentication failure, the next delay is the maximum |

Running TC-108 with the default delays in real time would take more than three minutes per run. The specified sequence is therefore proven on the policy (a); the scaled real-time run (b) proves that the link actually waits as the policy says.

## Module sheet (M-05, link part)

| Field | Content |
|---|---|
| Inputs | Link settings (from the configuration: mode, address, port, allow-list, peer fingerprint, keep-alive, missed, reconnect first and maximum); node identity; the versions and capabilities this build supports; messages from the layers above |
| Processing | State machine as above; frames through the WP-1.4 codec over the WP-1.3 TLS session; timers for keep-alive, detection and reconnect |
| Outputs | State events with reasons; received messages; status; frames to the peer |
| Error conditions | Dial refused or timed out; TLS failure, including an unauthorised peer; no common version; protocol error; keep-alive silence; peer CLOSE or ERROR |
| Handling | Each is a named reason in the state event and the status. Dial mode retries by the policy; an authentication failure waits the maximum delay. Listen mode keeps listening |
| Limits | One connection per link at a time (a replacement closes the old one). Codec limits as in WP-1.4. The node identifier and build texts are limited by the codec |
| Threads and locks | Link state is guarded by one mutex. Frames are sent under a send mutex that is held only while queuing on the TLS session, which never waits: this keeps sequence numbers in order. Callbacks to the layer above run with no link lock held. Timers run on the timer thread |
| Performance | Keep-alive traffic is two small frames per interval |
| Tests | Below |

## Expected results with citations

No OPC behaviour. Timings come from Part 2, 5.6 and Part 3, TC-105 to TC-108.

## Tests written first

| Test | Proves |
|---|---|
| `link.timer_order_and_cancel` | Timers run in due order, near their time; a cancelled timer never runs |
| `link.tc108_policy_bands` | TC-108 (a) and (c) |
| `link.handshake_up_both_modes` | Dial and listen nodes reach "up"; version 1 adopted; messages pass both ways on a data channel; status shows peer identifier, round-trip time and clock difference |
| `link.tc105_common_version` | Version 2 adopted for {1, 2} and {2, 3} |
| `link.tc105_no_common_version` | Both sides report `version.none` with both lists |
| `link.tc106_detection_2s` | TC-106 |
| `link.tc107_detection_250ms` | TC-107 |
| `link.tc108_reconnect_timing` | TC-108 (b) |
| `link.reconnect_after_loss` | After a cut, the dialing node reconnects by itself once the relay passes traffic again, and the link is up again |
| `link.protocol_error_closes` | A peer that sends a frame with a broken sequence number gets ERROR `format.sequence`, and the link goes down with that reason |
| `link.replacement_connection` | A second authenticated connection replaces the first; there is only one link connection afterwards |

## Files allowed to change

`src/link/**`, `src/CMakeLists.txt`, `tests/link/**`, `tests/CMakeLists.txt`, `docs/protocol/AJTP.md`, `docs/wp/WP-1.5.md`, `docs/PROGRESS.md`.

## What needs the owner

Nothing.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first, with stubs: they compile and fail.
3. Timer service and reconnect policy.
4. Link: handshake, versions, keep-alive, detection, reconnect.
5. Protocol description updated; full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 148
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 148
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 148
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Measurements printed by the tests. Each run covers 20 link pairs, which is 40 nodes; there were 3 runs in each build.

- **TC-106** (keep-alive 2 s, 3 missed; window 4 to 6.5 s): every node was down between 4 056 and 6 096 ms after the cut. Example line: `40 nodes: down between 5849 and 5987 ms after the cut (window 4000..6500)`.
- **TC-107** (keep-alive 250 ms, 3 missed; within 1 s): every node was down between 545 and 797 ms after the cut.
- **TC-108 (b)** (first delay 200 ms, maximum 1 600 ms), legacy: gaps of 280, 472, 724, 1 857, 1 814, 1 474 and 1 420 ms, each inside its ±20 % band (+100 ms).
- **TC-105**: `dialer: version.none: no common protocol version: this node supports 2, the peer supports 1` and `listener: version.none: no common protocol version: this node supports 1, the peer supports 2`.

Corrections made while passing the tests:

1. **Keep-alive timing.** In the first legacy run, two of the 40 nodes of TC-106 were down 3 992 ms after the cut, 8 ms below the window.
   - Cause: keep-alives were sent on the 100 ms supervision tick, so the gap between them could exceed 2 s by up to one tick.
   - Fix: they are now sent up to one tick early, so the gap never exceeds the interval. The protocol description says so.
2. **The listening side now reports a failure of the authenticated peer before the link is up**, as TC-105 requires ("closes with a named reason on both sides"). Failures of unauthenticated connections still change nothing; they are for the audit log.
