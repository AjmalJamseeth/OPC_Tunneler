# WP-1.2 — Transport: sockets on completion ports, listener and dialer, default port, allow-list

- **Phase:** 1. **Module:** M-03 (Part 2, 6.5). **Requirements closed:** NET-001 (the transport part; the "one connection carries everything" part closes with channels in WP-1.7), NET-003, NET-006, SEC-004.
- **Branch:** `wp/1.2-transport-sockets`. **Model:** Opus. **Depends on:** WP-1.1.

## Scope

Built:

1. **Addresses and the allow-list** (`src/core/net_address.h`, in the core library because the configuration validation needs it):
   - IPv4 and IPv6 addresses;
   - ranges in prefix form (`10.1.2.0/24`, `fd00::/8`) and single addresses;
   - host-name syntax (RFC 1123).
   An IPv4 peer that arrives on a dual-stack socket as `::ffff:a.b.c.d` is matched as IPv4. The configuration now refuses a malformed `allow` entry or `address`.
2. **I/O service** (`src/transport/io_service.h`): one Windows completion port and a pool of worker threads (Part 2, 6.4, "one network input/output pool").
3. **Connection** (`src/transport/tcp.h`): overlapped receive and send; a bounded send queue; reading that can be paused (for the flow control of WP-1.7); graceful close and abort; exactly one "closed" notification with the reason.
4. **Listener:**
   - accepts with `AcceptEx` on the configured port;
   - with no bind address it uses a dual-stack socket, so one listening port serves IPv4 and IPv6;
   - `SO_EXCLUSIVEADDRUSE` stops another program taking over the port.
   The source address is checked against the allow-list as soon as the connection is accepted, before a single byte is read or written. A refused connection is reset and reported once through a "refused" event, which the audit log (WP-3.2) will record.
5. **Dialer:**
   - resolves names (`getaddrinfo`) and tries each address in turn with a time-out;
   - the attempt runs on its own short-lived thread, because name resolution on the legacy systems can only block;
   - the connected socket is handed to the I/O service.
   Listening and dialing do not depend on the OPC role (NET-003).
6. **Default port 4855** (ADR-0011), used when a link's `port` is 0.

Not built here:

- TLS (WP-1.3);
- reconnect timing and the link state machine (WP-1.5);
- channels and credit (WP-1.7);
- the audit file (WP-3.2): this package delivers the refused-connection event that the audit file will record.

## Acceptance (Part 3, 3.2)

TC-101 to TC-104.

