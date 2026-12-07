# SpanCOM OPC Tunneler — Part 3 of 3: Development Plan, Backlog and Validation

**Deliverables in this part:** Document 8 (implementation roadmap), Document 9 (development backlog), Document 10 (testing and validation), Document 12 (execution guide), traceability, risk register, completeness review, progress register.
**Companion parts:** Part 1 (research and benchmark), Part 2 (specification).
**Prepared:** 7 December 2026 by Claude Fable 5.2, for coding by Claude Sonnet / Opus.
**Status:** plan only. No task has started. No test has been run. No validation result is claimed. Repository: `AjmalJamseeth/OPC_Tunneler`.

---

## 1. Planning assumptions

| Assumption | Value |
|---|---|
| Team | The owner (SCADA engineer, reviewer, tester on real systems); Claude Opus for the COM, protocol and security core; Claude Sonnet for tools, installer and documents; Fable or a fresh-context Opus for independent review |
| Unit of effort | Person-day equivalent (pd) of one experienced Windows C++ developer who knows COM. AI coding shortens typing. It does not shorten testing on real operating systems, review or owner decisions |
| Uncertainty | ±40 %. Widest on the DA facade (Phase 2), because behaviour differs between OPC clients, and on the one-way mode (6.8) |
| Test lab | The owner provides virtual machines for each target Windows version and at least one real legacy server image. Simulation OPC servers and at least three different OPC clients are available |
| Standards | The OPC DA 2.05a and 3.0, HDA 1.20 and A&E 1.10 specifications are to hand before the package that implements them is accepted |
| Reuse | None assumed from other AJ products in R1. The licence-file format may follow the one used in the other products |

Totals are in Section 3.9.

## 2. Document 8 — Implementation roadmap

| Master-brief phase | Packages | Tasks | Deliverables | Risks | Acceptance | Definition of Done |
|---|---|---|---|---|---|---|
| A Foundation | Phase 0; 1.1 | Repository; both tool-chains in CI; trials of tool-chain, TLS library and COM hosting on the oldest and newest systems; test lab; licence checks | A service that starts on every target system; decision records for tool-chain, TLS library and legacy minimum | Legacy tool-chain or TLS library fails on old systems | Trial programs run on every target; CI builds both variants | Decision records written; owner agrees the legacy minimum |
| B Engineering core | Phase 1; 2.1–2.13; Phase 3 | Protocol, security, DA connector and facade, link-loss rules, replay, buffer | Head-less service that tunnels DA in loop-back and between two machines | Facade corner cases; hung servers; memory and threading defects | Test cases TC-1xx to TC-4xx pass | Independent reviews 1.9 and 2.13 signed; sanitiser and fuzz runs clean |
| C Core application | Phase 4 | Command line, configuration tool, wizard, diagnostics | A product an engineer can install and pair without the manual | Scope creep in the tool | Principal workflow completed in under 15 minutes by a first-time user | Every tool action has a command; help text present |
| D Advanced features | Phase 6 (R2), Phase 7 (R3) | HDA, A&E, DA 1.0a, redundancy, one-way, UA, MQTT, bridging | Per release | One-way mode depends on diode hardware behaviour | Acceptance per package | As B and C |
| E Validation | 1.8, 1.9, 2.12, 2.13, 5.3, 5.4, 5.5, 5.8, 6.14, 7.9 | Conformance, equality, fault injection, operating-system matrix, client matrix, performance, soak, pilot | Validation report per release | Compliance tool or old system images not available | No failed test; open items of Section 4.6 printed in the release notes | Report signed by the owner |
| F Commercial readiness | Phase 5 | Licence, installer, signing, manuals, release checklist | Installers for both builds, manuals | Signature verification on old systems | Clean install, run, uninstall on every target | Checklist archived with the build hash |

Release gates: **R1** after Phase 5. **R2** after Phase 6. **R3** after Phase 7.

Milestones: **M1** Phase 0 trials decided. **M2** Protocol links two machines with pairing (end of Phase 1). **M3** First OPC client reads through the tunnel (after 2.4). **M4** DA complete with link-loss behaviour (end of Phase 2). **M5** R1 release. **M6** R2 release. **M7** R3 release.

## 3. Document 9 — Development backlog

Category for every task: OPC Classic tunnelling. Status for every task: Not started. Columns: **WP**; **Module** (Part 2, 6.5); **Scope**; **Reqs** requirement identifiers closed (ranges inclusive); **Model**; **Deps**; **Pri** P0–P3; **pd**; **Acceptance**. Each row is one issue for GitHub. The full module sheet is attached to the first task of each module.

### 3.1 Phase 0 — Set-up and trials

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 0.1 | — | Repository, CMake project, legacy and modern builds in CI, static run-time, static analysis and sanitiser build | PLT-004 | Sonnet | — | P0 | 3 | Both variants build from a clean machine with one command; the executables import no run-time library |
| 0.2 | M-03 | Trial: candidate legacy tool-chain and TLS library on Server 2008 SP2, 2008 R2, 2012, 2012 R2, and on XP SP3 and Server 2003 SP2; code-signature check on each | PLT-001, PLT-008 | Opus | 0.1 | P0 | 6 | A TLS 1.2 connection with a forward-secret authenticated suite between the oldest and the newest system; decision records for tool-chain, library and legacy minimum |
| 0.3 | — | CLAUDE.md, work-package and decision-record templates, the three parts split into docs/ | — | Sonnet | 0.1 | P0 | 1 | Present and cross-linked |
| 0.4 | — | Test lab: virtual machines per target system; two simulation OPC servers; three OPC clients; a network fault injector; scripts to reset the lab | — | Sonnet + owner | 0.1 | P0 | 5 | One script brings up a server node and a client node of any two systems |
| 0.5 | M-06 | Trial: a service that hosts a COM local server with a class registered at run time and calls back into a client, on the oldest and newest systems | — | Opus | 0.2 | P0 | 5 | A test client activates the class, calls it and receives a callback, with the service started by COM |
| 0.6 | — | Licence check: OPC Foundation terms for interface definitions and the proxy/stub redistributable; register of third-party licences | — | Sonnet + owner | — | P0 | 2 | Written note with the terms and the decision to carry or require the components |

