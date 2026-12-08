# WP-1.8 — Protocol fuzzing and a scripted peer

- **Phase:** 1. **Modules:** M-04, M-05 (tests). **Requirements closed:** NFR-004, for the protocol layers. "Never reaches COM" is shown again in Phase 2.
- **Branch:** `wp/1.8-fuzzing`. **Model:** Opus. **Depends on:** WP-1.7.

## Scope

Built (test tools, not shipped):

1. **Fuzzer** (`tests/fuzz/`, program `spancom-fuzz`). Each target takes arbitrary bytes and must survive them:

   | Target | What it feeds |
   |---|---|
   | `frames` | The frame decoder, with compression allowed; the bytes are cut into random feed sizes |
   | `messages` | Every link-level message decoder (HELLO … ENROL_ACK) |
   | `values` | The VARIANT value decoder, then encode, decode again and compare |
   | `decompress` | The decompressor |
   | `json` | The JSON reader |
   | `config` | The configuration reader |
   | `pairing` | The pairing-file reader |

   - **Inputs:** valid encodings built in code (one seed corpus per target), mutated by bit flips, random bytes, "interesting" values (0, 0x7F, 0x80, 0xFF, 0xFFFF, 0x7FFFFFFF, 0xFFFFFFFF) written at random places, insertions, deletions, duplicated chunks and splices of two inputs.
   - **Checks:** any crash prints a stack trace and saves the input to a file. An input that takes longer than 1 s is reported as a hang and saved. Process memory is sampled during the run, and growth after the warm-up beyond 4 MiB fails the run.
   - **Short runs** (15 s per target) are part of the test suite in every build, the AddressSanitizer build included, so that memory errors are caught as well as crashes.
2. **24-hour run** (`tests/fuzz/run-24h.cmd`): every target in turn in the AddressSanitizer build for 24 hours, with a report file. This is the TC-114 acceptance run. It occupies the build laptop for a day, so the owner starts it (see "What needs the owner").
3. **Scripted peer** (`tests/peer/`). A test node that speaks TLS and raw frames to a real link, to check the link's reaction to a misbehaving peer:
   - an oversized frame; a broken sequence; unknown flags; a compressed frame without agreement;
   - a message before HELLO; a second HELLO; an unknown message type after "up"; a truncated HELLO;
   - credit exceeded; a response for an unknown request.
   In each case the link sends ERROR naming the check and closes. The test reads the ERROR from the wire, and the link keeps serving a well-behaved peer afterwards.
4. **Link-level fuzz** (`peer.fuzz_frames_over_tls`): the scripted peer sends mutated frame streams over real TLS connections to a listening link for a fixed time. The link must never crash, must close each bad connection, and its memory must not grow.

## Acceptance (Part 3, 3.2)

TC-114: "24 hours of fuzzing without crash, hang or memory growth".

- The tools, the short runs in the suite, and the scripted-peer conformance tests are done in this package.
- The 24-hour run itself is a long run on the build laptop. Its report goes to `tests/fuzz/results/`. Gate G-1 needs it.

## Module sheet

Test tools only; no product module changes unless a fuzz finding requires a fix. Any such fix is listed below with its finding.

## Expected results with citations

No OPC behaviour. The checks named are those of the protocol description (`docs/protocol/AJTP.md`).

## Tests written first

| Test | Proves |
|---|---|
| `fuzz.<target>_short` (7 tests) | 15 s per target; no crash, no hang, no memory growth |
| `peer.conformance_*` (10 tests) | The link's reaction to each misbehaviour above: ERROR with the named check, connection closed |
| `peer.fuzz_frames_over_tls` | Link-level fuzz for 20 s |

## Files allowed to change

`tests/fuzz/**`, `tests/peer/**`, `tests/CMakeLists.txt`, `tests/link/**` (shared helpers), `docs/wp/WP-1.8.md`, `docs/PROGRESS.md`. Product source only to fix a finding, each recorded here.

## What needs the owner

- **Start the 24-hour fuzz run** when the build laptop can be left alone for a day. Run `tests\fuzz\run-24h.cmd` from a command prompt in `D:\Dev\OPC_Tunneler`, after `build.cmd full`. The report appears in `tests\fuzz\results\`; commit it, or tell the next session.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Fuzzer and targets; scripted-peer tests; first runs (and fixes for anything found).
3. 24-hour run script; full run (`build.cmd full`) reported verbatim; merge; progress updated.
