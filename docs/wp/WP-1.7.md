# WP-1.7 — Channels, request table, credit flow control, merge rule, compression, bounded queues

- **Phase:** 1. **Module:** M-05 (session part) and M-04 (compression). **Requirements closed:** TUN-003, NET-004, NET-005, NFR-002, NFR-003.
- **Branch:** `wp/1.7-channels`. **Model:** Opus. **Depends on:** WP-1.5, WP-1.6.

## Scope

Built:

1. **Compression** (`src/codec/compress.h`, ADR-0013).
   - An own LZ77-style compressor, used per frame and only when it makes the frame smaller (NET-004, TC-113).
   - It is used only when both sides announce capability bit 0 and the link's configuration allows it.
   - The frame decoder decompresses each frame before joining fragments. Every length and offset is checked first (NFR-004).
2. **Channel layer, the "mux"** (`src/link/mux.h`), on top of a link.
   - **Channels (TUN-003):** any number of channels per link. Ids are allocated by the side that opens them: the dialing side uses odd numbers, the listening side even ones, so the two never collide. Messages on different channels do not wait for each other.
   - **Request table** (Part 2, 5.5 "Request and response"):
     - a request gets a request id and completes **exactly once**: with the response, with TUNNEL_E_TIMEOUT after the call time-out, or at a link break;
     - a request never sent fails with TUNNEL_E_LINK_DOWN; one sent but unanswered fails with TUNNEL_E_INTERRUPTED (ADR-0014);
     - a response for an unknown id is a protocol error;
     - nothing is retransmitted, so nothing is executed twice (NFR-003);
     - a time-out does not take the link down (Part 2, 5.6).
   - **Credit flow control (NET-005):**
     - each side grants the other a window in bytes per channel (initially 256 KiB) and grants more with CREDIT as its application consumes;
     - a sender without credit keeps messages in a bounded queue per channel.
   - **Merge rule (Part 2, 5.5 "Flow control"):** a message sent with a merge key replaces a queued message with the same key, so only the newest value per key waits. The facade will use one key per item for data changes, and will not use keys when store-and-forward is on.
   - **Bounded queues (NFR-002):**
     - per channel 1 MiB, and per link 16 MiB in total;
     - a message without a merge key that does not fit is refused with TUNNEL_E_BUSY. It is never silently dropped and never allowed to grow memory.
   - **Batching:** messages queued for the same channel are flushed together when credit arrives. Batching data changes per group update is the facade's job (Phase 2), on top of this.

Not built here:

- the OPC message layouts (Phase 2);
- store-and-forward (WP-3.3);
- the tunnel's status items (WP-4.x).

## Acceptance (Part 3, 3.2)

TC-109, TC-110 (read under ADR-0014), TC-113.

| Test case | How it is proven |
|---|---|
| TC-109 Flow control | A receiver stops consuming. The sender keeps producing updates for 1 000 items (merge key per item) for 3 seconds. The sender's queued bytes stay under the channel limit the whole time, and its process memory does not grow beyond a bound. When the receiver resumes, the last value it gets for every item is the newest one sent |
| TC-110 Exactly once (ADR-0014) | 100 000 write requests over a link that is cut 50 times at random moments; each cut is a reset through the relay, followed by reconnection. Every request completes exactly once. Executed writes are a subset of done ∪ interrupted. No request that failed link-down was executed. No request was executed twice. executed − done ≤ interrupted. The numbers are printed |
| TC-113 Compression | Compressible payloads arrive identical and travel compressed (the frame flag is counted). Incompressible payloads (random bytes) arrive identical and travel uncompressed. With compression switched off on either side, nothing is compressed |

## Module sheet (M-05, session part)

| Field | Content |
|---|---|
| Inputs | Messages from the layers above (channel, type, payload, optional merge key, optional request); messages from the link |
| Processing | Channel table; credit accounting per channel and direction; per-channel queues with merging; request table with time-outs on the timer service |
| Outputs | Messages to the layers above, in order per channel; request completions; CREDIT messages |
| Error conditions | Queue full; no credit; request time-out; link down; response with an unknown id; credit overflow (a peer granting absurd credit); a message on a channel that was never opened |
| Handling | Full queue: TUNNEL_E_BUSY. Time-out: TUNNEL_E_TIMEOUT, link stays up. Link down: every outstanding request fails (interrupted or link-down) and the queues are emptied. Protocol errors close the link with a named check |
| Limits | Queue 1 MiB per channel and 16 MiB per link; outstanding requests 10 000 per link; channels 65 536 per link; credit grant at most 16 MiB |
| Threads and locks | One mutex for the mux state. Messages go to the link outside it. Completions and messages are delivered with no lock held |
| Tests | Below |

