# WP-1.4 — Codec: frames, message set, VARIANT encoding, limits, tunnel error codes

- **Phase:** 1. **Module:** M-04 (Part 2, 6.5). **Requirements closed:** DA-004, for the encoding. Groundwork for NFR-004: every length and count is checked before allocating; the fuzzing follows in WP-1.8.
- **Branch:** `wp/1.4-codec`. **Model:** Opus. **Depends on:** WP-1.1.

## Scope

Built (decisions in ADR-0012):

1. **Wire primitives** (`src/codec/wire.h`).
   - A writer: little-endian integers, IEEE 754 reals kept bit-exact, byte strings, strings (UTF-8 with length, lossless for unpaired surrogates, null-BSTR marker), 64-bit UTC timestamps.
   - A reader that checks every length and count against a limit, and against the bytes actually left, before it allocates anything.
   - Every failure names its check, for example `limit.string`.
2. **Frames** (`src/codec/frame.h`).
   - A 16-byte header: payload length, message type, flags, channel, sequence. A frame encoder.
   - A stream decoder that cuts frames out of a byte stream and joins more-follows fragments per channel. It enforces the frame, message and reassembly limits, refuses unknown flags and a broken sequence, and refuses a compressed frame unless compression was negotiated. Decompression itself is WP-1.7.
3. **Values** (`src/codec/value.h`): a platform-neutral representation of a VARIANT, covering the set cited in `tests/citations/variant-types.md`.
   - Scalars, and arrays with their element type, dimensions and bounds.
   - Arrays of VARIANT may contain values, with nesting limited.
   - Encoding and decoding are bit-exact.
4. **COM conversion** (`src/codec/com_variant.h`): VARIANT to value and back, with SAFEARRAY handling. Types that cannot be tunnelled are refused: interfaces, records, by-reference.
5. **Messages** (`src/codec/messages.h`).
   - Numeric codes for every message of Part 2, Appendix B.
   - Layouts and encode/decode of the link-level messages: HELLO, HELLO_ACK, KEEPALIVE, KEEPALIVE_ACK, CREDIT, ERROR, CLOSE.
   - The request-identifier envelope used by every OPC request and response.
6. **Tunnel error codes** (`src/codec/tunnel_errors.h`): facility 0x0A5 with the customer bit; codes and plain-language texts.
7. **Protocol description** (`docs/protocol/AJTP.md`): the frame, the flags, the primitives, the value encoding, the message code table, the link-level layouts and the error codes. It is updated by each later package.

Not built here:

- the OPC message layouts (Phase 2, against the specifications; ADR-0012);
- compression (WP-1.7);
- the link state machine and version negotiation (WP-1.5).

## Acceptance (Part 3, 3.2)

TC-111, TC-112; round-trip of every type bit-exact.

| Test case | How it is proven |
|---|---|
| TC-111 Data types | Every carried type goes VARIANT → value → bytes → value → VARIANT, and the result is compared bit by bit with the input: scalars at boundary values (minimum, maximum, zero, negative zero, NaN with its payload, infinities, denormals); empty and null; strings that are empty, null, contain an embedded NUL, contain non-ASCII text and contain unpaired surrogates; DECIMAL and CY extremes; arrays of every element type, empty arrays, multi-dimensional arrays with non-zero lower bounds, and arrays of VARIANT containing mixed values and nested arrays |
| TC-112 Limits | For every limit, a frame or message just above it is refused with the named check, and one exactly at the limit is accepted. A hostile count (for example an array claiming 2 000 000 000 elements in a 20-byte payload) is refused without the process allocating memory for it; the test measures the process's peak memory around the call |

## Module sheet (M-04)

