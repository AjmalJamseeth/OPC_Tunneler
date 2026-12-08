# ADR-0013 — Own frame compressor instead of LZ4 (for now)

- **Date:** 8 December 2026. **Work package:** WP-1.7. **Status:** *provisional*.

## Context

NET-004: frames may be compressed; compression is negotiated and can be switched off. Part 2, 6.2 names LZ4 as the candidate, with its licence (BSD-2-Clause) still marked **[confirm]**. Accepting a third-party licence is the owner's decision, and adding a component also means vendoring its sources and keeping it in the licence register.

## Decision

The product compresses frame payloads with its own small compressor, `src/codec/compress.h`, about 200 lines:

- it is an LZ77-style byte compressor, with literal runs and back-references within a 64 KiB window;
- the decompressor checks every length and offset against the input and against the declared output size before writing anything (NFR-004);
- the output size is limited by the frame limit.

A frame is sent compressed only when that makes it smaller (TC-113). Compression is used only when both sides announce capability bit 0 in HELLO and the link's configuration allows it.

## Evidence

- `codec.compress_*` tests: round trip of compressible, incompressible, empty and random data.
- Every corruption of a compressed stream tried by the tests is refused without reading or writing outside the buffers.
- TC-113 in the link tests.

## Alternatives considered

- **LZ4, BSD-2-Clause.** Faster and much more tested; the obvious choice once the owner has confirmed the licence.
  - It can replace the own compressor without breaking old nodes: a new capability bit would announce it, and nodes that only know bit 0 keep using this format.
  - Until then the own compressor costs nothing in licences.
- **zlib (zlib licence).** It compresses better, but it is slower, and its build and register entry make it the same kind of decision as LZ4.

## Consequences

- The compressor is ours to maintain. Its decompressor parses data from the peer, so it is part of the fuzzing in WP-1.8.
- The compression ratio is lower than LZ4's. For OPC traffic (repeated item handles and similar values) it is good enough; it is measured in the performance work (WP-5.4).

## Owner

Informed in `docs/PROGRESS.md`. Optional decision: accept LZ4 (BSD-2-Clause) for a later version. Nothing waits for it.