### 3.2 Phase 1 — Transport, protocol and pairing

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 1.1 | M-02 | Core library: errors, logging base, configuration store with schema, validation and atomic save | CFG-001 | Sonnet | 0.1 | P0 | 4 | An invalid file is refused with line and reason and the last good one stays active; a kill during save leaves a valid file |
| 1.2 | M-03 | Sockets on completion ports; listener and dialer chosen independently of role; IPv4, IPv6, names; default port chosen against the IANA registry; allow-list before the handshake | NET-001, NET-003, NET-006, SEC-004 | Opus | 1.1 | P0 | 6 | TC-101 to TC-104 |
| 1.3 | M-03, M-09 | TLS integration; cipher policy; node key and certificate created at installation; secrets protected at rest | SEC-001, SEC-010 | Opus | 0.2, 1.2 | P0 | 6 | TC-201, TC-202, TC-207 |
| 1.4 | M-04 | Codec: frame, message set, VARIANT encoding for every permitted type, limits on every length and count, tunnel error codes | DA-004 | Opus | 1.1 | P0 | 8 | TC-111, TC-112; round-trip of every type bit-exact |
| 1.5 | M-05 | Link state machine: handshake, version and capability negotiation, keep-alive, round-trip time, reconnect with spread | NET-002, REL-001 | Opus | 1.3, 1.4 | P0 | 6 | TC-105 to TC-108 |
| 1.6 | M-09 | Pairing file, one-time token, authorised-peer list, revoke | SEC-002, SEC-003 | Opus | 1.5 | P0 | 5 | TC-203 to TC-206 |
| 1.7 | M-05 | Channels, request table, credit flow control, batching, merge rule, compression, bounded queues | TUN-003, NET-004, NET-005, NFR-002, NFR-003 | Opus | 1.5 | P0 | 8 | TC-109, TC-110, TC-113 |
| 1.8 | M-04, M-05 | Protocol fuzzing and a scripted peer for conformance and fault tests | NFR-004 | Sonnet | 1.7 | P0 | 5 | TC-114: 24 hours of fuzzing without crash, hang or memory growth |
| 1.9 | — | Independent review of protocol and security: design and code | — | Fable or Opus, fresh context | 1.8 | P0 | 4 | Findings closed or recorded |

### 3.3 Phase 2 — Data Access tunnel

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 2.1 | M-07 | DA connector: local activation of real servers, groups and items, sinks, mirror of facade requests | — | Opus | 1.7, 0.5 | P0 | 8 | Reads, writes and subscriptions against both simulation servers from a scripted peer |
| 2.2 | M-06 | Facade skeleton: registration per exposure with ProgID or alias, class factories, activation of the service by COM, local-only permissions, server object; required interface set transcribed from the specification | TUN-004, DA-001, SEC-009 | Opus | 0.5, 1.7 | P0 | 8 | TC-301, TC-302 |
| 2.3 | M-06 | Groups, items, handle maps, synchronous input/output, cache rule, pass-through of rates, deadband and results | DA-006, DA-007 | Opus | 2.1, 2.2 | P0 | 10 | TC-303 to TC-307 |
| 2.4 | M-06 | Asynchronous read, write, refresh, cancel; callback threads per client; order preserved | DA-005 | Opus | 2.3 | P0 | 8 | TC-308, TC-309 |
| 2.5 | M-06 | Browse and item properties, with optional cache | DA-003 | Opus | 2.3 | P0 | 5 | TC-310 |
| 2.6 | M-06, M-07 | DA 3.0 interfaces on both sides | DA-002 | Opus | 2.4 | P1 | 8 | TC-311, TC-312 |
| 2.7 | M-08 | Discovery of installed OPC servers | TUN-005 | Sonnet | 2.1 | P1 | 3 | The list equals what a reference OPC client shows on the same computer |
| 2.8 | M-05, M-06 | Link-loss behaviour, call failure on loss, session replay, server status and shutdown relay, clock difference measured and shown | TUN-006, REL-002, REL-003, REL-004, REL-010, DA-009 | Opus | 2.4 | P0 | 8 | TC-401 to TC-406 |
| 2.9 | M-07 | Supervision of real servers: hang guard, shutdown notice, automatic reconnect | REL-005 | Opus | 2.1 | P0 | 5 | TC-407, TC-408 |
| 2.10 | M-07 | Modern build: 32-bit helper for in-process servers | TUN-007 | Opus | 2.1 | P2 | 5 | A 32-bit in-process simulation server is reached from the 64-bit service |
| 2.11 | M-01 | Service host: three roles, console mode, recovery actions, worker watchdog, crash dump | TUN-001, TUN-002, REL-009 | Sonnet | 2.3 | P0 | 4 | The same test suite passes as a service and in a console; a killed worker is detected |
| 2.12 | M-06 | Public-group calls return "not implemented"; conformance run of the whole facade; equality tests through the tunnel against a direct connection | DA-010 | Opus | 2.6 | P0 | 6 | TC-313 to TC-315 |
| 2.13 | — | Independent review of COM semantics, threading and lifetime rules | — | Fable or Opus, fresh context | 2.12 | P0 | 4 | Findings closed or recorded |

### 3.4 Phase 3 — Access rules, audit and buffer

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 3.1 | M-09 | Exposure list, read-only exposures, item rules for browse, read and write; order of checks | SEC-005..007 | Opus | 2.8 | P0 | 5 | TC-208 to TC-210 |
| 3.2 | M-09 | Audit log with the calling Windows account; write refused if the audit record cannot be written | SEC-008 | Opus | 3.1 | P0 | 4 | TC-211, TC-212 |
| 3.3 | M-10 | Store-and-forward buffer: ring and file, limits, overflow rule, ordered delivery after reconnection | REL-006 | Opus | 2.8 | P1 | 8 | TC-409, TC-410 |

