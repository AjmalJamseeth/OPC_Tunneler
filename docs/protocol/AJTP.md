# AJTP — protocol description (working name)

Status: **in progress**. Each work package adds its part. This document becomes the published protocol description of NET-009 (R2). The decisions behind it are in ADR-0012, and the requirements in Part 2, 5.5.

| Part | Fixed in | State |
|---|---|---|
| Transport, TLS policy | WP-1.2, WP-1.3 | Done |
| Frames, primitives, values, message codes, link-level messages, error codes | WP-1.4 | Done (this version) |
| Version negotiation, keep-alive timing, link states | WP-1.5 | Done |
| Pairing (ENROL) | WP-1.6 | Done |
| Channels, credit, merge rule, compression | WP-1.7 | Done |
| OPC messages: session, group, item, input/output, notification | WP-2.1 | Done (DA 2.05a; section 6c) |
| OPC messages: browse, properties | WP-2.5 | Done |
| OPC messages: DA 3.0 (WP-2.6, parked), replay (WP-2.8) | Phase 2 | Open |

## 1. Layers

TCP, one connection per link, on the configured port (default 4855, ADR-0011). Inside it, TLS 1.2 or 1.3 with mutual certificates and fingerprint pinning (policy in `src/transport/tls.h`). Inside TLS, a stream of frames.

## 2. Frames

All numbers are little-endian.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Payload length: the bytes after this 16-byte header |
| 4 | 2 | Message type (section 5) |
| 6 | 2 | Flags: bit 0 compressed, bit 1 more follows; all other bits must be zero |
| 8 | 4 | Channel: 0 is control |
| 12 | 4 | Sequence number: 0 for the first frame in each direction of a link, then +1 per frame (wrapping at 2^32) |

- A frame payload is at most 1 MiB. A longer message is split into frames of the same type and channel; all but the last carry "more follows".
- Frames of different channels may interleave. A message, once joined, is at most 16 MiB.
- A receiver closes the link with an ERROR message naming the failed check when any of these happens:
  - a payload length is over the limit;
  - an unknown flag is set;
  - the sequence number is out of order;
  - a frame is compressed but compression was not agreed;
  - a fragment changes the message type;
  - a joined message is too large;
  - more than 256 channels, or more than 32 MiB in total, are being joined at once.

## 3. Primitives

| Type | Encoding |
|---|---|
| u8, u16, u32, u64, i8 … i64 | Little-endian, two's complement |
| f32, f64 | IEEE 754 bit pattern, copied unchanged (NaN payloads and signed zero kept) |
| bytes | u32 length, then the bytes |
| text | u32 length, then UTF-8 |
| string | u32 length, then UTF-8. An unpaired UTF-16 surrogate is encoded as a three-byte form, like any code point below U+10000. A pair is always one four-byte form. The length 0xFFFFFFFF marks a null string, with no bytes following |
| timestamp | u64: 100 ns intervals since 1601-01-01 UTC (Part 2, 5.4) |
| count | u32. It may not exceed the list limit (100 000 by default), nor what the remaining payload can hold at the minimum size of one item |

## 4. Values (VARIANT)

A value is a u16 type code (the COM VARENUM value), followed by:

| Type | Body |
|---|---|
| VT_EMPTY (0), VT_NULL (1) | Nothing |
| VT_I1 (16), VT_UI1 (17) | 1 byte |
| VT_I2 (2), VT_UI2 (18), VT_BOOL (11) | 2 bytes (VT_BOOL as stored, normally 0 or 0xFFFF) |
| VT_I4 (3), VT_UI4 (19), VT_INT (22), VT_UINT (23), VT_R4 (4), VT_ERROR (10) | 4 bytes |
| VT_I8 (20), VT_UI8 (21), VT_R8 (5), VT_CY (6), VT_DATE (7) | 8 bytes (VT_DATE is the OPC date value, a double) |
| VT_BSTR (8) | string |
| VT_DECIMAL (14) | u8 scale, u8 sign, u32 hi32, u64 lo64 |
| VT_ARRAY (0x2000) with an element type | See below |

An array is encoded as:

- u8 number of dimensions (1 to 8);
- for each dimension, u32 element count and i32 lower bound;
- then the elements, in safe-array memory order. Fixed-size elements form one block; strings and decimals follow one after another; VT_VARIANT elements are values. Nesting is limited to 4 levels.

