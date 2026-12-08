# WP-1.9 — Independent review of protocol and security (Phase 1)

- **Reviewer:** independent agent on the Fable model, fresh context. It took no part in writing the code. The review was read-only: nothing was changed, built or run.
- **Date:** 8 December 2026. **Branch read:** `wp/1.9-review` at `028fb15`.
- **Method:** every finding comes from reading the code at the lines quoted (line numbers as at `028fb15`). Races are "verified by reading", meaning the interleaving is possible in the code; none was reproduced. Items marked **suspected** could not be confirmed by reading alone.
- **Closure:** the last section, "Closure", records how each finding was closed. It is added by the author.

## Summary

| Severity | Count | IDs |
|---|---|---|
| Critical | 0 | — |
| Major | 7 | R-01 to R-07 |
| Minor | 7 | R-08 to R-14 |
| Note | 2 | R-15, R-16 |

No finding breaks confidentiality, authentication or the "writes are never queued" rule. The majors are liveness, resource and locking defects in the link and channel layers.

## Major findings

### R-01 — Credit accounting can stall a channel permanently

`src/link/mux.cpp` (sender rule; `pump`; `consumed`).

- **The gap:** the sender may send only when `size <= send_credit` or when the window is completely unused. The receiver grants credit back only when a quarter of the window has been consumed. When less than a quarter is consumed but not yet granted, and the next message is larger than the remaining credit, the channel stalls for good.
- **Example:** 60 KiB, then 200 KiB, with the 256 KiB window. Equally 10 bytes, then 300 KiB.
- **Proposed fix:** allow the sender to overdraw when less than a quarter is outstanding, with the mirrored rule at the receiver; or flush un-granted credit after a short timer.
- **Proposed test:** 60 KiB followed by 200 KiB must be delivered within 1 s.

### R-02 — A connection closed with ERROR, or after a TLS failure, is never released if the peer does not close

`src/link/link.cpp` (`fail_conn`); `src/transport/tls.cpp` (failure path, `close`); `src/transport/tcp.cpp` (`Connection::close` reads until the peer closes, with no time limit).

- **Leak:** the connection and its TLS session keep each other alive while the peer holds the socket open. `Link::stop()` does not abort them.
- **Trigger:** any authenticated peer, or an unauthenticated one while an enrolment is open, can provoke an error, keep the socket open, and repeat. This exhausts memory.
- **Related effects:**
  - a TLS failure reaches the link only when the peer closes;
  - `TlsSession::send` marks a write failure without closing the connection.
- **Proposed fix:**
  - bound every close: abort after the ERROR has been sent, or after a short linger;
  - report the session's failure at once;
  - close on a send failure.

### R-03 — State changes and their notifications are not ordered; a message from a dead connection can be delivered after "down"

`src/link/link.cpp` (`set_state`, `handle`, `went_up`, `fail_conn`, `lost`).

1. **"Down" while up:** `fail_conn` decides under the lock and calls `lost()` later. A new connection coming up in between leaves the layer above believing the link is down while it is up, and the mux refuses all calls.
2. **"Up" for a dead connection:** `went_up` cancels the handshake timer, which may be running and failing the connection, and reports "up" without re-checking.
3. **Message after "down":** `handle` checks `conn->up`, then delivers without re-checking. A late response then raises `state.unknown_request` on the new, healthy connection, and late CREDIT corrupts its accounting.

- **Proposed fix:**
  - take `callback_mutex_` before deciding and recording a transition;
  - in `lost()`, report only if no other connection is up;
  - re-check after the timer cancel;
  - re-check `!dead && current_ == conn` before delivering.

### R-04 — `Connection::send` can run `on_closed` on the caller's thread while the caller holds locks that `on_closed` needs

`src/transport/tcp.cpp` (`send` → `start_write` failure → `deliver_closed_if_due`); `src/transport/tls.cpp` (`TlsSession::send` holds `mutex_` across `connection_->send`; `on_connection_closed` locks the same mutex).

