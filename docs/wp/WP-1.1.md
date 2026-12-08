# WP-1.1 — Core library: errors, logging base, configuration store

- **Phase:** 1. **Module:** M-02 (Part 2, 6.5). **Requirements closed:** CFG-001. Groundwork for DGN-002 (logging; rotation and event log completed in Phase 4) and CFG-007 (change notification; applying changes while running is done by the modules that use them).
- **Branch:** `wp/1.1-core-library`. **Model:** Opus. **Depends on:** WP-0.1. Started under the owner exception of ADR-0009.

## Scope

Built:

1. **Errors** (`src/core/error.h`): one error type (code, message, Windows error number) and a result type `Result<T>` used by every module instead of exceptions at module boundaries. A function that formats a Windows error number as text.
2. **Logging base** (`src/core/log.h`): levels error, warning, info, debug, trace; one line per record in a fixed format (UTC time with milliseconds, level, thread, component, message); a memory sink for tests and a file sink with a size limit and rotation. Control characters in messages are escaped, so text that comes from a peer or an OPC server cannot forge log lines.
3. **JSON reader and writer** (`src/core/json.h`): own code (ADR-0010). Strict RFC 8259: no comments, no trailing commas, duplicate keys refused, invalid UTF-8 refused, nesting depth and file size limited. Every value remembers its line and column, so that errors can name them.
4. **Configuration model and validation** (`src/core/config.h`): the file of Part 2, Appendix C with the field table below. Unknown keys are refused (a misspelt key would otherwise be silently ignored). Cross-checks: names unique, every exposure and remote names a link that exists, exposures only for the server-side role, remotes only for the client-side role.
5. **Configuration store** (`src/core/config_store.h`): load, validate, keep the last good configuration active when a new file is invalid, save atomically, notify subscribers after a change.

Not built here: address and range checks of `allow` and `address` (WP-1.2, transport); pairing data and the authorised-peer list (WP-1.6); applying a change while running (the modules, CFG-007); the Windows event log, log retention by age, the trace (Phase 4, DGN-002, DGN-003).

## Acceptance (Part 3, 3.2)

"An invalid file is refused with line and reason and the last good one stays active; a kill during save leaves a valid file."

## Module sheet (M-02)

| Field | Content |
|---|---|
| Inputs | The configuration file `%ProgramData%\SpanCOM OPC Tunneler\config.json` (Part 2, 6.8), or a path given by the caller; a configuration object to save |
| Processing | Read the whole file (limit 4 MiB) → JSON parse with positions → validate against the field table → build the configuration object. Save: write the text, read it back through the same validation, write to `config.json.tmp`, flush to disk, keep the previous file as `config.json.bak`, rename the temporary file over `config.json` |
| Outputs | The active configuration; an error with file, line, column, path (for example `links[1].keepalive_ms`) and reason; notifications to subscribers |
| Error conditions | File missing; not readable; too large; not JSON; not valid against the table; written by a newer schema version; disk full or rename refused during save |
| Handling | Load: the active configuration does not change; the error is returned for the log and the tools. At start-up with no active configuration, an invalid `config.json` is reported and `config.json.bak` is tried; when the backup is used, that is reported too. Save: the old file stays in place on any failure; a left-over `config.json.tmp` is never read and is overwritten by the next save |
| Limits | File 4 MiB; JSON depth 32; string 64 KiB; array 4096 elements; object 256 members; links 64; exposures 1024; remotes 1024; allow entries 256 per link; rule patterns 1024 per list. The file is local and written by an administrator, but the limits keep a damaged file from exhausting memory |
| Threads and locks | One mutex protects the active configuration. Subscribers are called after the mutex is released, with a copy. No COM or network call is made |
| Performance | Load and save of a 1 MiB file well under one second; not on any data path |
| Tests | Below |

### Field table (Part 2, Appendix C; ranges from Part 2, 5.6)