The total number of elements may not exceed 4 000 000. In addition, the memory that the decoded values of one message would take may not exceed 64 MiB (check `limit.memory`); a receiver counts it before allocating.

The element type is any fixed-size type above, VT_BSTR, VT_DECIMAL or VT_VARIANT. Interface pointers, records and by-reference values are not carried; the tunnel reports TUNNEL_E_TYPE_NOT_SUPPORTED instead. The type facts are cited in `tests/citations/variant-types.md`.

## 5. Message types

The ranges are 0x00xx control, 0x01xx pairing, 0x02xx discovery, 0x03xx session, 0x04xx group, 0x05xx item, 0x06xx input/output, 0x07xx notification, 0x08xx browse and 0x09xx replay. In the group and item ranges, a request has an odd code and its result the next even code.

| Code | Name | Code | Name |
|---|---|---|---|
| 0x0001 | HELLO | 0x0501 | ADD_ITEMS |
| 0x0002 | HELLO_ACK | 0x0502 | ADD_ITEMS_RESULT |
| 0x0003 | KEEPALIVE | 0x0503 | VALIDATE_ITEMS |
| 0x0004 | KEEPALIVE_ACK | 0x0504 | VALIDATE_ITEMS_RESULT |
| 0x0005 | CREDIT | 0x0505 | REMOVE_ITEMS |
| 0x0006 | ERROR | 0x0506 | REMOVE_ITEMS_RESULT |
| 0x0007 | CLOSE | 0x0507 | SET_ACTIVE |
| 0x0101 | ENROL | 0x0508 | SET_ACTIVE_RESULT |
| 0x0102 | ENROL_ACK | 0x0509 | SET_DATATYPE |
| 0x0201 | LIST_SERVERS | 0x050A | SET_DATATYPE_RESULT |
| 0x0202 | SERVER_LIST | 0x050B | SET_DEADBAND |
| 0x0301 | OPEN | 0x050C | SET_DEADBAND_RESULT |
| 0x0302 | OPEN_ACK | 0x050D | SET_SAMPLING |
| 0x0303 | CLOSE_SESSION | 0x050E | SET_SAMPLING_RESULT |
| 0x0304 | GET_STATUS | 0x0601 | READ |
| 0x0305 | STATUS | 0x0602 | READ_RESULT |
| 0x0306 | SHUTDOWN_NOTICE | 0x0603 | WRITE |
| 0x0401 | ADD_GROUP | 0x0604 | WRITE_RESULT |
| 0x0402 | ADD_GROUP_RESULT | 0x0605 | ASYNC_READ |
| 0x0403 | SET_GROUP_STATE | 0x0606 | ASYNC_WRITE |
| 0x0404 | SET_GROUP_STATE_RESULT | 0x0607 | REFRESH |
| 0x0405 | REMOVE_GROUP | 0x0608 | CANCEL |
| 0x0406 | REMOVE_GROUP_RESULT | 0x0609 | READ_COMPLETE |
| 0x0701 | DATA_CHANGE | 0x060A | WRITE_COMPLETE |
| 0x0801 | BROWSE | 0x060B | CANCEL_COMPLETE |
| 0x0802 | BROWSE_RESULT | 0x0901 | REPLAY_BEGIN |
| 0x0803 | GET_PROPERTIES | 0x0902 | BUFFERED_DATA |
| 0x0804 | PROPERTIES | 0x0903 | REPLAY_END |
| 0x050F | ITEM_ATTRIBUTES (ADR-0024) | 0x0510 | ITEM_ATTRIBUTES_RESULT |

Every OPC request and its response begin with a u32 request identifier (Part 2, 5.5 "Request and response").

## 6. Link-level messages (channel 0)

| Message | Payload |
|---|---|
| HELLO | u16 n (1 to 16), n × u16 protocol versions; text node identifier (≤ 64 bytes); text build (≤ 128 bytes); u64 capability bits; timestamp clock |
| HELLO_ACK | u16 version adopted; u64 agreed capability bits; timestamp clock |
| KEEPALIVE | u64 token |
| KEEPALIVE_ACK | u64 token, returned unchanged (round-trip time) |
| CREDIT | u32 bytes granted on the frame's channel |
| ERROR | u32 code; text check name (≤ 64 bytes); text explanation (≤ 1024 bytes). The link is closed after it |
| CLOSE | u32 code; text reason (≤ 1024 bytes) |
| ENROL | bytes token (exactly 32 bytes); text node identifier (≤ 64 bytes) |
| ENROL_ACK | u32 code (0 = accepted); text (≤ 1024 bytes) |