- **The path:** when `WSASend` fails at once in the short window between receives, `on_closed` runs synchronously on the sending thread. `TlsSession::on_connection_closed` then locks the mutex that thread already holds: a self-deadlock, on the timer thread or an application thread.
- **The rest of the exception is sound:** calls that only start an operation or return at once (`WSASend`/`WSARecv` starts, `CancelIoEx`, `shutdown`, `AcceptEx`) are fine under a lock.
- **Proposed fix:** `send()` never invokes handlers; a closed notification arising in it is posted to the I/O service.

### R-05 — `Link::stop()` called from a handler can deadlock

`src/link/link.h` (promise: "stop() may be called from one"); `src/link/link.cpp` (`stop` cancels timers with waiting and joins the dialer).

`stop()` waits for the timer thread and the dial thread while holding `callback_mutex_`. Either of those threads may be blocked in `set_state` waiting for that same mutex.

- **Proposed fix:** defer the waiting part, or do not wait while the caller holds `callback_mutex_`, or withdraw the promise.
- **Also:** `Dialer::cancel` can block for the whole time-out of a name lookup.

### R-06 — "Send queue full" is not handled for requests and CREDIT; messages of 8 to 16 MiB can never be sent (latent)

`src/link/mux.cpp` (`request` ignores the result of `link->send`; `consumed` ignores it for CREDIT); `src/link/link.cpp` (`send_on` refuses more than the 8 MiB connection queue); `src/codec/frame.cpp` (no size check at the sender).

1. **Request dropped:** a request refused by a full queue is dropped silently. It ends with a time-out after 30 s, and its credit is lost.
2. **CREDIT lost:** a CREDIT that cannot be sent is lost, so the peer may stall.
3. **8–16 MiB unsendable:** such messages can never be sent, and they block the head of the channel.
4. **No check at the sender:** a message over `max_message` is sent anyway, and the peer closes the link.

- **Proposed fix:**
  - send requests and CREDIT through the re-queue path;
  - refuse a message over `max_message` locally;
  - make the limits consistent with each other.

### R-07 — Value decoding lets a small message demand hundreds of megabytes; no allocation failure is caught anywhere (latent)

`src/codec/value.cpp`. The fit check counts 2 bytes per VT_VARIANT element and 4 per VT_BSTR element on the wire, but each `Value` takes about 72 to 88 bytes in memory. So 4 000 000 variants in 8 MB on the wire need 290–350 MB of memory, and nested arrays in one message need more.

- **Effect:** `std::bad_alloc` is not caught anywhere, so the process would end.
- **When it bites:** not reachable in Phase 1, where no message decodes values from the network; reachable with the first OPC message of Phase 2.
- **Proposed fix:** a per-message element and memory budget in the `Reader`; catch allocation failures at the decode boundary and in thread functions.

## Minor findings

### R-08 — Handshake table: eight idle connections lock out the real peer; full decoder limits apply before the peer is authorised

- **Lock-out:** with 8 pending handshakes, the newcomer is refused (`link.cpp`) and the time-out is 15 s, so any admitted host can lock out the legitimate peer. With an empty allow-list that means any host at all.
- **Limits before authorisation:** before the peer is authorised (enrolment), the decoder accepts up to 32 MiB of fragments.
- **Proposed fix:**
  - when the table is full, drop the oldest connection still in the TLS phase;
  - a shorter TLS-phase time-out;
  - small limits until the link is up;
  - document what an empty allow-list means.

### R-09 — The listener can stop accepting silently

Each failed `post_accept` loses one of the four accept slots for good, and `on_error` is never called.

- **Proposed fix:** retry after a delay, and report when no accept is outstanding.

### R-10 — Enrolment is not idempotent; a lost ENROL_ACK leaves the pairing stuck

The exporter consumed the token and stored the importer, but the ACK was lost. The importer sends ENROL again, and the exporter refuses an ENROL from an already authorised peer (`state.unexpected`).

- **Proposed fix:** an authorised peer that sends ENROL gets ENROL_ACK; nothing is granted.
- **Also:** `NodeAuthority::enrolled_with` ignores a failed write.

### R-11 — Channel layer: unbounded channel table, unchecked responses, keyed messages exempt from the queue limits

- **Channel table:** a channel entry is created for any number the peer uses, with no limit, no odd/even check and no removal.
- **Responses:** a response completes a request by identifier alone; its channel and type are not checked.
- **Keyed messages:** messages with a merge key bypass the queue limits, and each keyed send scans the whole queue.

