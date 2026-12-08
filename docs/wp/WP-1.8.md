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

## Findings and checks (8 December 2026)

1. **The fuzzer was proven able to find a real defect.**
   - The decompressor's offset check was removed on purpose, and the fuzzer run against it for 20 s.
   - Release build: `FINDING: crash in target decompress`, input saved (36 bytes).
   - AddressSanitizer build: `FINDING: Debug-library check failed in target decompress`, input saved.
   - The check was restored; nothing of it was committed.
   - On the way, the fuzzer was made to report Debug-library checks and "invalid parameter" stops, which otherwise end the program silently or wait on a dialog.
2. **Finding: the JSON writer lost the type of whole-valued doubles (WP-1.1 code).**
   - In the legacy build the input `-0e2` read as the double −0.0, was written as `-0`, and read back as the integer 0, so the sign and the type were lost.
   - Fix: a double that would print like an integer keeps a fraction part (`-0.0`, `2.0`).
   - New unit test `core.json_writer_double_keeps_type`: it failed before the fix and passes after it.
   - The configuration file has only integers, so no configuration was affected.
3. **Memory growth limits.**
   - The AddressSanitizer build keeps freed memory in a quarantine. The fuzz tests run there with `ASAN_OPTIONS=quarantine_size_mb=4`.
   - The growth limit is 16 MiB in that build and 4 MiB in the others. A real leak over the 24-hour run would exceed both by far.

## Files allowed to change

`tests/fuzz/**`, `tests/peer/**`, `tests/CMakeLists.txt`, `tests/link/**` (shared helpers), `docs/wp/WP-1.8.md`, `docs/PROGRESS.md`. Product source only to fix a finding, each recorded here.

## What needs the owner

- **Start the 24-hour fuzz run** when the build laptop can be left alone for a day. Run `tests\fuzz\run-24h.cmd` from a command prompt in `D:\Dev\OPC_Tunneler`, after `build.cmd full`. The report appears in `tests\fuzz\results\`; commit it, or tell the next session.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Fuzzer and targets; scripted-peer tests; first runs (and fixes for anything found).
3. 24-hour run script; full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 197
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 197
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 197
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Evidence printed by the tests:

- **Fuzzer, modern build, 35 s trial** (every target took its 5-second share): between 4.7 and 7.8 million inputs per target, no findings, memory growth at most 1 164 KiB.
- **Scripted peer:** every misbehaviour was answered with ERROR naming the check:
  - `limit.frame_payload`, `format.sequence`, `format.flags`, `format.compression`;
  - `state.unexpected`, `state.duplicate`, `format.type`, `format.truncated`;
  - `credit.exceeded`, `state.unknown_request`.
  After three misbehaving connections the link served a well-behaved one.
- **Link-level fuzz over TLS, 20 s:**

  | Build | Connections with mutated frames | Memory growth after warm-up |
  |---|---|---|
  | Modern | 277 | 172 KiB |
  | Legacy | 270 | 512 KiB |
  | AddressSanitizer | 86 | 2 476 KiB |

- **The 24-hour script was tried for 30 s** in the AddressSanitizer build: `RESULT: PASS`. The trial report was not kept.

**TC-114 status:** the tools are ready and short runs pass in every build. The 24-hour run waits for the owner (Owner actions open).
