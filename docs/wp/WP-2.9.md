# WP-2.9 — Supervision of real servers (M-07)

- **Phase:** 2, under the owner exception ADR-0018. **Requirement:** REL-005. **Branch:** `wp/2.9-server-supervision`. **Depends on:** WP-2.1.
- **Acceptance (Part 3, 3.3):**
  - TC-407 "simulation server hangs in a call: the call fails at the time-out; other servers and sessions continue";
  - TC-408 "real server stopped and started: bad quality, then automatic recovery".

## Rules

- **REL-005:** detect a real server that has stopped or hung (shutdown notice, failed status call, call time-out), report it as bad quality, and reconnect to it automatically.
- **Part 2, 5.6:** real-server status poll every 5 s (1–60 s); call time-out 30 s (1–600 s).
- **Part 2, risk R-04:** a call guard with a time-out, and a suspect state per server; no shared lock across COM calls.

## Design

1. **Stable handles:** the connector gives the facade handles of its own for groups and items, and maps them to the real server's. Remote handles never change for the facade, even when the real server is reconnected and hands out new ones.
2. **Session record:** every group's settings and every item's definition and active flag, kept by the connector, so that a session can be rebuilt.
3. **Suspect state (hang guard):**
   - a session whose current call has run longer than the call time-out is marked suspect;
   - while suspect, new requests are answered at once with TUNNEL_E_SERVER_UNAVAILABLE, and asynchronous calls complete with it, instead of queueing behind the hung call;
   - the facade's own time-out has already failed the hung call itself (TUNNEL_E_TIMEOUT);
   - when the hung call returns, the session is no longer suspect, and a refresh brings current values.
4. **Stopped server:** a shutdown notice, a failed status poll or a call failing with an RPC error marks the real server down. Its interfaces are released.
5. **Bad quality:** while a server is suspect or down, every active item of the session is reported in DATA_CHANGE with quality "bad, communication failure" (0x18), the same as for link loss (Part 2, 5.4). The specification does not name a value for a failed real server; this is *provisional* (ADR-0021).
6. **Reconnect:**
   - while down, the connector creates the server object again, every 2 s, rising to 30 s;
   - it rebuilds the groups and items from the session record and connects the callbacks again;
   - a refresh then brings good values;
   - requests during the outage are answered with TUNNEL_E_SERVER_UNAVAILABLE.

## Tests

- TC-407:
  - a read of `Hang.Read` fails at the facade's time-out;
  - the next call on that session is refused at once while the hang lasts;
  - another session goes on;
  - after the release, the session works again.
- TC-408:
  - with a subscription running, the test simulation server process is killed;
  - the client receives bad quality (0x18) for its items;
  - the connector starts the server again (COM activation), rebuilds the group and items, and good values return without any call by the client.
- Every earlier test still passes with the stable handles.

## Sub-tasks

1. Brief, ADR-0021, progress.
2. Stable handles and session record (no change in behaviour; earlier tests pass).
3. Suspect state, status poll, down detection, bad quality, reconnect; TC-407, TC-408.
4. Full run; merge.

## Result (9 December 2026)

`build.cmd full`, first run after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 259
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 259
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 259
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

**TC-407 (`facade.tc407_hung_server`):**
- `hung read: 0xA0A50002 after 2000 ms` (TUNNEL_E_TIMEOUT at the facade's time-out);
- `next call on the hung session: 0xA0A5000A after 0 ms` (TUNNEL_E_SERVER_UNAVAILABLE, the session being suspect);
- its items reported bad, communication failure; the other session read normally;
- after the release, reads worked again and the quality was good again.

**TC-408 (`facade.tc408_server_restart`):** the test server's process was killed during a subscription.
- `bad quality after 422 ms; good again after 1141 ms (server started again, group rebuilt)`;
- the client's handles worked again unchanged.

**Found and fixed:** when the connector could not start an asynchronous call, the completion it sent carried no group handle, so the facade could not deliver it. Every failure completion now carries the client group, so each call still gets its one completion.

**As built:**
- The status poll runs only while the session is idle.
- The supervisor thread only queues work; no COM call is made on it.
- Bad-quality reports carry the last value seen, per ADR-0021 (provisional).
- The host passes the link's configured call time-out to the connector.