| Test case | What this package proves | Remainder |
|---|---|---|
| TC-101 Single port | The listener opens exactly one listening socket, on the configured port; a dual-stack listener serves IPv4 and IPv6 on that one port | "5 exposures, 10 sessions over one connection" needs channels: repeated in WP-1.7 |
| TC-102 Dial direction | A node that dials has no listening socket at all (checked in the operating system's TCP table for that process) while its link is up | — |
| TC-103 Address forms | A connection is made with an IPv4 address, an IPv6 address and a host name | — |
| TC-104 Allow-list | A peer outside the list is closed before any byte is exchanged; exactly one refused event, carrying the peer address | The event becomes an audit record in WP-3.2 |

## Module sheet (M-03, transport part)

| Field | Content |
|---|---|
| Inputs | Link configuration: mode, address, port, allow-list; bytes to send |
| Processing | Completion port with worker threads; one outstanding receive (64 KiB) per connection; one send in flight at a time from a queue; accept → allow-list check → connection; resolve → connect with a time-out → connection |
| Outputs | Received bytes, in order, through a data callback; a closed callback with the reason; refused-connection events; dial results |
| Error conditions | Port in use; access denied; name not found; connection refused; time-out; reset by the peer; send queue full |
| Handling | Every error becomes an `Error` with the Windows error number. A full send queue refuses the new data rather than growing (NFR-002). A refused or failed connection never reaches the layers above |
| Limits | Receive buffer 64 KiB per connection; send queue 8 MiB per connection by default; 4 accepts outstanding per listener; dial time-out 10 s per address by default; at most 16 addresses tried per name |
| Threads and locks | Worker threads call the callbacks. Each connection has one mutex for its queue and state, and it is never held while calling a callback, sending or receiving. Callbacks of one connection never run at the same time as each other |
| Performance | No copy of received data beyond the receive buffer, which goes straight to the callback; batching comes in WP-1.7 |
| Tests | Below |

**Allow-list when empty — replaced on 8 December 2026: the owner decided that an empty allow-list admits nobody (ADR-0011, addendum).** The original provisional text follows. an empty `allow` list on a listening link means "any source address". The certificate pinning of WP-1.3 and WP-1.6 still refuses unknown peers. The service writes a warning to its log for such a link. The other choice, "empty means nobody", would make a freshly paired link fail until the list is filled in. This is reversible; see "What needs the owner".

## Expected results with citations

No OPC behaviour. The address forms follow RFC 4291, section 2.2 (IPv6 text form), RFC 4632, section 3.1 (prefix notation) and RFC 1123, section 2.1 (host names). The address `no-such-host.invalid` is guaranteed not to resolve (RFC 6761, section 6.4).

## Tests written first

| Test | Proves | Fails before implementation because |
|---|---|---|
| `core.net_address_*` | Parsing of addresses, ranges and host names; matching, including IPv4-mapped IPv6 | Stub |
| `core.config_allow_and_address_forms` | The configuration refuses malformed `allow` entries and addresses with the line and the reason | Stub accepts anything |
| `transport.tc101_one_listening_port` | TC-101 transport part | Stub |
| `transport.tc102_dialer_has_no_listener` | TC-102, with a helper process that dials | Stub |
| `transport.tc103_ipv4` / `_ipv6` / `_hostname` | TC-103 | Stub |
| `transport.tc104_refused_before_any_byte` | TC-104 | Stub |
| `transport.allow_list_admits_listed` | Listed peers are accepted | Stub |
| `transport.echo_16_mib` | 16 MiB echoed bit-exact in both directions | Stub |
| `transport.many_connections` | 32 connections at the same time, each echoing | Stub |
| `transport.send_queue_limit` | A send beyond the queue limit is refused, not queued | Stub |
| `transport.peer_close_reported_once` | Closed callback exactly once, on peer close and on abort | Stub |
| `transport.dial_refused` / `dial_unknown_name` | Connection refused and a name that does not exist give the right error codes | Stub |
| `transport.port_in_use` | A second listener on the same port fails with a clear error | Stub |
| `transport.stop_after_closing_everything` | After the listener is stopped and the connections are aborted, the I/O service stops within 2 s with no operation outstanding and no callback afterwards | Stub |

### Correction to a test written first (8 December 2026)

`transport.tc101_one_listening_port` first failed with `listening ports of this process: 53743 53743`. Windows lists a dual-stack socket, one socket serving IPv4 and IPv6, in both its IPv4 table and its IPv6 table. So the one socket appeared twice, and the test's assumption that it would appear once was wrong. TC-101's objective is a single port, so the check now requires exactly one distinct port number, the configured one. A second listening port would still fail it. This is a correction of the measurement, not of the requirement; the owner is told in the progress file.

## Files allowed to change

`src/core/net_address.*`, `src/core/config.*`, `src/core/CMakeLists.txt`, `src/transport/**` (except `tls_trial`), `src/CMakeLists.txt`, `tests/unit/**`, `tests/transport/**`, `tests/CMakeLists.txt`, `docs/wp/WP-1.2.md`, `docs/adr/ADR-0011*`, `docs/PROGRESS.md`.

## What needs the owner

- Nothing blocks. To confirm when convenient:
  - **default port 4855** (ADR-0011): registering it with IANA is optional, free, and an outside action, so it is his call;
  - **an empty allow-list admits any address**, with a log warning. The alternative is "empty means nobody".

## Sub-tasks

1. Brief (this file), ADR-0011 and progress entry.
2. Tests first, with stubs: they compile and fail.
3. Addresses, allow-list and configuration checks.
4. I/O service and connection.
5. Listener with allow-list; dialer.
6. Full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 97
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 97
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 97
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Evidence printed by the tests, from one run:

- TC-102: `helper pid 2872: 0 listening sockets, 1 connection(s) to port 52731`.
- TC-104: `client recv: -1 (error 10054)` (a reset, no data) and `refused event: 127.0.0.1:…`.
- `transport.dial_refused` takes about 2 s. That is normal: Windows retries a refused connection attempt before it gives up.

Windows functions this package adds to the legacy build, all present since Vista / Server 2008:

- `CancelIoEx`, `inet_ntop` and `inet_pton`;
- dual-stack sockets (`IPV6_V6ONLY` = 0);
- `AcceptEx` and `GetAcceptExSockaddrs`, loaded through `WSAIoctl`.

The lab run of the product (from Phase 2 on) covers them.

A TC-102 run once failed after 30 s, inside a full run straight after a rebuild, and could not be reproduced in 49 later runs. The likely cause is a slow first start of the freshly built helper program. The test now allows 60 s for the helper's connection and prints the time it took.