### 3.5 Phase 4 — Tools and diagnostics

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 4.1 | M-12 | Command line for every function; configuration export and import; exit codes | CFG-003, CFG-009 | Sonnet | 2.11 | P0 | 5 | Every command of Part 2 Section 7.2 has a test; failure gives a non-zero exit code |
| 4.2 | M-13 | Configuration tool: the windows of Part 2 Section 7.1, plain Win32 | CFG-002 | Sonnet | 4.1 | P0 | 12 | Runs on the oldest and newest targets; shows the equivalent command for each action |
| 4.3 | M-13, M-12 | Pairing wizard; firewall rule shown and applied on request; pre-flight check | CFG-004..006 | Sonnet | 4.1, 1.6 | P0 | 6 | TC-501 to TC-503 |
| 4.4 | M-02 | Changes applied while running | CFG-007 | Sonnet | 4.1 | P1 | 3 | An exposure added while a client is connected appears without a restart; other sessions are not disturbed |
| 4.5 | M-11 | Status items under a configurable branch | DGN-001 | Sonnet | 2.5 | P0 | 3 | TC-504 |
| 4.6 | M-11 | Logs with rotation; event log; trace of calls and messages per exposure | DGN-002, DGN-003 | Sonnet | 2.3 | P0 | 4 | Size limit holds; trace toggles while running |
| 4.7 | M-11 | DCOM-hardening checker | DGN-004 | Sonnet | 4.1 | P1 | 4 | TC-505 |
| 4.8 | M-11 | Support bundle with secrets removed | DGN-005 | Sonnet | 4.6 | P1 | 2 | The bundle contains no key, token or licence secret (scanned by test) |
| 4.9 | M-12 | Test client in the command line; write only when explicitly enabled | DGN-006 | Sonnet | 2.5 | P1 | 4 | Lists, browses, reads and subscribes against both simulation servers |
| 4.10 | M-13 | Live monitor | DGN-007 | Sonnet | 4.2 | P2 | 5 | Counts equal the status items |

### 3.6 Phase 5 — Hardening and Release 1

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 5.1 | M-14 | Licence file verification, feature flags, trial session timer | LIC-001..003 | Opus | 2.11 | P0 | 4 | TC-601, TC-602 |
| 5.2 | M-15 | Installer for both builds; silent switches with a configuration file; clean uninstall; portable mode; signing | PLT-006 | Sonnet | 4.2 | P0 | 6 | TC-603 |
| 5.3 | — | Operating-system matrix; every legacy system paired with every modern system; the KB5004442 scenario (old unpatched node against a hardened node) | PLT-002, PLT-003 | Sonnet + owner | 5.2 | P0 | 8 | TC-701, TC-702 |
| 5.4 | — | Performance and footprint measurement; 30-day soak run | NFR-001, PLT-005 | Opus | 3.3 | P0 | 8 | TC-801 to TC-806 |
| 5.5 | — | Client compatibility matrix with at least five OPC clients and three OPC servers | — | Sonnet + owner | 2.12 | P0 | 5 | TC-703 |
| 5.6 | — | Quick-start guide, administrator guide, troubleshooting chapter, safety statement | NFR-005, NFR-007 | Sonnet | 4.2 | P0 | 6 | The principal workflow is reproducible from the quick-start guide alone |
| 5.7 | — | Network check for unwanted connections; release checklist | NFR-006 | Sonnet | 5.2 | P1 | 2 | A network capture shows traffic to configured peers only |
| 5.8 | — | Pilot: first on the owner's test bench, then on a non-critical site link under the site's own procedures; defect fixing | — | Owner with Opus | 5.1–5.7 | P0 | 8 | Owner's acceptance |

### 3.7 Phase 6 — Release 2

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 6.1 | M-16 | HDA connector and facade: server, browser, synchronous raw, processed, at-time and attribute reads; shared service and link | HDA-001, TUN-008 | Opus | R1 | P0 | 10 | Results through the tunnel equal a direct connection on an HDA simulation server |
| 6.2 | M-16 | HDA asynchronous, update, annotation and playback relay; chunked large reads | HDA-002, HDA-003 | Opus | 6.1 | P1 | 6 | A one-million-value read stays inside the memory limit |
| 6.3 | M-17 | A&E connector and facade: event server, subscriptions, filters, sink | AE-001 | Opus | R1 | P0 | 10 | Events through the tunnel equal a direct connection, in order |
| 6.4 | M-17 | A&E area browse, condition state, refresh, acknowledgement as a write; link-loss rule | AE-002, AE-003 | Opus | 6.3 | P0 | 6 | An acknowledgement is audited and obeys read-only; a refresh follows reconnection |
| 6.5 | M-06 | DA 1.0a client support | DA-008 | Opus | R1 | P2 | 6 | A DA 1.0a test client reads and subscribes |
| 6.6 | M-19 | Second network path per link | REL-007 | Opus | R1 | P1 | 6 | Path failure moves traffic within the detection time; no call is executed twice |
| 6.7 | M-19 | Fail-over to a second server-side node or OPC server | REL-008 | Opus | 6.6 | P1 | 6 | A stopped primary server is replaced; clients see one quality transition |
| 6.8 | M-18 | One-way mode: research on diode hardware and transports, design record, sender, receiver, read-only facade | NET-008 | Opus + owner | R1 | P2 | 12 | With the return path physically blocked, the receiver shows values and their age; loss is detected and shown |
| 6.9 | M-03 | HTTP CONNECT proxy | NET-007 | Sonnet | R1 | P2 | 3 | Link through a test proxy |
| 6.10 | M-02, M-12 | Remote configuration over the tunnel by an authorised administrator | CFG-008 | Opus | R1 | P2 | 5 | An unauthorised peer cannot change anything (tested) |
| 6.11 | M-09 | Site certificates with revocation; rules by calling Windows account | SEC-011, SEC-012 | Opus | R1 | P1 | 8 | A revoked certificate is refused; a rule for one account does not apply to another |
| 6.12 | M-15 | MSI package for the modern build | PLT-007 | Sonnet | 5.2 | P2 | 3 | Silent deployment by group policy on a test domain |
| 6.13 | — | Protocol description published | NET-009 | Fable | 1.9 | P2 | 3 | A second implementation of the handshake written from the document alone connects |
| 6.14 | — | R2 independent review, validation report, manuals | — | Fable, then Sonnet | 6.1–6.13 | P0 | 8 | No failed test |

