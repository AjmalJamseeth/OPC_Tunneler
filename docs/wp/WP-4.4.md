# WP-4.4 — Changes applied while running

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-02 (configuration store), with M-01 (service host) and M-07 (connector). **Requirement:** CFG-007.
- **Branch:** `wp/4.4-live-changes`. **Depends on:** WP-4.1.
- **Acceptance (Part 3, 3.5):** an exposure added while a client is connected appears without a restart; other sessions are not disturbed.

## What changes, in plain words

1. **The running node notices a changed configuration.** Every status interval (1 s), the service looks at `config.json`. When the file has changed, it is read and checked like at start-up (CFG-002, CFG-003). A file with an error is refused: the running configuration stays, and the error is shown in the status (`config_error`), so the tool and `spancom status` can show it. The tool and `spancom config set` / `expose` need no extra step: saving is enough.
2. **What applies at once (CFG-007):**
   - **Exposures added:** a client can open the server at once, and it is marked "exposed" in the server list the peer sees.
   - **Exposures removed:** new opens are refused at once. Sessions already open on that server are ended: their clients receive the OPC shutdown request with the reason "The tunnel's configuration for this server changed", and calls after that fail.
   - **Exposures changed** (read-only flag, item rules): the same as removed and added again. Open sessions on that server are ended with the shutdown request; a client that connects again gets the new rules. Rules are therefore never half-applied to a running session.
   - **Store-and-forward size** of an exposure: applies to sessions opened afterwards; open sessions keep the size they started with.
   - **Logging level:** applies at once; the status shows the level in force.
   - **Sessions on any exposure that did not change are not touched.**
3. **What needs a restart**, because it changes the node's identity, its network listeners or the OPC servers registered with Windows: node name, role, service account, links, and remotes (the OPC servers this node offers to local clients). The new values are stored, the node keeps running with the old ones, and the status says `restart_needed` with the list of what changed. The tool shows this with a "Restart the service" hint.

Decisions: ADR-0036 (*provisional*): ending sessions of a changed exposure rather than changing rules under a running session; which settings need a restart.

## Tests (written first)

- `config.change_classification`: old and new configurations compared: exposures added, removed and changed (read-only, rules, buffer), logging level, and each restart-needed field.
- `connector.end_sessions_of_exposure`: two sessions on two exposures; ending one exposure's sessions sends a SHUTDOWN_NOTICE on that session only, its next call is answered "no session"; the other session reads on.
- `service.live_exposure_added` (the acceptance): two nodes in one test program. The server side exposes the test server under one name; a second name for the same test server is registered for the test. A client on the client side opens the first and reads. Then the second exposure is added to the server side's `config.json`. Within a few seconds a client opens the second and reads; the first client's session was never ended and reads on, with no shutdown request.
- `service.live_exposure_removed`: removing the exposure ends its session with the shutdown request and refuses a new open.
- `service.live_config_error_kept`: a broken `config.json` is refused, the node runs on with the previous configuration, and the status shows the error.
- `service.live_restart_needed`: changing a link's port is stored, the link keeps its old port, and the status says `restart_needed` naming it.

## Sub-tasks

1. Brief, ADR-0036, progress.
2. Tests, with empty functions (the tests fail).
3. Change classification (M-02).
4. Connector: end the sessions of an exposure (M-07).
5. Host: watch the file, apply, status fields (M-01); logging level.
6. Tool and `spancom status`: the new status fields.
7. Full run in every build, analysis, result in this brief, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `8% tests passed, 11 tests failed out of 12`. The one passing is `config.change_none` (no change found between equal configurations, which the empty function also returns).
- **Sub-tasks 3 to 6, the code** (written together and committed as one step): change comparison (`src/core/config_diff.*`), `Connector::end_sessions_of`, the host's reload in the supervisor with the status fields `log_level`, `config_error` and `restart_needed`, an audit record `config` for each applied change, the tool's "Restart needed" and "Running configuration" rows, and two lines in `spancom check link`. The new tests in the modern build: `100% tests passed, 0 tests failed out of 12`. Acceptance output:

  ```
  before the change: open of the second exposure 0xA0A50004
  after the change: open 0x00000000 after 797 ms
  first session: status ok, no shutdown request
  ```
  and for the removal: `shutdown request: "The tunnel's configuration for this server changed"`.
- **Sub-task 7, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 337
  modern:        100% tests passed, 0 tests failed out of 337
  modern-asan:   100% tests passed, 0 tests failed out of 337
  legacy-analyze: test_service.cpp(594): warning C6031: Return value ignored: 'StringFromGUID2'
  ```
  The analysis finding was in the new test helper; its return value is now checked. Afterwards: all three analysis builds clean; `service.live_*` 4/4 in the legacy and modern builds.

## Result

Done. CFG-007 holds for exposures, rules and the logging level as shown in the status; the logging level reaches a running log once WP-4.6 adds one. Decision ADR-0036 (*provisional*).