### R-12 — "Authentication failure → maximum delay" is recognised by message text, and only in one direction

- **Text matching:** the rule relies on the words "not authorised" in the reason.
- **One direction only:** a refusal by the peer (a fatal alert or an undecodable record) restarts from the first delay.
- **Proposed fix:** an error class, and treat a fatal alert during or right after the handshake as an authentication failure.

### R-13 — Audit hooks missing where test cases expect a record

- **TC-104:** an allow-list refusal reaches an empty handler.
- **TC-206:** enrolment failures do not call `authority->refused`.
- **Proposed fix:** call these hooks now; the audit records themselves come in WP-3.2. For WP-3.2: `refused` runs inside the TLS verify callback, so the audit writer must queue, not write there.

### R-14 — Small robustness items

- **Clock difference:** possible signed overflow with a peer-chosen HELLO clock.
- **Round-trip time:** uses the wall clock, and the echoed token is not compared with the one sent.
- **TLS defence in depth:** require `!peer_rejected` and a fingerprint before reporting "established".
- **Array bounds (suspected):** a lower bound plus count beyond the 32-bit signed range is accepted.
- **Safe-array element size:** not compared with the VARIANT type before copying.
- **Certificate serial number:** the result of `random_bytes` is ignored.

## Notes

### R-15 — Secrets and pairing

- **Grace period:** the 24 hours after expiry keep TLS open to unknown certificates (Part 2, 5.5 says "only together with a valid enrolment token").
- **Key wiping (suspected):** the conversion to `Result<std::string>` may copy and leave an un-wiped copy of the key.
- **Crash dumps** (REL-009) will contain the private key.
- **Folder access:** the access list protects the file, not the identity folder; the installer must set the folder's list.
- **Revoke is two separate calls,** and it does not cover a fingerprint pinned in the configuration.
- **Lost token:** a token consumed when the peer-list write then fails is lost. This fails safe; log it.

### R-16 — Documentation and design notes for Phase 2

- **Lock-order comment:** in `link.cpp` it is inaccurate about `send_mutex` and `mutex_`.
- **Keep-alive text:** the protocol description says "a tenth" early; the code allows one tick, which is a fifth at 250 ms.
- **Threads:** a shared I/O pool and timer thread are used instead of "one protocol thread per link" (Part 2, 6.4). No decision record covers it.
- **Handlers must not block:** they run on shared threads. M-06 and M-07 must hand work to their own threads.
- **`Mux::Settings`** is not filled from the configuration (`call_timeout_ms`).
- **Merge rule:** the code merges at once per key; Part 2, 5.5 says "that wait longer than the group's update period". Confirm the reading.

## Checklist coverage (reviewer)

| Item | Verdict |
|---|---|
| 1. Coding rules | Raw pointers fine; locks across network calls R-04, R-05 (other documented exceptions fine); limits before allocating fine except R-07, R-08, R-11; writes never queued fine; Windows functions fine; exceptions R-07 |
| 2. TLS | Fine; R-02, R-08, R-14 |
| 3. Pairing | Fine; R-10, R-13, R-15 |
| 4. Secrets at rest | Fine; R-15 |
| 5. Protocol robustness | Decoders fine; R-01, R-03, R-06, R-07, R-11, R-14 |
| 6. Concurrency | R-02, R-03, R-04, R-05, R-09; overlapped start and cancel, weak captures and timers fine |
| 7. Conformance | Met except R-01, R-12, R-13 and the R-16 notes; TC-110 as ADR-0014; TC-114 open (24-hour run) |

**Verdict (reviewer):**

- The security design is sound and is implemented as specified.
- Close R-01 to R-06 before Phase 2 builds on `Link` and `Mux`, and R-07 no later than the first package that decodes values from the network. Fix R-08 to R-14 now, or record each against a named work package.

## Closure

*Filled in by the author as each finding is closed (sub-task 3).* Every finding is closed: fixed with a test that failed before the fix, or recorded with a reason and, where it belongs elsewhere, the work package that takes it.

