# ADR-0012 — Protocol encoding: frames, strings, error facility, message layouts

- **Date:** 8 December 2026. **Work package:** WP-1.4. **Status:** *provisional*.

## Context

Part 2, 5.5 fixes the frame header fields, and 5.4 the outline of the value encoding. Appendix B lists the messages, and leaves numeric codes and field layouts to WP-1.4 and WP-1.5. Part 2, 5.4 also says tunnel failures use "one facility of error codes defined in WP-1.4". Four details are not fixed by the specification.

## Decisions

1. **Frame length field.** It holds the length of the payload only, not counting the 16-byte header. A frame is the 16-byte header followed by that many bytes. The maximum payload is 1 MiB (Part 2, 5.5); a larger message is split into frames with the more-follows flag. Frames of different channels may interleave, so a large message on one channel does not hold up the others (Part 2, 5.5, "Channels").
2. **Strings.**
   - UTF-8 with a 32-bit length (Part 2, 5.4). One addition makes them lossless (DA-004): a BSTR containing an unpaired UTF-16 surrogate encodes that surrogate the way UTF-8 encodes any other character (a three-byte form, known as WTF-8). Valid text is ordinary UTF-8, byte for byte.
   - The length value 0xFFFFFFFF marks a null BSTR, which COM distinguishes from an empty one.
3. **Tunnel error codes.**
   - These are HRESULTs with the severity bit and the customer bit set, facility **0x0A5**: `0xA0A5nnnn`.
   - The customer bit guarantees that no Microsoft or OPC Foundation code can collide with them. The OPC Foundation codes are not to hand (VR-1), so a range inside their facility could not be checked.
   - `FAILED()` is true for all of them. The facade's `GetErrorString` will return the text (Phase 2). The list is in `src/codec/tunnel_errors.h` and in `docs/protocol/AJTP.md`.
4. **Message layouts: split by package.**
   - WP-1.4 assigns numeric codes to every message of Appendix B. It defines the layouts of the link-level messages (HELLO, HELLO_ACK, KEEPALIVE, KEEPALIVE_ACK, CREDIT, ERROR, CLOSE) and the common building blocks: integers, strings, byte strings, timestamps, values (VARIANT), and the request identifier that starts every request and response.
   - The layouts of the OPC messages (session, group, item, input/output, browse) carry OPC structures. They are defined in the Phase 2 packages that implement them, against the OPC specifications (VR-1), and added to the same description.

## Evidence

- Tests `codec.*` (WP-1.4 brief) in both builds.
- VARIANT type facts are cited in `tests/citations/variant-types.md`.

## Alternatives considered

- **Strings as UTF-16 bytes.** Lossless and simple, but it contradicts Part 2, 5.4 ("UTF-8 with length") and doubles the size of ASCII item names.
- **Strict UTF-8, replacing unpaired surrogates.** This breaks DA-004 ("carried without loss") for the rare server that sends such strings.
- **Error codes inside FACILITY_ITF without the customer bit.** These could collide with OPC Foundation codes that cannot be checked yet.
- **OPC message layouts now.** They would be written from memory of the OPC structures, which the working rules forbid. Each would be revised anyway once the specifications are read.

## Consequences

- The protocol description `docs/protocol/AJTP.md` grows with each package; NET-009 publishes it.
- The facade must turn a null-BSTR marker back into a null BSTR, not an empty one.

## Owner

Informed in `docs/PROGRESS.md`. No decision needed now; the error code range appears in the manual.
