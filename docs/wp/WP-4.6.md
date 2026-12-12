# WP-4.6 — Logs with rotation, event log, trace per exposure

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-11 (diagnostics), with M-01 (service host), M-02 (configuration) and M-07 (connector). **Requirements:** DGN-002, DGN-003; Part 2, 5.2 (one log writer) and 7.2 (`log tail|trace`).
- **Branch:** `wp/4.6-logs`. **Depends on:** WP-2.3, WP-4.4.
- **Acceptance (Part 3, 3.5):** the size limit holds; the trace toggles while running.

## What changes, in plain words

1. **Service log.** The service writes `data\logs\spancom.log`: start and stop, configuration loaded or refused, changes applied while running, link up and down with the reason, pairing events, watchdog, and the start-up notes. The level is the configuration's `service.log_level` and changes while running (CFG-007, WP-4.4). When the file reaches 10 MiB it is renamed `spancom.log.1` (older ones move up, `.5` is deleted), so the logs never take more than 60 MiB. Lines are handed to one log-writer thread, so no network or COM thread ever waits for the disk (Part 2, 5.2); if the disk cannot keep up, lines beyond 10 000 waiting are dropped and counted, and the count is written once the writer catches up.
2. **Windows event log.** When the node runs as a Windows service, errors and warnings, and the start and stop of the service, also go to the Application event log under the source "SpanCOM OPC Tunneler". The installer (Phase 5) registers a message file; until then Windows shows the text with a note that the description is incomplete. Nothing else changes.
3. **Trace per exposure** (DGN-003). Each exposure gets `"trace": true|false` (default false) in the configuration; `spancom log trace <server> on|off [--link <l>]` sets it, and it applies while running without disturbing any session. With it on, the server-side node writes `data\logs\trace.log` (10 MiB, 2 old files): one line per protocol message of that exposure's sessions, in and out, with the message name, request number, size, and for answers the result code and the time from request to answer in milliseconds, which is how long the real OPC server took. Item values are not written.
4. **`spancom log tail [--lines N]`** shows the last lines of the service log (default 50).

Decisions: ADR-0038 (*provisional*): file names, sizes and number of old files; which records go to the event log; the trace as protocol messages on the server-side node with timings.

## Tests (written first)

- `core.log_async_sink_order_and_overflow`: lines arrive in order; at the queue limit lines are dropped and the count is reported in a later line.
- The size limit: the existing `core.log_file_rotation` (WP-1.1) already checks that no file passes the limit and no extra old file appears.
- `core.log_event_log_sink`: a warning with a unique text is found when reading back the Application event log.
- `config.trace_field`: `exposures[].trace` read, written and checked; a change of only `trace` is its own kind of change, not one that ends sessions.
- `connector.trace_per_exposure`: with trace on for one exposure, OPEN and READ of its session produce lines with the name, request number, result and milliseconds; a session on another exposure produces none; switched off while the session runs, no more lines.
- `service.log_file_and_level`: the host writes `spancom.log` with the start; the level raised to debug while running gives debug lines.
- `service.trace_toggles_while_running` (acceptance): two nodes; a client reads; no trace; `trace` switched on in the server side's configuration; the next read appears in `trace.log`; switched off; the next read does not.
- `cli.log_commands`: `log tail` shows the last lines; `log trace` sets and clears the flag and refuses an unknown exposure. `cli.later_packages_answer_code_3` loses its two `log` entries, as these commands are no longer placeholders (as WP-4.3 did for `check preflight`).

## Sub-tasks

1. Brief, ADR-0038, progress.
2. Tests with empty functions (they fail).
3. Log writer thread and event log sink (M-11).
4. Configuration field and change kind (M-02).
5. Trace in the connector (M-07).
6. Host: log file, event log, records, live level and trace (M-01).
7. Commands `log tail` and `log trace`; the tool shows the trace flag.
8. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `0% tests passed, 7 tests failed out of 7`.
- **Sub-task 3, correction of a new test before it ever passed:** `core.log_async_sink_order_and_overflow` wrote its last line straight after releasing the held writer, while the queue could still be full; that line was then (correctly) dropped. The test now waits for the queue to empty before writing it. The expected lines are unchanged.
- **Sub-task 3, log writer and event log:** all log tests pass, five runs in a row (`100% tests passed, 0 tests failed out of 7` each). Report line: `log: 4 log lines were dropped (the log writer could not keep up)`; the event was found in the Application log as event 2, type warning.
- **Sub-task 4, configuration field:** `exposures[].trace` read, written and checked; a change of only `trace` is its own kind (`traces_changed`). Two test changes, disclosed:
  - `core.config_writes_every_field` (WP-1.1) compares the exact text of a written file. The format gains a field (ADR-0038), so its expected text gains `"trace": false` for the exposure; nothing else in it changes.
  - `config.trace_field` (new, never passed) parsed a configuration built only for comparisons, which the validation refuses as a whole file. It now round-trips a complete one; its expected results are unchanged.
- **Sub-task 5, trace in the connector:** connector tests `100% tests passed, 0 tests failed out of 20`. Lines:
  ```
  exposure=Sim ch=1 OPEN id=1 bytes=29 -> OPEN_ACK bytes=84 result=0x00000000 ms=203
  exposure=Sim ch=1 READ id=4 bytes=13 -> READ_RESULT bytes=32 result=0x00000000 ms=0
  ```
- **Sub-task 6, service host:** `spancom.log` (start, stop, configuration changes, link up and down, start-up problems, watchdog), the event log in service mode, `trace.log` with the switch read from the live exposure table. `service.log_file_and_level` and `service.trace_toggles_while_running` pass. Log excerpt:
  ```
  INFO    service: started: node node-a, server-side, build SpanCOM OPC Tunneler 0.1.0 (modern, x64), ...
  INFO    config: configuration changed: exposures added 1, removed 0, changed 0, trace switched 0, log level debug
  DEBUG   config: link to-client: 1 exposure(s) in force
  INFO    service: stopped
  ```
  Acceptance: `trace: exposure=SpanCOM.TestSim.1 ch=1 READ id=13 bytes=13 -> READ_RESULT bytes=32 result=0x00000000 ms=0`; `READ_RESULT lines: 1 while on, 1 after one more read with the trace off`.
- **Sub-task 7, commands:** `spancom log tail [--lines N]` and `spancom log trace <progid> on|off [--link <link>]`; `expose list` and the tool's overview show "trace on". `cli.later_packages_answer_code_3` no longer lists the two `log` commands (they are real now). Command-line and tool tests `100% tests passed, 0 tests failed out of 20`.
- **Sub-task 8, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 349
  modern:        100% tests passed, 0 tests failed out of 349
  modern-asan:   100% tests passed, 0 tests failed out of 349
  ALL STEPS PASSED (full)
  ```

## Result

Done. DGN-002 and DGN-003 hold; the size limit holds (`core.log_file_rotation`) and the trace toggles while running (`service.trace_toggles_while_running`). Decision ADR-0038 (*provisional*). The logging level of WP-4.4 now reaches the running log.