Capability bits: bit 0 = compression (used from WP-1.7). Other bits are reserved and sent as zero. The agreed set is the bitwise AND of both sides.

## 6a. Link establishment and supervision (WP-1.5)

1. As soon as TLS is up, each side sends HELLO with the versions it supports. This build supports version **1**.
2. On receiving the peer's HELLO, a side takes the highest version both lists share.
   - If there is none, it sends ERROR with check `version.none` and a text naming both lists, then closes. Both sides do this, so both report the reason.
   - Otherwise it answers with HELLO_ACK: the adopted version and the agreed capabilities.
3. The link is up when the peer's HELLO_ACK names the same version. A second HELLO, or a HELLO_ACK out of order, is a protocol error (`state.duplicate`, `state.unexpected`). So is any message on another channel before the link is up.
4. **Keep-alive:**
   - each side sends KEEPALIVE every interval (default 2 s, range 250 ms to 60 s). It may send up to one supervision tick early (a fifth of the interval, at most 100 ms), never late;
   - the receiver answers with KEEPALIVE_ACK carrying the token unchanged. The token is the sender's clock (timestamp), so the sender gets the round-trip time.
5. **Loss detection:** any bytes received count as a sign of life. When nothing has arrived for interval × missed (default 3, range 2 to 10; at least 750 ms in total), the link is down.
6. **Errors:** a frame that breaks a rule closes the link with ERROR, whose check names the rule (section 2, and the field checks of section 6). ERROR and CLOSE from the peer end the link with the peer's reason.
7. **Reconnection** (by the dialing side only):
   - the first delay is 1 s, doubling up to 30 s, each with ±20 % random spread;
   - the delay returns to the first value after the link has been up;
   - after a refused peer certificate the next delay is the maximum.
   The listening side waits. A new authenticated connection from the same peer replaces an old one.
8. **Pairing (WP-1.6):**
   - The exporting node writes a pairing file (JSON). Its fields are `spancom_pairing` (1), `node`, `link`, `address`, `port`, `fingerprint`, `token` (64 hexadecimal digits) and `expires` (`YYYY-MM-DDTHH:MM:SSZ`, by default 24 hours ahead). The exporter keeps only the SHA-256 of the token.
   - A listening node accepts a certificate in TLS that is not in its authorised-peer list only while an enrolment is open for that link.
   - Such a connection must send ENROL with the token before anything else. Anything else first is refused with ERROR `enrol.required`.
   - A valid token is voided, and the peer's fingerprint goes into the list; then ENROL_ACK and the HELLO exchange follow. Otherwise the answer is ERROR `enrol.invalid`, `enrol.used` or `enrol.expired`.
   - The importer pins the fingerprint from the file and sends ENROL first. After ENROL_ACK it adds the exporter to its own list and never sends the token again.
   - An expired token stays on record for 24 hours, so that a late importer is told `enrol.expired` rather than refused without a reason.
9. **Clock difference:** taken from the HELLO clock at connection. It is shown in the status, and never applied to data (REL-010).

## 6b. Channels, requests, credit, compression (WP-1.7)

1. **Channels:** channel 0 is the link's control channel. Every other channel is opened by one side and used by both: the dialing side opens odd numbers, the listening side even numbers.
2. **Requests:** a request and its response both begin with the same u32 request id (section 5 says which types are requests and which are responses).
   - The requester completes each request exactly once: with the response, with TUNNEL_E_TIMEOUT, with TUNNEL_E_LINK_DOWN (never sent) or with TUNNEL_E_INTERRUPTED (sent, no answer before the link broke; ADR-0014). Nothing is retransmitted.
   - A response for an id that was never sent is a protocol error (`state.unknown_request`). A response that arrives after its time-out is ignored.
3. **Credit:** each side allows the other 256 KiB per channel at the start of a connection.
   - A sender may send a message when its remaining credit covers it, or when less than a quarter of the window is outstanding (sent but not yet granted back). Both sides use the same window size; it is not negotiated.
   - The receiver grants more with CREDIT on that channel as its application consumes, in steps of at least a quarter of the window, at most 16 MiB per message.
   - Sending beyond the credit is a protocol error (`credit.exceeded`).