| Field | Type | Required | Default | Rule |
|---|---|---|---|---|
| `schema` | integer | yes | — | 1. A larger number: "written by a newer version" |
| `node.name` | string | yes | — | 1–64 characters |
| `node.role` | text | yes | — | `server-side`, `client-side` or `both` |
| `service.account` | string | no | empty (the installer's choice) | 0–256 characters |
| `service.log_level` | text | no | `info` | `error`, `warning`, `info`, `debug`, `trace` |
| `links[].name` | string | yes | — | 1–64 of letters, digits, `.`, `_`, `-`; unique |
| `links[].mode` | text | yes | — | `listen` or `dial` (NET-003) |
| `links[].address` | string | for `dial` | empty (all local addresses when listening) | 0–255 characters; form checked in WP-1.2 |
| `links[].port` | integer | no | 0 = the default port (chosen in WP-1.2) | 0–65535 |
| `links[].peer_fingerprint` | string | no | empty (not paired) | empty, or 64 hexadecimal digits, optionally in pairs separated by `:` |
| `links[].allow` | array of strings | no | empty | up to 256 entries; form checked in WP-1.2 |
| `links[].keepalive_ms` | integer | no | 2000 | 250–60000 |
| `links[].missed` | integer | no | 3 | 2–10; `keepalive_ms × missed` at least 750 (REL-001) |
| `links[].call_timeout_ms` | integer | no | 30000 | 1000–600000 |
| `links[].reconnect.first_ms` | integer | no | 1000 | 500–10000 |
| `links[].reconnect.max_ms` | integer | no | 30000 | 5000–300000, and not below `first_ms` |
| `links[].compression` | boolean | no | true | (NET-004) |
| `exposures[].link` | string | yes | — | names a link |
| `exposures[].server` | string | yes | — | ProgID, 1–255 characters; one exposure per link and server |
| `exposures[].read_only` | boolean | no | **true** | Safe default: writes must be enabled on purpose (SEC-006) |
| `exposures[].rules` | object | no | absent = no item rules | `browse`, `read`, `write`: arrays of patterns. When `rules` is present, a missing list means "nothing allowed" (SEC-007) |
| `exposures[].buffer.enabled` | boolean | no | false | (REL-006) |
| `exposures[].buffer.max_mb` | integer | no | 64 | 1–4096 |
| `remotes[].link` | string | yes | — | names a link |
| `remotes[].server` | string | yes | — | ProgID on the server node, 1–255 characters |
| `remotes[].local_progid` | string | no | = `server` (TUN-004) | 1–255 characters; unique among remotes |
| `remotes[].quality_on_loss` | text | no | `bad-comm-failure` | only `bad-comm-failure` in R1 (REL-002) |
| `remotes[].status_branch` | string | no | `_SpanCOM` (ADR-0003) | 0–64 characters; empty switches the branch off (DGN-001) |

Exposures are allowed only when the role is `server-side` or `both`; remotes only when it is `client-side` or `both`.

## Expected results with citations

No OPC behaviour. The JSON rules follow RFC 8259 (IETF, December 2017), sections 2 to 8; the cases below are written from those sections, not from an OPC specification.

## Tests written first

| Test | Proves | Fails before implementation because |
|---|---|---|
| `core.error_*` | Error codes, messages, Windows error text, `Result<T>` | Stub returns nothing |
| `core.log_*` | Level filter, line format, escaping of control characters, file rotation at the size limit | Stub writes nothing |
| `core.json_*` | Valid documents parse; each RFC 8259 violation is refused with the right line and column; duplicate key, bad UTF-8, depth and size limits; writer round-trip | Stub refuses everything |
| `core.config_*` | Every field: default, range, type, unknown key, cross-check, role rule; errors name line and path; save and load give the same configuration | Stub refuses everything |
| `core.store_invalid_keeps_last_good` | Acceptance, first half | Stub |
| `core.store_backup_at_startup` | Start-up with a damaged file falls back to the backup and says so | Stub |
| `core.store_notifies_subscribers` | Subscribers called once per change, not on a refused load | Stub |
| `core.store_kill_during_save` | Acceptance, second half: a helper program saves in a loop and is killed 25 times at random moments; after each kill the file loads and is one of the two configurations being saved | Stub |

### Check of the kill test (8 December 2026)

A test that cannot fail proves nothing, so the kill test was run once against a deliberately broken save that writes `config.json` in place instead of through the temporary file. The first version of the helper did not catch it: a save was a single system call, so a kill almost never landed inside it. The helper now pauses after each 64 KiB chunk (a test hook, `set_write_hook_for_tests`, unused in the product), and the random kill delay spans about three save cycles. Result against the broken save: `[ FAIL ] core.store_kill_during_save (16 failed checks)`, e.g. `config.json: line 8245, column 92: not valid JSON: unexpected end of document inside a string`. Against the real save: `25 kills: file was A 6 times, B 19 times`, `[  OK  ]`. The broken code was not committed.

## Files allowed to change

`src/core/**`, `tests/unit/**`, `tests/CMakeLists.txt`, `docs/wp/WP-1.1.md`, `docs/adr/ADR-0010*`, `docs/PROGRESS.md`.

## What needs the owner

Nothing. The own JSON code is a provisional decision (ADR-0010) because it avoids a new third-party licence.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first, with stub implementations: they compile and fail.
3. Errors and logging base.
4. JSON reader and writer.
5. Configuration model and validation.
6. Configuration store and the kill test.
7. Full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 72
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 72
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 72
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Notes from the run:

- The first full run found an intermittent TLS handshake failure. It was a real defect: the crypto library was not thread-safe. It was fixed on its own branch first (ADR-0005 addendum).
- The AddressSanitizer build runs the kill test with a smaller file and 5 rounds instead of 25. Its Debug libraries make the JSON work about 200 times slower: 3 s instead of 16 ms.
- Static analysis asked for `GetTickCount64` in two test files.
