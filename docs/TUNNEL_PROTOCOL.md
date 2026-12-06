# Tunnel protocol (outline)

**Draft 0 - 6 December 2026.** This is the outline. Step T-02 turns it into the full definition with every field, and from then on every change raises the version number.

## Principles
- One TCP connection per pair of copies, inside TLS (1.2 or later). Either side may open it, as set.
- After TLS, each side sends **Hello**: protocol version, product version, role, and proof of the shared secret. A mismatch that cannot work together is refused with a readable reason.
- Messages are length-prefixed binary frames: type, request number, body. Unknown types are answered with "not supported", never guessed.
- Requests from the client side are answered by the server side. Data changes flow from server side to client side without a request.
- OPC calls stay local on each computer; the tunnel carries their content, not COM.
- A keep-alive every few seconds; silence beyond the limit closes the link and marks all values bad.

## Message groups

| Group | Messages | Notes |
|---|---|---|
| Session | Hello, HelloReply, KeepAlive, Close, Error | version and role check |
| Servers | ListServers, ServerStatus | the OPC DA servers reachable at the server side |
| Browse | Browse, BrowseReply, ItemProperties | hierarchical and flat |
| Groups | AddGroup, RemoveGroup, SetGroupState | update rate, deadband, active |
| Items | AddItems, RemoveItems, ValidateItems | returns a handle and the data type per item |
| Data | DataChange, Read, ReadReply, Refresh | value, quality, time stamp; values batched per frame |
| Write | Write, WriteReply | refused unless enabled on both copies |
| Status | Statistics | counters for the status window |

## Data
Value types cover the automation types classic OPC uses (boolean, integers, floating point, text, date, and arrays of these). Quality is the classic OPC 16-bit quality word, passed through unchanged. Time stamps are UTC with 100-nanosecond resolution, passed through unchanged.

## Who else speaks this
The SCADA core (`SCADA_APP`, step R-29) implements this protocol directly, so this document is the contract between the two repositories.
