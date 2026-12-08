# WP-2.11 — Service host (M-01)

- **Phase:** 2, started under the owner exception ADR-0018, ahead of its place in the R1 sequence. It needs no OPC specification.
- **Module:** M-01. **Requirements:** TUN-001, TUN-002, REL-009.
- **Branch:** `wp/2.11-service-host`. **Depends on:** WP-1.1 to WP-1.9.
- **Acceptance (Part 3, 3.3):** "The same test suite passes as a service and in a console; a killed worker is detected."

## Scope

1. **Host** (`src/service/host.h/.cpp`, library `spancom_service`). It starts, in this order:
   1. the folders:
      - the data root, by default `%ProgramData%\SpanCOM OPC Tunneler` (Part 2, 6.8);
      - `identity\`;
      - `data\`;
      - `data\dumps\`, which gets the key file's access list (SYSTEM and Administrators only), because a dump contains the private key (review note R-15).
   2. the crash handler;
   3. the configuration (`config.json`, M-02);
   4. the node identity: loaded, or created and saved at first start;
   5. the peer and enrolment stores;
   6. the I/O pool and the timer thread;
   7. one link, with its channel layer, per configured link;
   8. the supervisor.

   It stops in reverse order. The role (TUN-001: server-side, client-side or both) is read and reported. The facade (M-06) and connector (M-07) hang on it when they exist (WP-2.1, WP-2.2).
2. **Status file** `data\status.json`, written atomically every second:
   - node name, role, process id, build;
   - per link: name, state, peer, last error.

   The tests read it, the same way in both modes. The tools of Phase 4 can use it too.
3. **Console mode** (`spancom console [--data <folder>]`): the same host in a console window. Ctrl+C or Ctrl+Break stops it in order (TUN-002).
4. **Service mode** (`spancom service`): entered by the Service Control Manager; the same host. Two more commands, each needing administrator rights:
   - `spancom install [--account <name> --password <pw>] [--data <folder>]`. The account is configurable (TUN-002); the default LocalSystem is *provisional*.
   - `spancom uninstall`.

   Install sets the Windows recovery actions (REL-009): restart after 5 s, 30 s and 60 s, with the failure count reset after a day. These commands are the minimum needed here; the full command line is WP-4.1.
5. **Supervisor** (REL-009 "watches its own worker threads"): every second, it sends a heartbeat through the I/O pool and through the timer thread. If either has not answered within the watchdog time (30 s, or less in tests), the host writes a dump of the hung process and ends with a failure exit code, so the recovery actions restart the service.
6. **Crash dump** (REL-009): on an unhandled exception, the host writes a minidump into `data\dumps\`, at most 5 kept, then ends.

## Tests (TB and acceptance)

| Test | Checks |
|---|---|
| `service.host_two_nodes_link_up` | Two hosts in one process, pinned identities, one listening and one dialing: both status files show the link up. The hosts stop in order |
| `service.console_process` | The same with two `spancom console` processes. Ctrl+Break ends both with exit code 0 |
| `service.watchdog_detects_stalled_worker` | A stalled I/O pool is detected within the watchdog time; a test handler replaces the exit |
| `service.crash_writes_dump` | A `spancom` process made to crash (a test-only command, enabled only by an environment variable) leaves a dump in `data\dumps\` and a failure exit code |
| `tests/service/run-as-service.cmd` | **Owner, as administrator:** installs the service with a test data folder; runs the same link-up check against it with a console host; reads back the recovery actions; uninstalls |

## What needs the owner

The service-mode run: `tests\service\run-as-service.cmd` in a command prompt opened with "Run as administrator", about 5 minutes. This session is not elevated.

## Sub-tasks

1. Brief and progress entry.
2. Host library: folders, configuration, identity, stores, links, status file; test `service.host_two_nodes_link_up`.
3. Console and service modes, install and uninstall with recovery actions; test `service.console_process`; the administrator script.
4. Supervisor watchdog and crash dumps; their tests.
5. Full run, merge, progress.

## Result (8 December 2026)

`build.cmd full`, after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 225
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 225
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 225
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Evidence printed by the tests (modern build):

- **Two hosts in one process:** `node-a: role server-side, link up, peer node-b`; `node-b: role client-side, link up, peer node-a`.
- **Two `spancom console` processes:** linked; Ctrl+Break gave `exit codes 0 / 0`, and both status files then said `stopped`.
- **Watchdog (1 s):** `detected after 906 ms: the network worker pool has not answered for 1104 ms`, with no false alarm in the healthy second before.
- **Crash:**
  - The program exited with code `0xC0000005` and left `spancom-crash-…dmp`, 84 758 bytes; the legacy build left 64 152 bytes.
  - Under AddressSanitizer the test sets `ASAN_OPTIONS=handle_segv=0`, because otherwise the checker takes the fault itself and the product's handler never runs.
- **Start without a configuration:** refused with "no usable configuration", naming the file.

**Notes:**
- An earlier full run passed every test but stopped in static analysis:
  - on the deliberate test fault, now raised explicitly;
  - on unchecked handles in `main.cpp` and in the new tests.

  All were fixed, and the full run was repeated with the result above.
- The default service account, LocalSystem, is recorded as provisional in ADR-0019.
- The host now fills the channel layer's call time-out from the configuration (review note R-16).

**Open, an owner action:** the service-mode run, `tests\serviceun-as-service.cmd`, as administrator. Until it passes, the acceptance "the same test suite passes as a service" is shown for the console only.