### 3.8 Phase 7 — Release 3

| WP | Module | Scope | Reqs | Model | Deps | Pri | pd | Acceptance |
|---|---|---|---|---|---|---|---|---|
| 7.1 | M-20 | Modern build: OPC UA server endpoint for proxied Classic servers | UA-001 | Opus | R2 | P1 | 12 | A reference UA client browses, reads, writes and subscribes; security policies as the library provides |
| 7.2 | M-20 | Modern build: OPC UA server presented as a local DA server | UA-002 | Opus | 7.1 | P1 | 10 | A DA client reads a UA simulation server |
| 7.3 | M-21 | MQTT publication of selected items | INT-001 | Sonnet | R2 | P3 | 5 | Values arrive at a test broker with quality and timestamp |
| 7.4 | M-21 | Server-to-server bridging by an item link table | INT-002 | Opus | R2 | P3 | 6 | A change at the source is written to the target; loops are refused |
| 7.5 | M-21 | Local administration interface (JSON) | INT-003 | Sonnet | R2 | P2 | 5 | Status and configuration by script; local access only |
| 7.6 | M-21 | NEXUS SCADA integration over the administration interface | INT-004 | Sonnet | 7.5 | P3 | 4 | NEXUS SCADA shows link state from the interface |
| 7.7 | M-11 | Log explanation assistant, rule-based, offline | DGN-008 | Sonnet | R2 | P3 | 6 | Each rule has a log fixture; the assistant changes nothing |
| 7.8 | — | Documentation set for an IEC 62443-4-1 / 4-2 assessment | SEC-013 | Fable | R2 | P2 | 6 | Threat model, security requirements, hardening guide, update process written; no certification claimed |
| 7.9 | — | R3 independent review, validation report, manuals | — | Fable, then Sonnet | 7.1–7.8 | P0 | 6 | No failed test |

### 3.9 Effort totals

Filled by script from the tables above.

| Release | Packages | pd |
|---|---|---|
| R1 (Phases 0–5) | 49 | 268 |
| R2 (Phase 6) | 14 | 92 |
| R3 (Phase 7) | 9 | 60 |
| **All releases** | **72** | **420** |

Critical path for R1: 0.2 → 0.5 → 1.4 → 1.5 → 1.7 → 2.1 → 2.3 → 2.4 → 2.8 → 2.12 → 5.3.

## 4. Document 10 — Testing and validation

### 4.1 Strategy by test type

| Type | What it proves | Means |
|---|---|---|
| Functional | Each requirement behaves as specified | Automated tests named after requirement identifiers, run in loop-back (facade and connector on one computer through the protocol) |
| Conformance | The facade behaves as the OPC specifications require | Cases transcribed from the specifications with citations; a compliance tool where one is available |
| Equality | A client sees the same through the tunnel as directly | The same scripted client run twice; results compared item by item |
| Protocol | The protocol state machine and limits hold | Scripted peer; fuzzing |
| Fault injection | Behaviour under link loss, delay, reordering by reconnection, hung servers | Network fault injector; a simulation server that can hang on command |
| Security | Authentication, authorisation, audit, secrets | Negative tests for each rule; scan of files and bundles for secrets |
| Platform | Works on each operating system and each pairing | Operating-system matrix in the lab |
| Compatibility | Works with real clients and servers | Client and server matrix |
| Performance and soak | Targets of Part 2 Section 6.7 | Load generator; 30-day run with memory tracking |
| Regression | Passed behaviour stays passed | Everything above in CI where it can run; the matrix before each release |
| User acceptance | The workflow is usable | Owner's pilot (5.8) |

Safety distinction: passing these tests is analytical validation of the software. It is not authorisation to carry control writes on a live plant. That is the site's decision under its own procedures (NFR-007). The pilot starts on a test bench and then on a non-critical link.

### 4.2 Transport, protocol and codec (TC-1xx)

| ID | Objective | Input | Expected result | Source of expected result | Pass criterion |
|---|---|---|---|---|---|
| TC-101 | Single port | Two nodes, 5 exposures, 10 client sessions | A capture shows one TCP connection on the configured port | NET-001 | Exact |
| TC-102 | Dial direction | Server-side node set to dial | Link comes up with no listening port on the server-side node | NET-003 | Exact |
| TC-103 | Address forms | IPv4, IPv6, host name | Link in all three | NET-006 | Exact |
| TC-104 | Allow-list | Peer outside the list | Connection closed before any TLS message; one audit record | SEC-004 | Exact |
| TC-105 | Version negotiation | Peers with versions {1,2} and {2,3}; peers with {1} and {2} | Version 2 chosen; second pair closes with a named reason on both sides | NET-002 | Exact |
| TC-106 | Link-loss detection | Cable cut simulated; keep-alive 2 s, 3 missed | Link declared down between 4 s and 6.5 s after the cut | Part 2, 5.6 | Within the window in 20 repeats |
| TC-107 | Fast detection | Keep-alive 250 ms, 3 missed | Down within 1 s | Part 2, 5.6 | Within the window in 20 repeats |
| TC-108 | Reconnect delay | Peer refuses 10 times | Delays follow 1, 2, 4 … 30 s within ±20 % | Part 2, 5.6 | Each delay inside its band |
| TC-109 | Flow control | Receiver stops reading | Sender memory stays under its limit; newest values delivered when reading resumes (buffer off) | NET-005, NFR-002 | Memory limit held |
| TC-110 | Exactly once | 100 000 writes with 50 random link cuts | Every write is reported either done or failed; the server's count of executed writes equals the number reported done | NFR-003 | Exact |
| TC-111 | Data types | Every permitted VARIANT type, scalar and array, boundary values, empty | Decoded value bit-identical to the input | By construction | Exact |
| TC-112 | Limits | Frames with lengths and counts above every limit | Link closed with the named check; no allocation above the limit | NFR-004 | Exact |
| TC-113 | Compression | Compressible and incompressible payloads | Decoded data identical; incompressible frames sent uncompressed | NET-004 | Exact |
| TC-114 | Fuzzing | Random and mutated frames for 24 hours | No crash, no hang, no memory growth | NFR-004 | Exact |