| Field | Content |
|---|---|
| Inputs | Bytes from the TLS session; messages and values to encode |
| Processing | Frame cutting and reassembly; field-by-field decoding with limit checks; encoding into a growing buffer |
| Outputs | Complete messages (type, channel, payload); encoded frames; errors that name the failed check |
| Error conditions | Truncated input; a length or count over its limit or over the bytes left; unknown flag bits; a sequence gap; a compressed frame when compression is off; invalid UTF-8; an unknown value type; an over-deep array of VARIANT; fragments of one message that change type |
| Handling | The decoder stops at the first failure and returns the named check. The link layer (WP-1.5) closes the link with an ERROR message naming it (Part 2, 5.5 "Robustness"). Nothing partially decoded is passed on |
| Limits (defaults) | Frame payload 1 MiB; message 16 MiB; reassembly 32 MiB across all channels, and 256 channels reassembling at once; string 1 MiB; byte string 16 MiB; array 4 000 000 elements and 8 dimensions; VARIANT nesting 4; generic list count 100 000 |
| Threads and locks | None. A decoder belongs to one link and is used by one thread at a time |
| Performance | One pass. Fixed-size array elements are copied as one block. No copy between the frame decoder and the message decoder beyond reassembly |
| Tests | Below |

## Expected results with citations

- VARIANT type facts: `tests/citations/variant-types.md` (Windows SDK headers).
- IEEE 754 bit patterns (NaN payloads, signed zero, denormals) are constructed from their bit patterns in the test, not taken from a table.
- No OPC behaviour is involved.

## Tests written first

| Test | Proves |
|---|---|
| `codec.wire_primitives` | Little-endian layout; reals bit-exact; strings including null marker and unpaired surrogates; truncation detected |
| `codec.wire_limits` | String, byte-string and count limits named; lengths larger than the remaining input refused before allocation |
| `codec.frame_round_trip` | Header layout byte by byte; frames split arbitrarily across feeds are recovered |
| `codec.frame_fragments` | More-follows reassembly, interleaved across channels; a fragment that changes type is refused |
| `codec.tc112_frame_limits` | Frame, message and reassembly limits, unknown flags, sequence gap, compressed-when-off: each refused with its named check; exactly at the limit accepted |
| `codec.tc112_no_allocation_on_hostile_counts` | Peak process memory does not grow on hostile counts |
| `codec.tc111_scalars` | Every scalar type, boundary values, through COM VARIANT, bit-exact |
| `codec.tc111_strings` | Empty, null, embedded NUL, non-ASCII, unpaired surrogates |
| `codec.tc111_arrays` | Every element type; empty; multi-dimensional with lower bounds; arrays of VARIANT with nesting |
| `codec.unsupported_types_refused` | VT_DISPATCH, VT_UNKNOWN, VT_RECORD, VT_BYREF refused with the tunnel error |
| `codec.value_limits` | Nesting depth, dimensions and element count limits on decode |
| `codec.messages_link_level` | HELLO, HELLO_ACK, KEEPALIVE(_ACK), CREDIT, ERROR, CLOSE round trip; field limits |
| `codec.tunnel_errors` | Codes have severity and customer bits and facility 0x0A5; each has text; unknown code gives a generic text |

## Files allowed to change

`src/codec/**`, `src/CMakeLists.txt`, `tests/codec/**`, `tests/CMakeLists.txt`, `tests/citations/**`, `docs/protocol/**`, `docs/wp/WP-1.4.md`, `docs/adr/ADR-0012*`, `docs/PROGRESS.md`.

## What needs the owner

Nothing now. The OPC DA specifications are needed before Phase 2 (VR-1); they are already under "Owner actions open".

## Sub-tasks

1. Brief (this file), ADR-0012, citation and progress entry.
2. Tests first, with stubs: they compile and fail.
3. Wire primitives and frames.
4. Values and COM conversion.
5. Link-level messages, tunnel errors, protocol description.
6. Full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 135
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 135
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 135
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Found during the run:

- **The AddressSanitizer build found a real defect.** The codec's `Reader` kept a reference to the limits it was given, and callers that passed a temporary (`Reader r(data, size, codec::Limits())`) left it pointing at freed stack memory. The reader now keeps its own copy. The ordinary builds had passed by luck.
- Static analysis asked for the results of `SafeArrayAccessData` to be checked in the test helpers.
- One hand-written double bit pattern in a test label was wrong (−657 434.0). It was checked with Python and corrected, before any run.