4. **Merge rule:** while a message waits for credit, a newer message with the same merge key replaces it, so only the latest value per item is sent (Part 2, 5.5). Messages without a key are never dropped. When the queue is full (1 MiB per channel, 16 MiB per link), they are refused locally with TUNNEL_E_BUSY.
5. **Compression** (when capability bit 0 is agreed):
   - each frame's payload is compressed on its own, and is sent compressed only when that makes it smaller; the frame flag marks it;
   - the format is the own LZ77-style format of ADR-0013 (`src/codec/compress.h`): u32 size, then sequences of literals and back-references within 64 KiB;
   - a receiver decompresses each frame before joining fragments, checking every length and offset; malformed data is `format.compressed_data`.

## 6c. Session messages (WP-2.1)

**Where:** every client session has its own channel, opened by the client-side node. All its messages travel on that channel.

**Requests and responses:** these requests start with the request identifier (section 6b), and each gets exactly one response:

- OPEN, GET_STATUS;
- ADD_GROUP, SET_GROUP_STATE, REMOVE_GROUP;
- ADD_ITEMS, REMOVE_ITEMS, SET_ACTIVE, SET_DATATYPE;
- READ, WRITE.

**Messages without a response:**

- CLOSE_SESSION;
- ASYNC_READ, ASYNC_WRITE, REFRESH, CANCEL;
- from the server side: SHUTDOWN_NOTICE, DATA_CHANGE, READ_COMPLETE, WRITE_COMPLETE, CANCEL_COMPLETE.

**Handles:** groups and items are named by the real server's handles. The real server reports with the client handles chosen by the client-side node, which the server-side node passes to it unchanged.

**Results:** HRESULT values as the real server returned them, or a tunnel error code (section 7).

**Ending a session:**

- A session ends with CLOSE_SESSION from the client side, or when the link goes down.
- A session whose OPEN failed ends at once on the server side. The client side still sends CLOSE_SESSION, which then has no effect.

**Encoding:**

- Integers are little-endian (section 3).
- *flag* is one byte, 0 or 1.
- *text* is a string (section 3). The null-string marker is not allowed in these messages (check `format.null`); a NULL from COM is sent as an empty text.
- *time* is a FILETIME as u64.
- *value* is section 4.
- *n×…* is a u32 count followed by the items. Every count is checked against the list limit (100 000) and against the remaining input before anything is allocated.