### 4.3 Security (TC-2xx)

| ID | Objective | Input | Expected result | Source | Pass criterion |
|---|---|---|---|---|---|
| TC-201 | No plaintext | Configuration attempts to disable encryption; a peer speaks plain TCP | Configuration refused; peer disconnected | SEC-001 | Exact |
| TC-202 | Cipher policy | A peer offers only non-forward-secret or non-authenticated suites | Handshake fails | Part 2, 5.9 | Exact |
| TC-203 | Pairing | Export, import, connect | Both nodes list each other; token void | SEC-003 | Exact |
| TC-204 | Token reuse | Second import of the same file on a third node | Refused | SEC-003 | Exact |
| TC-205 | Token expiry | Import after expiry | Refused with the reason | SEC-003 | Exact |
| TC-206 | Unknown peer | A node with a valid but unlisted certificate | Refused; audit record | SEC-002 | Exact |
| TC-207 | Secrets at rest | Read key files as a standard user | Access denied | SEC-010 | Exact |
| TC-208 | Exposure list | Peer opens a server not exposed to it | Refused; server never activated | SEC-005 | Exact |
| TC-209 | Read-only | Synchronous and asynchronous writes on a read-only exposure | Refused at the server-side node; server never called | SEC-006 | Exact |
| TC-210 | Item rules | Read allowed, write denied by pattern | Read succeeds; write refused per item; mixed calls return per-item results | SEC-007 | Exact |
| TC-211 | Audit of writes | 100 writes by two Windows accounts | 100 records with the right account, item, value and result | SEC-008 | Exact |
| TC-212 | Audit failure | Audit file made unwritable | Writes refused; reads continue | Part 2, 5.9 | Exact |

### 4.4 Data Access facade (TC-3xx) and link behaviour (TC-4xx)

Expected results for TC-3xx come from the OPC DA 2.05a and 3.0 specifications. They are transcribed with citations in WP-2.2 to WP-2.6. They are not stated from memory here.

| ID | Objective | Input | Expected result | Source | Pass criterion |
|---|---|---|---|---|---|
| TC-301 | Registration | One exposure | The ProgID appears in a reference client's server list; removing the exposure removes it | TUN-004 | Exact |
| TC-302 | Activation | Client connects while the service is stopped | COM starts the service; connection succeeds | Part 2, 5.2 | Exact |
| TC-303 | Groups | Add, change state, remove; requested and revised update rate | Equal to a direct connection | Specification; equality | Exact |
| TC-304 | Items | Add valid, invalid and duplicate items; validate; remove | Per-item results equal to a direct connection | Specification; equality | Exact |
| TC-305 | Synchronous read | Cache and device, active and inactive | Values, qualities, timestamps equal to a direct connection | Specification; equality | Exact for quality; timestamps identical |
| TC-306 | Synchronous write | Good, bad type, read-only item | Per-item results equal to a direct connection | Specification; equality | Exact |
| TC-307 | Handles | 50 000 items | Client and server handles never confused across sessions | Part 2, 5.4 | Exact |
| TC-308 | Asynchronous calls | Read, write, refresh, cancel | Transaction identifiers preserved; one completion per call | Specification | Exact |
| TC-309 | Callback order | Server issues 10 000 updates on one item | Client receives them in the same order | DA-005 | Exact |
| TC-310 | Browse and properties | Full address space of both simulation servers | Identical tree and properties, including vendor properties | DA-003; equality | Exact |
| TC-311 | DA 3.0 calls | Each DA 3.0 interface against a DA 3.0 server | Equal to a direct connection | Specification; equality | Exact |
| TC-312 | DA 3.0 against a DA 2 server | DA 3.0 calls to a DA 2 only server | The error the specification prescribes | Specification | Exact |
| TC-313 | Public groups | Public-group calls | "Not implemented" | DA-010 | Exact |
| TC-314 | Conformance run | Whole facade | No failure in the compliance tool, if available (Section 4.6) | Tool | No failure |
| TC-315 | Equality run | Scripted client, 1 hour, mixed operations | No difference from the direct run except timing | Equality | Exact |
| TC-401 | Quality on loss | Link cut with 1 000 subscribed items | Every item goes to bad, communication failure (0x18), once, within the detection time | REL-002 | Exact |
| TC-402 | Session kept | Same | The client's server and group objects stay valid; no client-side error | REL-002 | Exact |
| TC-403 | Write on loss | Write during the cut | Fails immediately with the tunnel code; nothing reaches the server after reconnection | REL-004 | Exact |
| TC-404 | Replay | Reconnect | Groups and items rebuilt; values return to good; the client made no call | TUN-006 | Exact |
| TC-405 | Replay time | 50 000 items | Under 30 s on the lab LAN | Part 2, 6.7 | Measured |
| TC-406 | Timestamps and clock | Nodes with clocks 10 minutes apart | Timestamps unchanged; the difference shown as a status item | REL-010 | Exact |
| TC-407 | Hung server | Simulation server hangs in a call | The call fails at the time-out; other servers and sessions continue | REL-005 | Exact |
| TC-408 | Server restart | Real server stopped and started | Bad quality, then automatic recovery | REL-005 | Exact |
| TC-409 | Buffer | 5-minute cut at 100 changes per second, buffer on | All 30 000 changes delivered in order with original timestamps, then live data | REL-006 | Exact count and order |
| TC-410 | Buffer overflow | Cut longer than the buffer holds | Oldest dropped; dropped count shown and audited | REL-006 | Exact |