## Expected results with citations

No OPC behaviour.

## Tests written first

| Test | Proves |
|---|---|
| `codec.compress_round_trip` | Compressible, incompressible, empty, single byte, long runs, random data |
| `codec.compress_hostile_input` | Truncations, bad offsets and over-long lengths are refused without out-of-bounds access |
| `codec.frame_compressed_fragments` | Compressed fragments are decompressed and joined |
| `mux.channels_independent` | Two channels; one has no credit and its sends wait, while the other keeps flowing |
| `mux.request_response_and_timeout` | Responses matched by id; a missing response gives TUNNEL_E_TIMEOUT and the link stays up; a late response is ignored (counted), not a protocol error |
| `mux.unknown_response_is_protocol_error` | A response for an id never sent closes the link with `state.unknown_request` |
| `mux.queue_limits` | Merge replaces; a non-mergeable message over the limit gives TUNNEL_E_BUSY |
| `mux.tc109_flow_control` | TC-109 |
| `mux.tc110_exactly_once` | TC-110 under ADR-0014 |
| `mux.tc113_compression` | TC-113 |

## Change to an earlier test (8 December 2026)

WP-1.4's `codec.tc112_frame_limits` fed the decoder a frame flagged "compressed" whose payload was the placeholder "x". At the time the decoder only passed compressed frames on, without decompressing them. Since the real decompressor (sub-task 3), "x" is malformed compressed data and is rightly refused, so the test failed. The test's intent is unchanged: a compressed frame is accepted once compression has been agreed. It now uses a genuinely compressed payload, and checks additionally that "x" is refused with `format.compressed_data`. The assertions themselves were not weakened.

## Files allowed to change

`src/codec/**`, `src/link/**`, `tests/codec/**`, `tests/link/**`, `tests/mux/**`, `tests/CMakeLists.txt`, `docs/protocol/AJTP.md`, `docs/adr/ADR-0013*`, `docs/adr/ADR-0014*`, `docs/wp/WP-1.7.md`, `docs/PROGRESS.md`.

## What needs the owner

- **ADR-0014 (decision needed):** the reading of TC-110. Phase 1 does not wait for it.
- ADR-0013: optionally accept LZ4 later.

## Sub-tasks

1. Brief, ADR-0013, ADR-0014, progress entry.
2. Tests first, with stubs: they compile and fail.
3. Compressor and compressed frames.
4. Mux: channels, credit, queues and merging, request table.
5. Protocol description; full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 173
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 173
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 173
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Measurements printed by the tests:

- **TC-109** (receiver stopped; 1 000 items with a merge key each; window 16 KiB):

  | Build | Updates sent in 3 s | Largest sender queue | Peak memory growth |
  |---|---|---|---|
  | Legacy | 3 687 000 | 12 000 bytes | 364 KiB |
  | Modern | 7 026 000 | 12 000 bytes | 524 KiB |

  When reading resumed, the newest value of every item arrived.
- **TC-110** (ADR-0014): see the table in ADR-0014. Over 100 000 writes and 50 resets, nothing was executed twice, no "link down" write was executed, and executed − done ≤ interrupted.
- **TC-113:** compressible text went as 1 compressed frame; random data went uncompressed; with compression switched off on either side, nothing was compressed.
- **Unknown response:** `protocol error: state.unknown_request: a response for request 123456, which was never sent`.

Adjustments for the AddressSanitizer build, which uses the Debug libraries and is several times slower:

- TC-110 runs 20 000 writes with 10 resets there; the full 100 000 with 50 runs in the legacy and modern builds.
- TC-109 runs with ASan's freed-memory quarantine limited to 8 MiB (`ASAN_OPTIONS`), so that its memory check keeps its meaning.
- TC-109 now uses a 16 KiB window in every build, and checks that the sender really had to wait. Under the AddressSanitizer build the 256 KiB default window was never filled, which would have made the test prove nothing.
