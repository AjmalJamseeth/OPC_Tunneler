# WP-2.8 — Link-loss behaviour and session replay (M-05, M-06)

- **Phase:** 2, under the owner exception ADR-0018. **Branch:** `wp/2.8-link-loss`. **Depends on:** WP-2.4.
- **Requirements:** TUN-006, REL-002, REL-003, REL-004, REL-010, DA-009.
- **Acceptance (Part 3, 3.3):** TC-401 to TC-406.

## Rules

- **REL-002:** on link loss the client-side node keeps every local client session. Every item of the link goes to bad, communication failure, and subscribed clients are told once.
- **Part 2, 5.4:**
  - quality on link loss is 0x18 with the last value kept;
  - the timestamp is the time of detection on the client node;
  - a link break completes outstanding asynchronous transactions with a failure result per item;
  - server status during link loss is "communication fault" where the specification defines one **[confirm in WP-2.8]**; start time and group count stay local.
- **REL-003:** reconnection is automatic, with increasing delay and random spread (the link, WP-1.5). After reconnection the session state is rebuilt (TUN-006) and current values are refreshed.
- **REL-004:** a write, or any other call that needs the server, made during a link break fails at once with a tunnel error code. It is never queued.
- **REL-010:** values, qualities and timestamps pass unchanged. The clock difference between the nodes is measured at connection and shown; it is never applied to data.
- **DA-009:** server status is relayed; a shutdown notice reaches every client (done in WP-2.2/2.9).

## Confirmed: server state during link loss

DA 2.05a 6.7.5 defines five server states: running, failed, no configuration, suspended and test. It has no "communication fault" state. The choice of state is ADR-0022 (*provisional*): **suspended**.

## Design

1. **Link loss (facade):**
   - every session keeps its server and group objects;
   - each session's callback thread reports every active item of every active group once, with quality 0x18, its last value and the time of detection;
   - outstanding asynchronous reads, writes and refreshes complete with TUNNEL_E_INTERRUPTED per item.
2. **Calls during the break:** every call that needs the server fails at once with TUNNEL_E_LINK_DOWN (already true; now also while the session is being rebuilt).
3. **GetStatus during the break:**
   - state "suspended" (ADR-0022);
   - the start time and vendor details from the last status received;
   - the current time local;
   - the group count of the client's own groups.
4. **Replay (TUN-006):**
   - when the link comes back, one worker thread of the facade rebuilds each session on its old channel: OPEN, then every group (name, active, rate, time bias, deadband, locale) and its items (path, ID, active flag, requested type);
   - the facade's handles are reused as the remote side's client handles, so the client's handles never change;
   - a refresh of each active group then brings good values;
   - until a session is rebuilt, its calls fail with TUNNEL_E_LINK_DOWN;
   - a link break during the rebuild abandons it, and the next reconnection starts again.
5. **Clock (REL-010):** the link already measures the peer's clock difference at connection. The host writes it per link in `status.json` as `clock_offset_ms`. A test-only link setting shifts the clock a node announces, so that TC-406 can run on one machine.

## Tests (bench with the test fault relay between the nodes)

- **TC-401:** 1 000 subscribed items; the relay cuts the cable. Every item is reported once as 0x18 within the detection time; the measured time is printed.
- **TC-402:** during the cut the client's server and group objects stay valid: GetState and GetStatus succeed (state suspended), the subscription stays advised.
- **TC-403:** a write during the cut fails at once with TUNNEL_E_LINK_DOWN; after reconnection the value at the server is unchanged.
- **TC-404:** the cable is restored; good values return for every item with no call by the client; the client's handles work.
- **TC-405:** 50 000 items; the replay time is measured and printed (target under 30 s on the lab LAN; the bench figure is on this laptop).
- **TC-406:** the server node announces a clock 10 minutes ahead. The measured difference is about +600 000 ms, and timestamps reach the client unchanged.
- Outstanding asynchronous read at the cut: one completion with TUNNEL_E_INTERRUPTED.

## Sub-tasks

1. Brief, ADR-0022, progress.
2. Facade link-loss reporting, outstanding transactions, GetStatus during the break; TC-401, TC-402, TC-403.
3. Replay; TC-404, TC-405.
4. Clock difference in status, TC-406.
5. Full run; merge.

## Result (9 December 2026)

`build.cmd full`, first run after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 262
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 262
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 262
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Measured lines (modern build, single runs on the build laptop; the bench detects link loss through keep-alives every 500 ms):

- **TC-401:** `link loss detected after 1625 ms; 1001 of 1001 items reported bad (0x18) exactly once, all within 1625 ms of the cut`.
- An asynchronous read outstanding at the cut: `completed with TUNNEL_E_INTERRUPTED: yes`.
- **TC-402:** `GetStatus during the cut: state 4 (suspended = 4), groups 1`; GetState succeeded.
- **TC-403:**
  - `write during the cut: 0xA0A50001 after 0 ms` (TUNNEL_E_LINK_DOWN);
  - `Writable.Int4 before the cut 0, after the reconnection 0` (the refused write never arrived);
  - a write after the reconnection worked.
- **TC-404:** `cable restored; all 1001 items good again after 2125 ms, with no call by the client`; the client's handles worked unchanged.
- **TC-405:** `50000 items in two sessions rebuilt, all good again` after between 593 and 8625 ms across runs, including the reconnection. The target is 30 s on the lab LAN.
  - In the AddressSanitizer build the test runs with 10 000 items and the time is not judged: that build is many times slower.
- **TC-406:** `clock difference measured by the client node: 600000 ms (server announced +600000)`. Timestamps through the tunnel were 7 ms from the direct ones (two copies of the test server), not shifted.
  - `status.json` shows `clock_offset_ms` per link (0 on one machine, in `service.host_two_nodes_link_up`).

**Test settings and corrections while writing the new tests (before they were first committed):**
- The relay bench gives up on a handshake after 2 s instead of the product's 15 s. A dial made while the cable is cut otherwise waits 15 s, and the tests would measure that instead of the rebuild.
- The tests ask for a refresh after connecting their callback. The server's first data change can come before the callback is connected, and the static items never change again.
- TC-401 waits for that refresh to complete before cutting. A refresh outstanding at the cut is completed with a failure too (Part 2, 5.4), which the test would otherwise count as a second report.
- TC-406 first compared timestamps for exact equality. That assumed one copy of the test server, which is not the case. It now checks that they agree to within seconds.

**As built:**
- On link loss the facade's per-client callback threads report every active item of every active group once, and complete outstanding asynchronous calls with TUNNEL_E_INTERRUPTED per item.
- One worker thread of the facade rebuilds sessions after a reconnection, on their old channels, reusing the facade's handles. A session's calls fail with TUNNEL_E_LINK_DOWN until it is rebuilt.
- A link break during a rebuild abandons it; the next reconnection starts again.
- No lock is held across a network call.
- `LinkSettings::test_clock_skew_ms` is a test setting only; the configuration cannot set it.