### 4.5 Tools, licence, platform, performance (TC-5xx to TC-8xx) and boundary tests

| ID | Objective | Input | Expected result | Source | Pass criterion |
|---|---|---|---|---|---|
| TC-501 | Pairing wizard | First-time user, two machines | Link up in under 15 minutes | Part 2, 7.3 | Owner's timing |
| TC-502 | Firewall rule | "Apply" | The rule exists and matches the port | CFG-005 | Exact |
| TC-503 | Pre-flight | Service account without access to the OPC server; proxy/stub not registered; port in use | Each condition reported with its remedy | CFG-006 | Exact |
| TC-504 | Status items | Link cut and restored | Link state, reconnect count and round-trip time change accordingly | DGN-001 | Exact |
| TC-505 | DCOM checker | A machine with the hardening events present; one without | Explains the failure on the first; reports nothing wrong on the second | DGN-004; Microsoft KB5004442 | Exact |
| TC-601 | Licence | Valid, altered and expired files | Accepted; refused; refused with the reason | LIC-001 | Exact |
| TC-602 | Trial | No licence | Full function for the session time, then links close with a clear message | LIC-002 | Exact |
| TC-603 | Installer | Install, upgrade, uninstall, silent with configuration, portable | Works on every target; uninstall leaves nothing except what the user chose to keep | PLT-006 | Exact |
| TC-701 | Operating-system matrix | Every target system as server-side and as client-side | TC-315 passes for each | PLT-001, PLT-002 | Exact |
| TC-702 | Mixed pairing | Each legacy system against each modern system, including an unpatched legacy node against a hardened modern node | TC-315 passes; direct DCOM shown to fail in the same lab for comparison | PLT-003 | Exact |
| TC-703 | Client and server matrix | At least five OPC clients and three OPC servers | Connect, browse, read, subscribe, write | — | Each combination recorded |
| TC-801 | Throughput | Load generator | 20 000 changes per second (modern), 5 000 (legacy reference) sustained for 1 hour | Part 2, 6.7 | Measured against target |
| TC-802 | Added delay | Time-stamped changes | Median under 10 ms, 99th percentile under 50 ms | Part 2, 6.7 | Measured |
| TC-803 | Read time | 1 000 items | Under 50 ms more than local | Part 2, 6.7 | Measured |
| TC-804 | Memory | 50 000 items | Under 150 MB | Part 2, 6.7 | Measured |
| TC-805 | Footprint | Idle | Each executable under 5 MB; idle memory under 30 MB | PLT-005 | Measured |
| TC-806 | Soak | 30 days at 1 000 changes per second with a link cut every hour | No restart, no memory growth, no lost session | Part 2, 6.7 | Exact |

Boundary tests:

| ID | Case | Expected behaviour |
|---|---|---|
| TB-01 | Zero exposures; zero items; empty group | No error |
| TB-02 | Item identifier of maximum length; string value of 1 MiB; array of 100 000 elements | Carried, or refused with a named limit; never truncated silently |
| TB-03 | 1 000 groups in one session; 100 sessions | Works within the memory target |
| TB-04 | Update rate 0 and the fastest the server allows | Server's revised rate returned |
| TB-05 | Client killed without releasing its objects | Session cleaned up; server-side groups removed |
| TB-06 | Both nodes configured to dial; both to listen | Reported as a configuration conflict by the link check |
| TB-07 | Port in use; address unreachable; name does not resolve | Each named in the log and the overview |
| TB-08 | Disk full for log, audit and buffer | Log stops with an event; audit failure refuses writes; buffer keeps memory part and counts drops |
| TB-09 | System clock set back one day while running | Keep-alive, time-outs and trial timer unaffected (monotonic time) |
| TB-10 | Service account password changed; access to the OPC server removed | Reported; other exposures continue |
| TB-11 | Corrupt configuration file; missing identity key | Last good configuration kept; a missing key stops links with a clear message and never creates a new identity silently |
| TB-12 | Same ProgID already registered locally | Refused before registration; alias offered |

### 4.6 Validation that is still open

| ID | Requirement | Needs | Blocks |
|---|---|---|---|
| VR-1 | Required interface sets and expected behaviour transcribed from OPC DA 2.05a and 3.0 | The specifications | Acceptance of 2.2–2.6 |
| VR-2 | OPC Foundation terms for interface definitions and the proxy/stub redistributable | WP-0.6 | Shipping any build |
| VR-3 | A compliance test tool for DA servers | Availability to the owner (it may be limited to OPC Foundation members) | TC-314; if unavailable, the equality run and the client matrix stand in and the release notes say so |
| VR-4 | Legacy tool-chain, TLS library and code-signature behaviour on each legacy system | WP-0.2 | Everything |
| VR-5 | Images or machines of each legacy system, with licences to run them | Owner | TC-701, TC-702 |
| VR-6 | At least five OPC clients and three OPC servers for the matrix, including those used at the owner's site | Owner | TC-703 |
| VR-7 | HDA and A&E specifications and simulation servers | Owner | Acceptance of 6.1–6.4 |
| VR-8 | Diode hardware or an agreed stand-in | Owner | Acceptance of 6.8 |
| VR-9 | Pilot on a real link | Owner; site procedures | R1 release |
| VR-10 | Legal review of the licence terms, the safety statement and the product name | Lawyer | Commercial release |