| ID | Closed by | Evidence |
|---|---|---|
| R-01 | Fixed. One credit rule on both sides: a message may go when the credit covers it, or when less than a quarter of the window is outstanding. The receiver's allowance is never below the sender's credit, so a conforming peer always passes. Protocol description updated | New test `mux.r01_credit_gap_does_not_stall` (60 KiB then 200 KiB; 10 bytes then 300 KiB): it failed before the fix (the 200 KiB message never arrived) and passes after it. `peer.conformance_credit_exceeded` still passes |
| R-02 | Fixed at the root. `Connection::close()` now waits at most `close_linger_ms` (2 s) for the peer's own close, then aborts. A one-shot Windows timer (present on Vista) holds only a weak reference to the connection. Every close is bounded this way, whoever calls it: an ERROR close by the link, a TLS failure, a close-notify. A failed `TlsSession::send` now closes the connection. The link learns of a TLS failure within the linger time; R-08 shortens the time-out of the TLS phase | New test `peer.r02_silent_peer_is_released` (the peer misbehaves, then neither reads nor closes). Before the fix the connection was still open after 5 s; after it, it is released after 2 032 ms |
| R-03 | Fixed. Five changes in `link.cpp`, all in the documented lock order (callback lock before state lock): (1) `set_state` takes the callback lock first, so the recorded state and the order of reports agree. (2) `handle` delivers a message only if its connection is still alive and current, checked under the callback lock. (3) `went_up` reports "up" only if the connection survived the cancel of its handshake time-out. (4) `lost` reports nothing when another connection is already up. (5) `protocol_error` raised by the Mux during a delivery acts on the connection whose message is being delivered, not on the newer current one. Two test hooks (`LinkSettings::test_hooks`, empty in the product) let a test hold a thread at the race point | New tests `peer.r03_no_message_from_replaced_connection` and `peer.r03_old_loss_not_reported_after_new_up` both failed before the fix (a message after "down"; final state "down" while the link was up) and pass after it, 5 of 5 repeats. A stress test without hooks, `peer.r03_replacement_keeps_order`, did not catch the race before the fix (0 violations in 3 runs); it is kept as a regression check. Interleaving (2) is covered by reading only |
| R-04 | Fixed. `Connection::send` never calls a handler on the caller's thread: a closed notification arising from a failed send start is posted to the I/O service. The write-completion path, already on an I/O thread, still delivers at once. Stated in `tcp.h` | New test `transport.r04_send_never_calls_back` (reading paused, peer resets, `send()` from the test thread): it failed before the fix (`on_closed` ran on the test thread) and passes after it |
| R-05 | Fixed. The callback lock is taken through a small guard that records which thread holds it. Called from inside a callback, `stop()` waits for nothing: it cancels its timers without waiting (new `TimerService::cancel_without_wait`), and it hands the dialer to an I/O thread, which joins the dial thread there. Every late callback checks `stopped_` under the callback lock, so "no callback starts after stop() has returned" still holds. Called from elsewhere, `stop()` still waits, and the wait can last as long as a name lookup under way; this is now stated in `link.h` (accepted) | New test `peer.r05_stop_from_a_handler`: a handler calls `stop()` while the timer thread waits for the callback lock to report a lost connection. It deadlocked before the fix (`stop()` did not return in 8 s) and returns after 0 ms after it |
| R-06 | Fixed, four parts. (1) A request refused by a full connection queue is put back at the head of its channel, marked not sent, and retried, as `Mux::send` already did. (2) A CREDIT that cannot be sent is taken back and retried after 10 ms. (3) The connection send queue now holds one largest message: 24 MiB instead of 8 MiB, for a 16 MiB maximum message. (4) A message or request above the maximum is refused locally with `TUNNEL_E_TOO_LARGE` (`Mux::Settings::max_message`; `Link::send` checks too) | New test `mux.r06_large_requests`, with incompressible data so compression cannot hide the size. Before the fix the 9 MiB request never arrived and the 17 MiB one was not refused; after it, the 9 MiB request completes, the 17 MiB request and message are refused at once, and the link stays up. Part (2) is covered by reading only: forcing the connection queue full at the exact moment of a grant needs a hook that is not worth adding for a two-line retry |
| R-07 | Fixed: the budget. `Limits::max_decoded_bytes` (64 MiB) is charged through `Reader::charge` with the in-memory size of each array's elements, and of string contents, before anything is allocated; the decoder refuses with `limit.memory`. Protocol description updated. **Deferred to the first Phase 2 package that decodes values from the network (M-06/M-07):** catching `std::bad_alloc` at that decode boundary and turning it into `limit.memory` plus link close. With the budget in place, a single message can no longer demand more than 64 MiB | New test `codec.r07_value_memory_budget`. 4 000 000 empty VARIANTs (8 MB on the wire) and 3 000 000 empty strings (12 MB) decoded before the fix and are refused with `limit.memory` after it; 100 000 VARIANTs still decode. The fuzz targets still pass |
| R-08 | Fixed, two parts. (1) When the handshake table is full, the oldest connection that has not finished TLS is dropped to make room; before, the newcomer was refused. A connection that has authenticated is never dropped this way. (2) A stranger admitted only to enrol is decoded with small limits (64 KiB frame, message and buffer; one channel) from TLS completion until its enrolment succeeds; then the full limits apply (`FrameDecoder::set_limits`). This is safe because the importer sends nothing before ENROL_ACK. Small limits for *every* connection until it is up were not adopted: a received chunk is decoded in full before any message in it is handled, so a data frame arriving together with the peer's HELLO_ACK would be judged by the small limits. A shorter time-out for the TLS phase was not needed once (1) was in place (accepted). **Since then (owner decision, 8 December 2026; ADR-0011 addendum):** an empty allow-list admits nobody, so this part of the finding no longer applies | New test `peer.r08_idle_connections_do_not_lock_out` (10 idle TCP connections, then the real peer): it failed before the fix (the peer could not connect) and passes after it. Part (2) is covered by the existing pairing tests, which enrol through the small limits, and by reading |
| R-09 | Fixed. The listener counts its outstanding accepts and tops them up to four at every completion, so a slot whose start failed is retried. When none is outstanding at all, it reports `on_error` once. The link no longer ignores `on_error`: it records the error in its status and opens a new listener after the maximum reconnect delay, again until that succeeds; established connections are not touched | New test `transport.r09_listener_reports_when_it_cannot_accept`, using a test-only hook (`ListenerConfig::test_fail_accept`) that makes starts fail. A brief failure is recovered, with no error reported; a lasting one is reported exactly once. The test needs the hook, so it could not be run against the old code. The link's re-listening is covered by reading: the default delay is 30 s |
| R-10 | Fixed, both sides. The exporter sends HELLO at once to a peer it already authorises, so on a retry the importer receives HELLO instead of ENROL_ACK. **Importer:** HELLO while waiting for ENROL_ACK is taken as the acknowledgement: it clears its token, stores the exporter, and continues. This is safe because the exporter sends HELLO only to an authorised peer, and the importer has already checked the exporter's certificate against the pairing file in TLS. **Exporter:** ENROL from an already-authorised peer before HELLO is ignored; no token is used and nothing is granted. ENROL at any other time is still a protocol error. Also, `enrolled_with` now returns the error of a failed peer-list write, and the link shows it in its status | New test `pairing.r10_lost_enrol_ack_recovers` (exporter has consumed the token and stored the importer; importer still has the token). It failed before the fix ("a message before ENROL_ACK") and passes after it, with the importer listing the exporter. All pairing tests (TC-203 to TC-206) still pass |
| R-11 | Fixed, three parts; one item accepted. (1) The channel table is bounded (`Mux::Settings::max_channels`, 4 096): a peer opens a channel of its own parity by using it, up to the limit (`limit.channels`). A message or CREDIT on a channel of this side's parity that this side never used is refused (`state.unknown_channel`). (2) A response must arrive on its request's channel (`state.wrong_channel`). (3) Keyed (merged) messages count against the per-channel and per-link queue limits like any other. **Accepted:** the expected response type is not compared with the request, because the protocol has no request-to-response table yet; the OPC messages of Phase 2 bring one. The linear scan for a merge key is now bounded by the queue limit, so no index was added | New tests `peer.r11_channel_checks` (the link answers `state.unknown_channel` for channel 2, and `limit.channels` at channel 8 193) and `mux.r11_keyed_messages_count_against_queue_limits` (400 keyed messages against a 64 KiB limit: before the fix 393 216 bytes were queued and none refused; after it 65 536 bytes are queued and 320 refused). Both failed before the fix |
| R-12 | Fixed. The TLS layer marks authentication failures with the error code `access_denied`, in both directions: (a) this node refused the peer's certificate, or the peer presented none; (b) the peer refused this node: a fatal alert during the handshake, or, as with TLS 1.3, a fatal alert or a record that fails authentication after the handshake but before any application data. The link tests the code, not the text | New test `link.r12_refused_by_peer_waits_the_maximum_delay` (the listener refuses the dialer's certificate; first delay 200 ms, maximum 4 s). Before the fix: 3 further attempts within 3 s (`io_error`). After it: none (`access_denied`) |
| R-13 | Hooks fixed; audit records deferred to WP-3.2 as the finding proposed. (1) A connection admitted only to enrol that then fails, for whatever cause (wrong, used or expired token; anything but ENROL; a time-out; a TLS close), is reported through `authority->refused` with the check. It is reported from one place, `fail_conn`. (2) An address refused by the allow-list reaches a new link handler `Link::Handlers::on_refused` instead of an empty function. **For WP-3.2:** the audit records themselves; `refused` is also called inside the TLS verify callback, so the audit writer must queue, not write there | New tests `pairing.r13_failed_enrolment_is_reported` (a wrong token during an open enrolment: it failed before the fix, with no report, and passes after it) and `link.r13_allow_list_refusal_is_reported` (allow-list 10.0.0.0/8, a connection from 127.0.0.1 is reported once). The second needs the new handler, so it could not run against the old code |
| R-14 | Fixed, all six. (1) The clock offset is computed without signed arithmetic on the peer's value and capped at ten years either way. (2) The round-trip time is measured on the steady clock, and only for the echo of the last keep-alive token sent. (3) A completed TLS handshake is accepted only if the peer certificate was approved and its fingerprint recorded; otherwise `access_denied`. (4) Array bounds whose last index would leave the 32-bit signed range are refused (`format.array_bounds`); the "suspected" item is confirmed by the test. (5) The safe-array element size is compared with the size the VARIANT type implies before copying. (6) A failure to get random bytes for the certificate serial fails the identity creation | New tests `peer.r14_extreme_hello_clock` (before the fix: offset −13 441 192 297 523 ms, wrong sign and size; after: +315 576 000 000 ms, the cap) and `codec.r14_array_bounds_in_range` (lower bound 2 147 483 647 with 2 elements was accepted before the fix and is refused after it; the edge case that ends exactly at the top still decodes). Items (2), (3), (5) and (6) are covered by reading; the existing keep-alive, TLS, TC-111 and identity tests still pass |
| R-15 | Notes, each handled. **Grace period:** recorded as a deviation in ADR-0015 (provisional), with shortening to 1 hour recommended. It was not changed here, because that changes the expected result of an existing test (`security.enrolment_once_and_expiry`), which needs the owner's agreement. **Key wiping:** confirmed and fixed. Under C++14, `return secret;` into `Result<std::string>` (which takes its value by value) copies the key, so it is now moved explicitly. **Crash dumps contain the key:** for the REL-009 work package, whose dump folder needs the key file's access list. **Folder access list:** for the installer work package; TC-207 to include "replace the file as a standard user". **Revoke is two calls, and misses a fingerprint pinned in the configuration:** for the node code of Phase 2/3, which must offer one revoke operation. **Token lost when the peer-list write fails:** fails safe; the reason reaches the audit log through R-13 (WP-3.2) | Security, pairing and identity tests still pass |
| R-16 | Notes, each handled. **Lock-order comment** in `link.cpp` corrected to the real order (callback lock, send lock, state lock). **Keep-alive text** in the protocol description corrected: up to one supervision tick early, a fifth of the interval and at most 100 ms. **Threads:** ADR-0016 (provisional) records the shared I/O pool and timer thread in place of one protocol thread per link. **Handlers must not block:** now stated in `link.h` and `mux.h`, and in ADR-0016. **`Mux::Settings` not filled from the configuration** (`call_timeout_ms`): for Phase 2, when the node wires its links. **Merge rule reading:** ADR-0017 (provisional), for the owner to confirm | Documentation and comments only |