| Message | Body |
|---|---|
| OPEN | exposure text (≤ 256), client name text (≤ 256), locale u32 |
| OPEN_ACK | result u32, the server status (as STATUS), then the real server's optional interfaces u32 (bit 0: IOPCBrowseServerAddressSpace) |
| STATUS | result u32, then the server status: start, current and last-update time; state u32; group count u32; band width u32; major, minor and build u16; vendor text |
| VALIDATE_ITEMS | an ADD_ITEMS body, then a blob-update flag; answered like ADD_ITEMS |
| LIST_SERVERS | (empty; a request on any channel, answered by the server-side node without a session) |
| SERVER_LIST | result u32, n× (ProgID text, description text, class text, flags u32: bit 0 DA 1.0, bit 1 DA 2.0, bit 8 64-bit view, bit 9 32-bit view, bit 10 per-user; exposed flag) |
| BROWSE | operation u8 (1 organization, 2 change position, 3 item IDs, 4 get item ID, 5 access paths), kind u32 (direction or browse type), text, data type u16, access rights u32 |
| BROWSE_RESULT | result u32, value u32 (name-space type), item ID text, n× text |
| GET_PROPERTIES | operation u8 (1 query, 2 get, 3 look up), item ID text, n× property ID u32 |
| PROPERTIES | result u32, n× (property ID u32, description text, data type u16, value, item ID text, error u32) |
| GET_STATUS | (empty) |
| CLOSE_SESSION | reason u32 |
| SHUTDOWN_NOTICE | reason text |
| ADD_GROUP | name text (≤ 256), active flag, update rate u32, client group handle u32, time-bias flag and i32, deadband flag and f32, locale u32 |
| ADD_GROUP_RESULT | result u32, server group handle u32, revised rate u32 |
| SET_GROUP_STATE | server group u32; then for each of update rate (u32), active (flag), time bias (i32), deadband (f32), locale (u32), client group (u32): a presence flag followed by the field |
| SET_GROUP_STATE_RESULT | result u32, revised rate u32 |
| REMOVE_GROUP | server group u32, force flag |
| REMOVE_GROUP_RESULT | result u32 |
| ADD_ITEMS | server group u32, n× (access path text, item ID text (≤ 4096 each), active flag, client handle u32, requested type u16, blob bytes (≤ 64 KiB)) |
| ADD_ITEMS_RESULT | result u32, n× (error u32, server handle u32, canonical type u16, access rights u32, blob bytes) |
| REMOVE_ITEMS, SET_ACTIVE | server group u32, active flag (SET_ACTIVE; 0 otherwise), n× server handle u32 |
| SET_DATATYPE | server group u32, n× server handle u32, then one requested type u16 per handle |
| ITEM_ATTRIBUTES | server group u32 (the group's item enumerator, DA 2.05a 4.5.2.7; WP-2.12) |
| ITEM_ATTRIBUTES_RESULT | result u32 (S_FALSE: no items), n× (access path text, item ID text, active flag, client handle u32, access rights u32, blob bytes, requested type u16, canonical type u16, EU type u32, EU information value) |
| REMOVE_ITEMS_RESULT, SET_ACTIVE_RESULT, SET_DATATYPE_RESULT, WRITE_RESULT | result u32, n× error u32 (one per item, in order) |
| READ | server group u32, source u8 (1 cache, 2 device), n× server handle u32 |
| READ_RESULT | result u32, n× item value |
| WRITE | server group u32, n× server handle u32, n× value (the same n; check `format.count`), account text (the calling Windows account, at most 512 bytes; ADR-0030) |
| ASYNC_READ | server group u32, transaction u32, n× server handle u32 |
| ASYNC_WRITE | server group u32, transaction u32, n× server handle u32, n× value (the same n), account text (as in WRITE) |
| REFRESH | server group u32, transaction u32, source u8 |
| CANCEL | server group u32, transaction u32 |
| DATA_CHANGE, READ_COMPLETE | client group u32, transaction u32 (0 for a change), master quality u32, master error u32, n× item value |
| WRITE_COMPLETE | client group u32, transaction u32, master error u32, n× client handle u32, then one error u32 per handle |
| CANCEL_COMPLETE | client group u32, transaction u32 |

*Item value:* client handle u32, error u32, quality u16, timestamp time, value.

## 7. Tunnel error codes

The tunnel's own HRESULTs have the severity and customer bits set and facility 0x0A5. Every other result passes through unchanged (DA-007).

| Code | Name | Meaning |
|---|---|---|
| 0xA0A50001 | TUNNEL_E_LINK_DOWN | The link to the paired node is down; the call was not sent (REL-004) |
| 0xA0A50002 | TUNNEL_E_TIMEOUT | No answer within the call time-out; reported as failed (NFR-003) |
| 0xA0A50003 | TUNNEL_E_INTERRUPTED | The link broke while the call was outstanding; reported as failed |
| 0xA0A50004 | TUNNEL_E_NOT_EXPOSED | The server is not made available to this node (SEC-005) |
| 0xA0A50005 | TUNNEL_E_READ_ONLY | The exposure is read-only (SEC-006) |
| 0xA0A50006 | TUNNEL_E_RULE_DENIED | An item rule does not allow the operation (SEC-007) |
| 0xA0A50007 | TUNNEL_E_AUDIT_FAILED | The audit record could not be written, so the write was refused |
| 0xA0A50008 | TUNNEL_E_NOT_LICENSED | The licence does not cover the feature |
| 0xA0A50009 | TUNNEL_E_PROTOCOL | The peer broke the protocol; the link was closed |
| 0xA0A5000A | TUNNEL_E_SERVER_UNAVAILABLE | The real OPC server is not available or not responding (REL-005) |
| 0xA0A5000B | TUNNEL_E_TYPE_NOT_SUPPORTED | The value's type cannot be carried |
| 0xA0A5000C | TUNNEL_E_TOO_LARGE | The value or request exceeds a limit |
| 0xA0A5000D | TUNNEL_E_BUSY | Flow control: try again |