### 4.7 Regression policy

Expected results live in the repository. A change to one needs a pull-request note with the cause and the owner's approval. The matrix runs (TC-701 to TC-703) and the soak run are repeated before each release.

## 5. Document 12 — Development execution guide

### 5.1 Repository structure

```
/src
  core/        errors, logging, configuration store            (M-02)
  transport/   sockets, TLS, allow-list                         (M-03)
  codec/       frames, messages, VARIANT encoding               (M-04)
  link/        link and session manager                         (M-05)
  da_facade/   COM server                                       (M-06)
  da_conn/     COM client                                       (M-07)
  discovery/   (M-08)   security/ (M-09)   buffer/ (M-10)   diag/ (M-11)
  service/     service host, command line, test client          (M-01, M-12)
  cfgtool/     configuration tool                               (M-13)
  licence/     (M-14)
  hda/ ae/ oneway/ redundancy/ ua/ integration/                 (M-16 to M-21, later releases)
/third_party   pinned sources with licence files
/installer     scripts for both builds
/tests
  unit/  loopback/  protocol/  fuzz/  fault/  security/  perf/
  lab/           scripts for the operating-system and client matrices
  citations/     references to specification clauses for expected results (no copied text)
/docs
  spec/          the three parts
  wp/            one file per work package with its module sheet
  adr/           decision records
  manual/
```

### 5.2 Build strategy

- One CMake project. Two presets: legacy and modern. Both built and unit-tested on every push.
- Warnings as errors. Static analysis on every push. A sanitiser build of the modern variant runs the loop-back and protocol suites nightly.
- No exceptions across COM boundaries. No raw owning pointers: COM smart pointers and standard smart pointers only. No lock held across a COM call or a network call. These rules are in CLAUDE.md and checked in review.
- Release build: reproducible flags, signed, build hash shown in the tools and in every log header.

### 5.3 Working protocol per work package

1. **Brief.** The specifier writes docs/wp/WP-x.y.md: scope, requirement identifiers, module sheet, tests, files allowed to change.
2. **Tests first.** The coding model writes the tests from the brief. They must fail for the right reason.
3. **Implementation.** One module per session. No change outside the allowed files without stopping to ask.
4. **Self-check.** The coding model runs the full suite and reports results verbatim. A failing test is never edited to pass.
5. **Lab run.** For packages that touch COM or the installer, the owner or a session runs the lab script on the oldest and newest systems.
6. **Review.** Independent review at the gates below.
7. **Merge and record.** Progress register updated. A deviation from the specification becomes a decision record.

### 5.4 Gates

| Gate | Condition |
|---|---|
| G-0 | WP-0.2, 0.5 and 0.6 decided. No other package starts before this |
| G-1 | Protocol suite and 24-hour fuzz clean; review 1.9 closed → Phase 2 may rely on the protocol |
| G-2 | First client read through the tunnel (after 2.4) demonstrated on the oldest and newest systems |
| G-3 | Equality run TC-315 clean; review 2.13 closed → Phases 3 and 4 |
| G-4 | Matrix, performance and soak done; open VR items printed → R1 release |
| G-5 | Go/no-go for R2 from pilot feedback |
| G-6 | Go/no-go for R3 |

Sequence inside R1: 0.1 → 0.2 → 0.5 → (0.3, 0.4, 0.6 in parallel) → 1.1 → 1.2 → 1.3 → 1.4 → 1.5 → 1.6 → 1.7 → 1.8 → 1.9 → 2.1 → 2.2 → 2.3 → 2.4 → (2.5, 2.7, 2.9, 2.11 in parallel) → 2.6 → 2.8 → 2.12 → 2.13 → (3.1 → 3.2, 3.3, 2.10 in parallel) → 4.1 → 4.2 → 4.3 → (4.4 to 4.10) → 5.1 → 5.2 → 5.3 → 5.4 → 5.5 → 5.6 → 5.7 → 5.8.

### 5.5 Release procedure

Version `major.minor.patch`. The protocol version is separate, and a node always accepts the previous protocol version. Checklist: gates for the release; validation report; open VR list in the release notes; manuals; installers tested on a clean machine of every target; build hash archived; a legacy node of the previous release pairs with a modern node of the new release.

## 6. Traceability

Chain required by the master brief: commercial product → feature → requirement → method → module → task → test → result. The last column stays empty until tests are run.

| Product evidence (Part 1) | Feature | Requirement | Method (Part 2) | Module | Task | Test | Result |
|---|---|---|---|---|---|---|---|
| All eleven | F-A01, F-A02 | DA-001..007, DA-009 | 5.2–5.4 | M-06, M-07 | 2.1–2.6, 2.12 | TC-301…315 | — |
| Matrikon, OPCNet Broker | F-A09 | TUN-004 | 5.2 | M-06 | 2.2 | TC-301, TC-302, TB-12 | — |
| All eleven | F-A07 | NET-001 | 5.5 | M-03 | 1.2 | TC-101 | — |
| DataHub, UaGateway | F-B01 | NET-003 | 5.5 | M-03 | 1.2 | TC-102 | — |
| DataHub, OPCNet Broker, Softing | F-B05 | REL-001..004, TUN-006 | 5.6, 5.7 | M-05, M-06 | 1.5, 2.8 | TC-106, TC-107, TC-401…406 | — |
| Softing, OAS | F-B04 | REL-006 | 5.8 | M-10 | 3.3 | TC-409, TC-410 | — |
| Matrikon, OPCNet Broker | F-B07 | NET-004 | 5.5 | M-05 | 1.7 | TC-113 | — |
| Gap 4 (weak default) | F-C01, F-C02 | SEC-001..003 | 5.9 | M-03, M-09 | 1.3, 1.6 | TC-201…206 | — |
| Matrikon, DataHub, OPCNet Broker | F-C03, F-C04 | SEC-004..007 | 5.9 | M-09 | 1.2, 3.1 | TC-104, TC-208…210 | — |
| Softing (partial) | F-C05 | SEC-008 | 5.9 | M-09 | 3.2 | TC-211, TC-212 | — |
| Softing | F-D04 | CFG-004, SEC-003 | 5.9 | M-09, M-13 | 1.6, 4.3 | TC-203, TC-501 | — |
| Matrikon | F-D01 | DGN-001 | — | M-11 | 4.5 | TC-504 | — |
| Gap 7 | — | DGN-004, CFG-006 | — | M-11 | 4.3, 4.7 | TC-503, TC-505 | — |
| OPCNet Broker, Kassl | F-F01…F-F03 | PLT-001, PLT-003 | 6.3 | — | 0.2, 5.3 | TC-701, TC-702 | — |
| Matrikon, OPCNet Broker, ICONICS | F-A03, F-A04 | HDA-001..003, AE-001..003 | — | M-16, M-17 | 6.1–6.4 | Per package | — |
| DataHub, OAS | F-B03 | NET-008 | — | M-18 | 6.8 | Per package | — |
| UaGateway, Kepware, Matrikon | F-A05, F-A06 | UA-001, UA-002 | — | M-20 | 7.1, 7.2 | Per package | — |

