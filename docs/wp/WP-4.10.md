# WP-4.10 — Live monitor in the configuration tool

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-13 (configuration tool), fed by M-01 (service host). **Requirement:** DGN-007; Part 2, 7.1 ("Monitor: sessions, groups, items, rates, queues; trace switch per exposure").
- **Branch:** `wp/4.10-monitor`. **Depends on:** WP-4.2, WP-4.5.
- **Acceptance (Part 3, 3.5):** counts equal the status items.

## What changes, in plain words

1. **The service writes more into its status file** (`data\status.json`, every second), per link:
   - the round-trip time, reconnect count, bytes waiting to be sent, and up-time (the same numbers the status items show);
   - on the client side: the OPC sessions of local clients, their groups and items, and data changes per second;
   - on the server side: the sessions of the peer, how many are parked (store-and-forward), and buffered values.
2. **The tool's Monitor tab** shows these, refreshed every second while the tab is open: one block per link with its state and peer, then the counts and rates, and per exposure its trace switch with an "on / off" button (`spancom log trace`, WP-4.6).
3. The monitor reads the status file only, so it never disturbs the service, and it says "not running" when the file is stale (older than 10 s), as the overview does.

Decision: ADR-0042 (*provisional*): what the status file carries, and that the monitor reads it rather than asking the service directly (no new interface into the service).

## Tests (written first)

- `cfgtool.monitor_rows`: from a status file: one block per link with state, peer, RTT, reconnects, queue, sessions, groups, items, rate; "not running" for a stale file; the trace switch per exposure from the configuration.
- `service.monitor_counts_equal_status_items` (acceptance): two nodes; a client on the client side opens a remote with a group of 3 real items and the status items `ReconnectCount`, `RoundTripMs`, `QueueDepth`, `UpdateRate`; the monitor rows (from the client side's status file) show 1 session, 1 group, the item count, and the same reconnect count as the status item; after a link cut and return both show the reconnect count one higher.

## Sub-tasks

1. Brief, ADR-0042, progress.
2. Tests with empty functions (they fail).
3. Facade and connector counts; the status file fields.
4. Monitor rows and the tab.
5. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `0% tests passed, 2 tests failed out of 2`.
- **Sub-tasks 3 and 4, counts, status fields, monitor rows and tab** (committed together): monitor, tool, facade and status-item tests `100% tests passed, 0 tests failed out of 39`. Acceptance output:
  ```
  status item ReconnectCount: 0
  monitor  Link: to-server: up, peer node-a, round trip 0 ms, reconnects 0, waiting 0 bytes, up 2 s
  monitor  Local clients: to-server: 1 session(s), 1 group(s), 5 item(s), 3 change(s)/s
  status item ReconnectCount after the restart: 1
  monitor  Link: to-server: up, peer node-a, round trip 1 ms, reconnects 1, waiting 0 bytes
  ```
- **Sub-task 5, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 366
  modern:        100% tests passed, 0 tests failed out of 366
  modern-asan:   100% tests passed, 0 tests failed out of 366
  ALL STEPS PASSED (full)
  ```

## Result

Done. DGN-007 holds; the counts equal the status items. Decision ADR-0042 (*provisional*). Phase 4 is complete.