Requirement coverage was checked by script: every requirement identifier of Part 2 appears in the Reqs column of at least one package. The count is in Section 9.

## 7. Technical risk register

| ID | Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|---|
| R-01 | Legacy tool-chain or TLS library fails on the oldest systems | Medium | High | WP-0.2 first; XP/2003 can be dropped without design change |
| R-02 | A particular OPC client depends on behaviour the facade does not reproduce | High | High | Conformance and equality tests; client matrix with the clients used at the owner's site; trace for field diagnosis |
| R-03 | Threading or lifetime defects in the COM code | High | High | Rules in 5.2; sanitiser build; 30-day soak; review 2.13 |
| R-04 | A real OPC server hangs or misbehaves | High | Medium | Call guard; suspect state; a simulation server that hangs on command in the test suite |
| R-05 | A write is lost, duplicated or delayed | Low | Very high | Writes never queued; request identifiers; TC-110 and TC-403 |
| R-06 | OPC Foundation terms restrict the planned use | Medium | High | WP-0.6 before shipping; fall back to requiring the components on the computer |
| R-07 | Compliance tool not available to the owner | Medium | Medium | Equality run and client matrix stand in; stated in the release notes |
| R-08 | Legacy system images cannot be obtained or licensed for the lab | Medium | High | Owner's own legacy servers as images; the supported list names only systems actually tested |
| R-09 | Signature verification fails on unpatched legacy systems | Medium | Low | Document hash verification; found in WP-0.2 |
| R-10 | Users treat the tunnel as cleared for safety-related control | Medium | Very high | NFR-007 statements; read-only exposures recommended; audit log |
| R-11 | One-way mode cannot be made reliable over the available diode hardware | Medium | Medium | Research first in WP-6.8; the feature can ship later without affecting the rest |
| R-12 | Scope pulled toward a general gateway product | High | Medium | Feature register is binding; R3 is optional for the product's value; go/no-go gates |

## 8. Specification completeness review

| # | Requirement of the master brief | Status in this package |
|---|---|---|
| 1 | No fabricated software features | Product statements in Part 1 carry a class and a source; unknowns are marked U |
| 2 | No unsupported claims about products | Vendor figures are labelled as vendor claims; price conflicts are recorded |
| 3 | No invented standards or clauses | No clause numbers are given; interface sets and expected behaviour are to be transcribed from the specifications (VR-1) |
| 4 | No unverified numerical results | Performance figures are design targets and labelled so; no measurement exists |
| 5 | No unexplained assumptions | Tool-chain, library and licence statements are marked [confirm] with the package that confirms them |
| 6 | No vague requirements | 97 requirements with identifiers, releases and tests |
| 7 | No incomplete module definitions presented as final | Core modules have a detail table; full twenty-field sheets are written per work package, stated as such |
| 8 | No undocumented dependencies | Dependencies per package and per third-party component |
| 9–10 | No proprietary code or protocol copying | Own protocol; no vendor protocol imitated |
| 11 | No reliance on AI-generated work without independent verification | Independent reviews 1.9, 2.13, 6.14, 7.9; tests on real operating systems and real clients |
| 12 | No declaration of readiness without validation | Status lines on all three parts; Section 4.6 |

The category has no numerical calculations. Phase 5 of the master brief (mathematical specification) is answered by the mapping, protocol and link rules of Part 2 Section 5, and its verification by Section 4 of this part.

## 9. Progress register

| Deliverable | Document | State |
|---|---|---|
| Doc 1 Research report; Doc 2 Feature matrix; gap analysis | Part 1 | Produced (condensed; full report in the project conversation) |
| Doc 3 Feature register; Doc 4 Requirements; Doc 5 Technical specification; Doc 6 Architecture; Doc 7 User interface; Doc 11 Differentiation | Part 2 | Produced; [confirm] items open |
| Doc 8 Roadmap; Doc 9 Backlog; Doc 10 Validation; Doc 12 Execution guide | Part 3 | Produced |
| Requirement coverage check | Part 3 §6 | Run by script: 97 identifiers, every one covered |
| Numeric protocol codes and field layouts | docs/ | **Not yet produced**; WP-1.4, WP-1.5 |
| Transcription of required OPC interfaces and expected behaviour | tests/citations | **Not yet produced**; VR-1 |
| Full module sheets | docs/wp | **Not yet produced**; written per work package before coding |
| Decisions on tool-chain, TLS library, legacy minimum, default port | docs/adr | **Not yet made**; WP-0.2, WP-1.2 |
| All work packages | — | Not started |

**The OPC Tunneler is specified, not complete.** The package is ready to start Phase 0. It is not complete in the sense of the master brief until the "not yet produced" rows and the open VR items are closed.
