# SpanCOM OPC Tunneler — Part 2 of 3: Specification

**Deliverables in this part:** Document 3 (consolidated feature register), Document 4 (software requirements), Document 5 (technical specification: the COM mapping, the wire protocol and the link rules that take the place of engineering calculations in this category), Document 6 (architecture), Document 7 (user interface), Document 11 (differentiation).
**Companion parts:** Part 1 (research and benchmark), Part 3 (development plan, backlog, validation).
**Prepared:** 7 December 2026 by Claude Fable 5.2, for coding by Claude Sonnet / Opus.
**Status:** specification only. Nothing here is implemented, tested or validated. Statements about tool-chains, libraries and licences marked **[confirm]** are the author's understanding and must be confirmed in the work package named beside them before anything depends on them.

---

# 1. Introduction

## 1.1 Purpose

SpanCOM OPC Tunneler carries OPC Classic traffic between two Windows computers without DCOM on the network. It is one small native Windows service that the user installs on the OPC client computer and on the OPC server computer. On the client computer it appears as a local OPC server. On the server computer it acts as a local OPC client. Between the two it uses one encrypted TCP connection.

The product is one application with one architecture that covers every feature kept in the feature register (Section 3). The features are delivered in three releases so that a useful product exists early. This is the "all in one" product. It is not three products.

## 1.2 Scope

In scope: OPC Data Access 2.05a and 3.0 (Release 1); OPC Historical Data Access and OPC Alarms and Events (Release 2); OPC DA 1.0a (Release 2); OPC UA wrap and proxy, MQTT output, bridging and an administration interface (Release 3); security, reliability, diagnostics, configuration tools, installer and licensing.

Out of scope for every release: device drivers and protocol conversion other than OPC; a historian; an HMI; non-Windows endpoints (F-F06); reverse-engineering or imitation of any vendor's tunnel protocol.

## 1.3 Decisions that need the owner's confirmation

| # | Decision | Chosen | Why | Cost of changing later |
|---|---|---|---|---|
| D1 | Language | C++ (C++14 common subset), one source tree | Native COM is first-class in C++; no run-time to install on old servers; the owner left the choice open and C++ was already agreed | Very high |
| D2 | Builds | Two builds from the same source: **legacy** (x86, runs on 32- and 64-bit Windows) and **modern** (x64, with an optional 32-bit COM helper) | Old servers cannot take new run-times; modern servers should not carry an old tool-chain | High |
| D3 | Legacy minimum | Windows Server 2008 SP2, 2008 R2, 2012 and 2012 R2 are firm targets. Windows XP SP3 and Server 2003 SP2 are a stretch target decided by the tool-chain trial in WP-0.2 | The owner named 2008 and 2012. The research shows XP/2003 is nearly unserved, so it is worth one trial | Medium |
| D4 | Tunnel style | Call relay with client-side session state, not data mirroring | Keeps OPC call semantics and error codes intact for any client; still lets local sessions survive a link break | Very high |
| D5 | Wire protocol | Own framed binary protocol (working name AJTP) inside TLS. The same protocol in both builds | Legacy and modern nodes must interoperate; no vendor protocol may be copied | Very high |
| D6 | Security default | Encryption and mutual authentication always on. No plaintext mode. No built-in or default key | The reference product's old default was open mode with a hard-coded key | Low |
| D7 | Writes during a link break | Rejected immediately. Never queued | A queued control write delivered later is a safety hazard | Low |
| D8 | Licence model | Offline signed licence file per tunnel pair; trial is full-function and time-limited per session | Legacy sites are often air-gapped; engineers must be able to prove the link before buying | Low |
| D9 | Shareware later | The architecture allows a free DA-only tier by licence flag | The owner may release it as shareware later | Low |

## 1.4 Requirement identifiers

Requirements are numbered **AREA-nnn** with a release tier: **R1** first release, **R2** second, **R3** third. Prefixes are in Appendix A. Feature identifiers F-xxx are those of Part 1.

## 1.5 Intellectual property rules

- No proprietary tunnel protocol is copied or reverse-engineered (DHTP, GenBroker, Softing/ABB tunnel, Matrikon tunnel).
- OPC interface definitions and the OPC Core Components redistributable belong to the OPC Foundation. Their terms for use and redistribution are confirmed in WP-0.6 before any build ships **[confirm]**.
- Third-party libraries are used only under licences that allow closed-source commercial distribution with static linking. Each is recorded with its licence text.

# 2. Product definition

## 2.1 Users

- **Plant SCADA or control engineer** — must restore an OPC link that DCOM hardening broke, on a server nobody is allowed to upgrade.
- **System integrator** — connects a new historian or SCADA to an old OPC server across a firewall or a DMZ.
- **IT/OT security engineer** — wants DCOM closed on the network, one known port, encryption and an audit trail.

## 2.2 Design principles

1. **Transparent.** An OPC client sees the remote server under its own ProgID, with the same items, data types, qualities, timestamps and error codes.
2. **Small and self-contained.** One service executable with no run-time prerequisites beyond what an OPC computer already has.
3. **Secure by default.** There is no insecure mode to forget to turn off.
4. **Honest under failure.** A broken link is shown as bad quality within seconds. Nothing is invented, replayed as current, or silently dropped.
5. **Legacy and modern are equals.** Any legacy node pairs with any modern node.
6. **Diagnosable by the site.** The product explains what is wrong in plain language.

## 2.3 Capability against the benchmark

| Capability | Matrikon UA Tunneller | Closest alternative | SpanCOM OPC Tunneler |
|---|---|---|---|
| DA 2.05a and 3.0 tunnel | Yes | DataHub, OPCNet Broker, Softing | R1 |
| HDA and A&E tunnel | Yes (priced tiers) | OPCNet Broker | R2 |
| Transparent ProgID proxy | Yes | OPCNet Broker | R1 |
| Encryption on by default, no default key | Not in the old classic product | DataHub | R1 |
| Pairing by export and import | Not documented | Softing UA Tunnel | R1 |
| Outbound-only connection | Separate adapter only | DataHub, UaGateway | R1 |
| Store-and-forward | Not documented | Softing, OAS | R1 |
| Status items | Yes | — | R1 |
| DCOM-hardening checker | No product documents one | — | R1 |
| Server 2008 and 2012 (non-R2) | No | OPCNet Broker, DataHub | R1 |
| No .NET or VC++ run-time to install | No | Kassl (DA 2 only) | R1 |
| Redundant path; one-way mode | Not documented | DataHub, OAS | R2 |
| OPC UA wrap and proxy | Yes | UaGateway, Kepware | R3 (modern build) |

## 2.4 Releases

| Release | Contents | Feature priorities |
|---|---|---|
| R1 | DA 2.05a and 3.0 tunnel; transparent proxy; discovery; TLS with pairing; allow-list, exposure list, read-only and item rules; audit log; link supervision; session replay; store-and-forward; outbound-only; compression; status items; trace; DCOM checker; support bundle; test client; command line; configuration tool; licence; installer; legacy and modern builds | P0 and P1 |
| R2 | HDA; A&E; DA 1.0a; redundant paths and server fail-over; one-way mode; proxy traversal; remote configuration; site certificates and per-user rules; MSI; published protocol description | P2 |
| R3 | OPC UA server (wrap) and client (proxy) in the modern build; MQTT output; server-to-server bridging; administration interface and scripting; log explanation assistant; NEXUS SCADA integration; IEC 62443 documentation set | P3 |

# 3. Consolidated feature register

Each feature of Part 1 is kept, changed or dropped, with the reason. "Req" names the requirements that implement it.

| Feature | Decision | Release | Req | Reason |
|---|---|---|---|---|
| F-A01 DA 2.05a tunnel | Keep | R1 | DA-001, DA-003..007, DA-009 | Table stakes |
| F-A02 DA 3.0 | Keep | R1 | DA-002 | Most products have it; needed by newer clients |
| F-A03 HDA | Keep | R2 | HDA-001..003 | Only three benchmark products tunnel it transparently |
| F-A04 A&E | Keep | R2 | AE-001..003 | As HDA |
| F-A05, F-A06 UA wrap and proxy | Keep, modern build only | R3 | UA-001, UA-002 | Crowded area; lowest priority; a UA stack on XP-era systems is not worth the cost |
| F-A07 Single port | Keep | R1 | NET-001 | Table stakes |
| F-A08 Documented protocol | Keep | R2 | NET-002, NET-009 | Differentiator; aids security review |
| F-A09 Transparent ProgID proxy | Keep | R1 | TUN-004 | Critical for drop-in replacement |
| F-A10 Windows service | Keep | R1 | TUN-002 | Table stakes |
| F-B01 Outbound-only | Keep | R1 | NET-003 | Removes inbound firewall rules into the control network |
| F-B02 Proxy, DMZ, NAT | Keep; NAT in R1, HTTP proxy in R2 | R1/R2 | NET-006, NET-007 | NAT costs nothing with a single connection |
| F-B03 One-way mode | Keep | R2 | NET-008 | Two products have it; needs research on diode hardware |
| F-B04 Store-and-forward | Keep | R1 | REL-006 | High value for historians |
| F-B05 Fast link-loss detection | Keep | R1 | REL-001..003 | Critical |
| F-B06 Redundancy | Keep | R2 | REL-007, REL-008 | Medium importance, high complexity |
| F-B07 Compression | Keep | R1 | NET-004 | Cheap |
| F-B08 Several servers per tunnel | Keep | R1 | TUN-003 | Table stakes |
| F-B09 MQTT | Keep | R3 | INT-001 | Low importance |
| F-B10 Bridging | Keep | R3 | INT-002 | Low importance |
| F-C01 Encryption | Keep, always on | R1 | SEC-001 | Critical |
| F-C02 Authentication | Keep, mutual, by pairing | R1 | SEC-002, SEC-003 | Critical |
| F-C03 Item rules, read-only | Keep | R1 | SEC-005..007 | High importance |
| F-C04 IP allow-list | Keep | R1 | SEC-004 | Cheap |
| F-C05 Audit log | Keep | R1 | SEC-008 | No benchmark product documents it fully |
| F-C06 IEC 62443 certification | Change: prepare the documentation set, do not claim certification | R3 | SEC-013 | Certification needs an accredited body and money; a claim without it would be dishonest |
| F-D01 Status items | Keep | R1 | DGN-001 | High value, low cost |
| F-D02 Trace | Keep | R1 | DGN-002, DGN-003 | High value |
| F-D03 Remote configuration | Keep | R2 | CFG-008 | Medium |
| F-D04 Pairing export and import | Keep | R1 | CFG-004, SEC-003 | Differentiator |
| F-D05 Test client | Keep, command-line | R1 | DGN-006 | Removes the need for a third-party tool on site |
| F-E01 Scripting or API | Keep | R3 | INT-003; CFG-003 gives a command line in R1 | Low |
| F-E02 Auto-discovery | Keep | R1 | TUN-005 | Medium |
| F-F01 XP / 2003 | Stretch target | R1 | PLT-001 | Decided by WP-0.2 |
| F-F02, F-F03 Server 2008, 2012 | Keep | R1 | PLT-001 | The product's niche |
| F-F04 Server 2025 | Keep | R1 | PLT-002 | Modern build |
| F-F05 Native 64-bit | Keep | R1 | PLT-002, TUN-007 | Modern build |
| F-F06 Non-Windows endpoint | Drop | — | — | OPC Classic is Windows-only; no engineering value |
| F-F07 Trial | Keep | R1 | LIC-002 | Market norm |
| F-F08 Published price | Keep (commercial decision) | R1 | LIC-003 | Three of eleven products publish one |

Proposed additions that no benchmark product documents: the DCOM-hardening checker (DGN-004), the pre-flight check (CFG-006), firewall rule generation (CFG-005), per-write audit with the calling Windows identity (SEC-008), and the log explanation assistant (DGN-008). They are proposals, justified by gap-analysis items 5 to 9 of Part 1.

# 4. Software requirements

## 4.1 Tunnel core (TUN)

- **TUN-001 (R1)** One service executable provides three roles chosen by configuration: **server-side** (connects to local OPC servers), **client-side** (presents local OPC servers to local clients), or **both** at once.
- **TUN-002 (R1)** It runs as a Windows service under a configurable account, and in a console window for diagnosis with the same behaviour.
- **TUN-003 (R1)** One node may hold links to several peers, and one link carries any number of OPC servers and client sessions.
- **TUN-004 (R1)** For each remote server made available, the client-side role registers a local OPC server with a ProgID. By default the ProgID equals the remote one, so existing client configurations keep working. An alias may be set where the same ProgID exists locally.
- **TUN-005 (R1)** The server-side role lists the OPC servers installed on its computer (DA in R1; HDA and A&E in R2) for the configuration tool, the command line and the paired node.
- **TUN-006 (R1)** The client-side role keeps the full state of every client session (groups, items, active flags, update rates, deadbands, subscriptions). After a reconnect it rebuilds that state on the server side without the OPC client noticing more than the quality change.
- **TUN-007 (R1)** In the modern build an optional 32-bit helper process hosts 32-bit in-process OPC servers. The legacy build is 32-bit and needs no helper.
- **TUN-008 (R2)** HDA and A&E servers are handled by the same service, the same link and the same configuration as DA servers.

## 4.2 Data Access (DA)

- **DA-001 (R1)** The facade implements the OPC DA 2.05a server and group interfaces that the specification marks required, and the optional browse interface: server object (IOPCServer, IOPCCommon, IOPCItemProperties, IOPCBrowseServerAddressSpace, IConnectionPointContainer for IOPCShutdown) and group object (IOPCItemMgt, IOPCGroupStateMgt, IOPCSyncIO, IOPCAsyncIO2, IConnectionPointContainer for IOPCDataCallback). The exact required set is transcribed from the specification in WP-2.2 **[confirm]**.
- **DA-002 (R1)** The facade implements the OPC DA 3.0 additions (IOPCBrowse, IOPCItemIO, IOPCGroupStateMgt2, IOPCSyncIO2, IOPCAsyncIO3, IOPCItemDeadbandMgt, and IOPCItemSamplingMgt where the remote server offers it). A DA 3.0 call to a remote server that is DA 2 only returns the error the specification prescribes, not a guess.
- **DA-003 (R1)** Browse and item-property calls are relayed. All properties the server returns are passed, including vendor properties. Results may be cached for a configurable time, off by default.
- **DA-004 (R1)** Every VARIANT type that OPC DA permits is carried without loss, including arrays, strings, dates, currency, decimals where used, and empty values. Requested-data-type conversion is done by the real server, not by the tunnel.
- **DA-005 (R1)** Asynchronous read, write and refresh keep their transaction identifiers; cancel is relayed; callbacks reach the client in the order the server issued them.
- **DA-006 (R1)** Requested update rate, percent deadband, time bias, locale and keep-alive time are passed to the server, and the server's revised values are returned to the client.
- **DA-007 (R1)** Call results and per-item results are returned exactly as the server gave them. The tunnel adds its own codes only for its own failures (Section 5.4).
- **DA-008 (R2)** OPC DA 1.0a clients are served through the DA 1.0a interfaces mapped onto the same session model.
- **DA-009 (R1)** Server status is relayed. A shutdown notice from the real server reaches every client of the facade. The reported server state during a link break is defined in Section 5.4.
- **DA-010 (R1)** Public groups are not supported. The calls return "not implemented". This is stated in the manual.

## 4.3 Historical Data Access and Alarms and Events (HDA, AE)

- **HDA-001 (R2)** The facade implements the OPC HDA 1.20 server, browser and synchronous read interfaces: raw, processed (all aggregates the server offers, passed through unchanged), at-time, and attributes.
- **HDA-002 (R2)** Asynchronous read, update, annotation and playback interfaces are relayed where the remote server offers them; otherwise "not implemented".
- **HDA-003 (R2)** Large reads are streamed in bounded chunks so that memory stays within NFR-002.
- **AE-001 (R2)** The facade implements the OPC A&E 1.10 event server, subscription management and event sink callback, with filters passed to the server.
- **AE-002 (R2)** Area browsing, condition state query, condition refresh and acknowledgement are relayed. An acknowledgement is a write for the purposes of SEC-006, SEC-007 and SEC-008.
- **AE-003 (R2)** During a link break no events are invented. After reconnection the facade triggers a condition refresh, and buffered events are delivered if store-and-forward is on.

## 4.4 Network and protocol (NET)

- **NET-001 (R1)** All traffic between two nodes uses one TCP connection to one configurable port. The default port number is chosen in WP-1.2 after checking the IANA registry.
- **NET-002 (R1)** The protocol is versioned. Nodes negotiate the highest common version and a capability set at connection. A node refuses a peer with no common version and says so in plain language on both sides.
- **NET-003 (R1)** Which node listens and which node dials is configured independently of the OPC role. The server-side node may dial out to the client-side node, so that no inbound port is opened into the control network.
- **NET-004 (R1)** Frames may be compressed. Compression is negotiated and can be switched off.
- **NET-005 (R1)** Data changes are batched per group update. Frame size is bounded. Credit-based flow control stops a slow receiver from exhausting memory on the sender.
- **NET-006 (R1)** IPv4, IPv6 and host names are supported. The protocol carries no network addresses, so address translation between the nodes does not matter.
- **NET-007 (R2)** A link may be established through an HTTP CONNECT proxy.
- **NET-008 (R2)** One-way mode: a sender publishes a configured item list in one direction with no return traffic, for use across a data diode. The receiver presents a read-only facade. Details follow the research package WP-6.8.
- **NET-009 (R2)** The protocol description (framing, messages, state machines) is published with the product.

## 4.5 Security (SEC)

- **SEC-001 (R1)** Every link is encrypted and integrity-protected with TLS 1.2 or later. There is no plaintext option, no "open mode" and no default or built-in key.
- **SEC-002 (R1)** Both nodes authenticate each other with certificates pinned at pairing. A node accepts only peers in its authorised list.
- **SEC-003 (R1)** Pairing uses a file exported by one node and imported by the other. The file holds the address, port, the exporter's certificate fingerprint and a one-time enrolment token that expires (default 24 hours) and works once.
- **SEC-004 (R1)** An allow-list of source addresses and ranges is checked before the TLS handshake.
- **SEC-005 (R1)** A peer reaches only the OPC servers explicitly exposed to it. Nothing is exposed by default.
- **SEC-006 (R1)** Each exposure may be read-only. All write calls are then refused at the server-side node.
- **SEC-007 (R1)** Item rules per exposure: allow and deny patterns for browse, read and write separately. A write to an item with no write rule is refused when rules exist.
- **SEC-008 (R1)** Audit log, append-only: link up and down, pairing, configuration changes, refused connections, and every write with time, peer, calling Windows account on the client node, server, item, value and result.
- **SEC-009 (R1)** The facade's COM registration allows local activation and local access only. The installer and the manual explain how to close remote DCOM once the tunnel works.
- **SEC-010 (R1)** Private keys and enrolment secrets are stored so that only the service account and administrators can read them.
- **SEC-011 (R2)** Certificates issued by the site's certificate authority may replace the self-signed ones, with a revocation list.
- **SEC-012 (R2)** Rules may depend on the Windows account of the calling OPC client, conveyed from the client node.
- **SEC-013 (R3)** A documentation set is prepared for an IEC 62443-4-1 / 4-2 assessment: threat model, security requirements, hardening guide, update process. The product does not claim certification unless an accredited body grants it.

## 4.6 Reliability (REL)

- **REL-001 (R1)** Keep-alive messages run in both directions. The detection time is configurable (default at most 6 s; minimum 750 ms).
- **REL-002 (R1)** On link loss the client-side node keeps every local client session. It sets the quality of every item of that link to bad with the communication-failure sub-status, and notifies subscribed clients once.
- **REL-003 (R1)** Reconnection is automatic with increasing delay and random spread. After reconnection the session state is rebuilt (TUN-006) and current values are refreshed.
- **REL-004 (R1)** A write, or any other call that needs the server, made during a link break fails immediately with a tunnel error code. It is never queued.
- **REL-005 (R1)** The server-side node detects that a real OPC server has stopped or hung (shutdown notice, failed status call, call time-out), reports it as bad quality, and reconnects to it automatically.
- **REL-006 (R1)** Store-and-forward, optional per exposure: while the link is down the server-side node keeps subscription updates in a bounded buffer (memory and disk). On reconnection it delivers them in order with their original timestamps and then resumes live data. The buffer limit and the overflow rule (drop oldest) are configurable and shown in the status items.
- **REL-007 (R2)** A link may have a second network path. Traffic moves to it on failure and back by rule.
- **REL-008 (R2)** A client-side exposure may name a second server-side node or a second OPC server and fail over to it.
- **REL-009 (R1)** The service sets Windows recovery actions, watches its own worker threads, and writes a crash dump locally on failure.
- **REL-010 (R1)** Values, qualities and timestamps pass unchanged. The clock difference between the nodes is measured at connection and shown; it is never applied to data.

## 4.7 Configuration (CFG)

- **CFG-001 (R1)** Configuration is one versioned JSON file, validated on load and saved atomically. An invalid file is refused with the line and the reason, and the last good configuration stays active.
- **CFG-002 (R1)** A configuration tool with a graphical interface covers everything in the file.
- **CFG-003 (R1)** A command line covers everything the graphical tool does, with non-zero exit codes on failure.
- **CFG-004 (R1)** A pairing wizard exports and imports the pairing file and tests the link.
- **CFG-005 (R1)** The tools show the exact Windows firewall rule needed and can apply it on request.
- **CFG-006 (R1)** A pre-flight check on each node reports, before pairing: the service account's access to each OPC server, whether the OPC proxy/stub components are registered, port availability, clock, and the operating-system and patch level.
- **CFG-007 (R1)** Changes that do not need a restart (exposures, rules, logging level) apply while running.
- **CFG-008 (R2)** A node may be configured from its paired node by an authorised administrator over the tunnel.
- **CFG-009 (R1)** The whole configuration can be exported and imported, and the installer accepts a configuration file for unattended deployment.

## 4.8 Diagnostics (DGN)

- **DGN-001 (R1)** Status items appear to OPC clients under a reserved branch in each proxied server (the branch name is configurable and can be disabled): link state, round-trip time, last error, reconnect count, up-time, peer name and version, queue depth, update rate, clock difference, buffer fill, licence state.
- **DGN-002 (R1)** Logging with levels, rotation and size limit, and key events in the Windows event log.
- **DGN-003 (R1)** A trace of OPC calls and protocol messages with results and timings, switchable per exposure while running.
- **DGN-004 (R1)** A DCOM-hardening checker reads the documented KB5004442 events and settings on the computer and explains, in plain language, why a direct DCOM connection fails and what the tunnel replaces.
- **DGN-005 (R1)** A support bundle command collects configuration (secrets removed), logs, versions, operating-system and patch level.
- **DGN-006 (R1)** A built-in test client in the command line: list servers, browse, read, subscribe and, when explicitly enabled, write.
- **DGN-007 (R1)** A live monitor in the configuration tool shows peers, sessions, groups, items and rates.
- **DGN-008 (R3)** A local assistant explains log patterns (for example disconnections at the interval of a firewall idle time-out) and error codes. It is rule-based first. It runs offline. It changes nothing.

## 4.9 OPC UA and integration (UA, INT)

- **UA-001 (R3)** Modern build: an OPC UA server endpoint presents the proxied Classic servers to UA clients.
- **UA-002 (R3)** Modern build: a connection to an OPC UA server is presented to Classic clients as a local DA server.
- **INT-001 (R3)** Publication of selected items to an MQTT broker.
- **INT-002 (R3)** Server-to-server bridging by a table of item links.
- **INT-003 (R3)** A local administration interface (JSON) for status and configuration, for scripts and other applications.
- **INT-004 (R3)** NEXUS SCADA can use the tunnel as a transport and read its status through INT-003.

## 4.10 Platform, licence and non-functional requirements (PLT, LIC, NFR)

- **PLT-001 (R1)** Legacy build: Windows Server 2008 SP2, 2008 R2, 2012, 2012 R2, and the matching desktop versions. Windows XP SP3 and Server 2003 SP2 if WP-0.2 succeeds.
- **PLT-002 (R1)** Modern build: Windows 10, Windows 11, Windows Server 2016, 2019, 2022, 2025, x64.
- **PLT-003 (R1)** A legacy node and a modern node interoperate fully. This pairing is tested as the main use case.
- **PLT-004 (R1)** No run-time to install: static C run-time, no .NET, no redistributable packages. The only outside components are the OPC proxy/stub components that an OPC computer already has.
- **PLT-005 (R1)** Footprint targets: each executable under 5 MB; idle memory under 30 MB.
- **PLT-006 (R1)** Installer with silent switches, clean uninstall that leaves configuration on request, and a portable mode in which the service executable installs and removes itself.
- **PLT-007 (R2)** An MSI package for the modern build.
- **PLT-008 (R1)** Executables and installers are code-signed. How signatures verify on unpatched legacy systems is checked in WP-0.2 **[confirm]**.
- **LIC-001 (R1)** An offline signed licence file names the licensee, the feature set and the node or pair it covers. No activation over the internet.
- **LIC-002 (R1)** Without a licence the product runs with every licensed feature of the chosen tier for a limited session (default 2 hours) and can be restarted.
- **LIC-003 (R1)** Licence flags gate feature groups (DA; HDA; A&E; redundancy; one-way; UA) so that tiers and a free tier can be defined without code change.
- **NFR-001 (R1)** Performance targets of Section 6.7.
- **NFR-002 (R1)** Memory stays bounded under any peer behaviour; every queue has a limit and a stated overflow rule.
- **NFR-003 (R1)** No call is executed twice and no call is reported as done when it was not. A call interrupted by a link break is reported as failed.
- **NFR-004 (R1)** Malformed, truncated or hostile network input never crashes the service and never reaches COM.
- **NFR-005 (R1)** Quick-start guide, administrator guide and a troubleshooting chapter.
- **NFR-006 (R1)** No telemetry. No connection except to configured peers.
- **NFR-007 (R1)** The manual and the licence state that the tunnel carries control writes, that testing by the vendor is analytical validation of the software, and that commissioning on a live plant is the site's decision under its own procedures.

# 5. Technical specification

This section takes the place of the engineering-calculation specification in the master brief. The category has no numerical solver. Its equivalent is the exact mapping of OPC calls, the protocol and the link rules.

## 5.1 Purpose and how the tunnel replaces DCOM

OPC Classic uses COM. Between two computers COM becomes DCOM, which needs matching authentication settings, many dynamic ports and, since KB5004442, a minimum authentication level that old systems may not support. COM between two programs on the same computer is not affected. The tunnel therefore keeps every COM call local:

```
OPC client ──local COM──► [client-side node: facade]
                                   │  one TLS connection, one port
                                   ▼
                          [server-side node: connector] ──local COM──► real OPC server
```

## 5.2 The facade on the client node (COM server)

- For each exposure the service registers a class identifier, a ProgID, the OPC category identifiers for the specification versions it serves, and an application identifier that points COM at the service. COM starts the service if a client connects while it is stopped. Identifiers come from the OPC Foundation's published definitions.
- One class factory per exposure creates a server object per client connection. Server and group objects are free-threaded.
- Client callbacks (data change, read complete, write complete, cancel complete, shutdown) are issued from a dedicated callback thread per client so that one slow client cannot delay another.
- The identity of the calling client is read from COM for the audit log (SEC-008).
- The facade holds the session model: per client, its groups; per group, its settings and items; per item, the client handle, the server handle on the remote side, the last value, quality and timestamp.

## 5.3 The connector on the server node (COM client)

- For each session the connector creates the real server object locally and mirrors the groups and items requested by the facade.
- It registers its own callback sinks with the real server and forwards every callback as a protocol message, batched per group update.
- The service account must have local launch and access permission for the real server. Where a server runs only in an interactive user's session, the manual describes the account settings; the pre-flight check (CFG-006) detects the case.

## 5.4 Mapping rules

| Subject | Rule |
|---|---|
| Handles | The facade gives the client its own server handles and maps them to the remote ones. A remote handle never reaches the client |
| Read from cache | Answered from the facade's last values when the group is active and subscribed; otherwise relayed. The behaviour is the same as the specification's cache read: the value last sent by the server |
| Read from device | Always relayed |
| Write | Always relayed. Refused locally if the link is down (REL-004) or at the server-side node if a rule forbids it |
| Asynchronous calls | The facade returns immediately with a cancel identifier. The completion callback carries the server's results. A link break completes outstanding transactions with a failure result per item |
| Results | Call result and per-item results pass unchanged. Tunnel failures use one facility of error codes defined in WP-1.4 and listed in the manual |
| Quality on link loss | Bad, communication failure (quality value 0x18), last value kept. Option per exposure: uncertain, last usable value (0x44) |
| Timestamp on link loss | The time of detection on the client node |
| Server status during link loss | "Communication fault" state where the specification defines one **[confirm in WP-2.8]**; start time and group count stay local |
| Deadband and update rate | Applied by the real server. The tunnel adds nothing unless a minimum interval is configured for an exposure |
| Data types | A fixed binary encoding per VARIANT type (WP-1.4): integers little-endian, reals IEEE 754, strings UTF-8 with length, dates as the OPC date value, arrays with element type and count |
| Timestamps | 64-bit count of 100 ns intervals in UTC, unchanged |
| Locale | The client's locale is passed; error strings come from the real server |

## 5.5 Protocol (AJTP)

**Layers:** TCP → TLS 1.2 or later with mutual certificate authentication → frames → messages.

**Frame:** length (4 bytes), message type (2), flags (2: compressed, more-follows), channel (4), sequence number (4), payload. Little-endian. Default maximum 1 MiB; larger payloads are split with more-follows.

**Channels:** channel 0 is control. Every client session on an exposure has its own channel, so sessions do not block each other.

**Connection sequence:**

1. Listener checks the source address against the allow-list.
2. TLS handshake. Each side checks the other's certificate against its authorised peers, or accepts an unknown certificate only together with a valid enrolment token (pairing).
3. HELLO in both directions: protocol versions supported, node identifier, build, capability bits, clock.
4. Both sides adopt the highest common version. If none, both log the reason and close.
5. Sessions open on demand: OPEN names an exposure; the server-side node checks it against SEC-005 and answers with the server's status and capabilities.

**Message groups** (full list in Appendix B): control (HELLO, KEEPALIVE, CLOSE, ERROR, CREDIT), discovery (LIST_SERVERS), session (OPEN, CLOSE_SESSION, STATUS, SHUTDOWN_NOTICE), group (ADD_GROUP, SET_STATE, REMOVE_GROUP), item (ADD_ITEMS, VALIDATE, REMOVE_ITEMS, SET_ACTIVE, SET_DATATYPE, SET_DEADBAND), input/output (READ, WRITE, ASYNC_READ, ASYNC_WRITE, REFRESH, CANCEL, and their completions), notification (DATA_CHANGE), browse (BROWSE, GET_PROPERTIES), replay (REPLAY_BEGIN, REPLAY_END, BUFFERED_DATA).

**Request and response:** every request carries a request identifier. Every request gets exactly one response or the link fails. A response that arrives for an unknown identifier is a protocol error.

**Flow control:** each side grants credit in bytes per channel. A sender with no credit waits. Data-change messages that wait longer than the group's update period are merged so that only the latest value per item is sent, unless store-and-forward is on, in which case nothing is merged.

**Compression:** per frame, negotiated; a frame is sent uncompressed when compression does not shrink it.

**Robustness:** every length and count is checked against a limit before memory is allocated. A frame that fails a check closes the link with an ERROR that names the check.

## 5.6 Link supervision

| Parameter | Default | Range |
|---|---|---|
| Keep-alive interval | 2 s | 250 ms – 60 s |
| Missed keep-alives before the link is down | 3 | 2 – 10 |
| Detection time (interval × missed) | 6 s | 750 ms and up |
| Call time-out | 30 s | 1 s – 600 s |
| Reconnect delay | 1 s, doubling to 30 s, with ±20 % random spread | first delay 0.5 – 10 s; maximum 5 – 300 s |
| Real-server status poll | 5 s | 1 – 60 s |

Round-trip time is measured on every keep-alive and published as a status item. A call that times out is reported as failed (NFR-003); it does not by itself take the link down.

## 5.7 Reconnection and replay

1. Link up; versions agreed.
2. For every live client session the facade sends OPEN, then its groups and items in bulk messages.
3. The server-side node validates each item. Items the server no longer accepts keep bad quality with the server's error code.
4. If store-and-forward is on, the server-side node sends buffered updates in order (REPLAY_BEGIN … BUFFERED_DATA … REPLAY_END). Clients receive them as ordinary data changes with their original timestamps.
5. The facade requests a refresh. Live data resume.

Target: 50 000 items rebuilt within 30 s on a LAN (Section 6.7).

## 5.8 Store-and-forward buffer

- One buffer per exposure on the server-side node: a memory ring backed by a disk file with a size limit.
- Entry: item reference, value, quality, timestamp.
- The real server stays subscribed during the link break, so buffering needs at least one group that was active before the break. The buffer does not create subscriptions by itself.
- Overflow drops the oldest entries and counts them. The count is a status item and an audit record.
- Use is advised for data logging clients. It is off by default because a control client should see only current values.

## 5.9 Security design

| Subject | Design |
|---|---|
| TLS library | Statically linked, the same in both builds, independent of the operating system's own TLS (old systems lack modern cipher suites). Candidates and the selection criteria are in Section 6.2; chosen in WP-0.2 |
| Cipher suites | Forward-secret key exchange with authenticated encryption only. No static RSA key exchange, no CBC suites, no renegotiation |
| Node identity | An elliptic-curve key pair and a self-signed certificate created at installation. Never shipped, never shared between nodes |
| Pairing | Exporter writes the pairing file with a random one-time token. Importer connects, proves the token inside TLS, and each node stores the other's certificate fingerprint. The token is then void |
| Authorisation | Order of checks for every request: link authenticated → exposure allowed for this peer → operation allowed (read-only) → item rule → licence flag |
| Audit | Written before the result is returned for writes. A failed audit write refuses the OPC write |
| Local COM | Facade access and launch permissions are local only |
| Secrets at rest | Protected with the operating system's data-protection service under the machine scope, plus file permissions |

## 5.10 Verification of this section

Every rule above becomes test cases in Part 3: specification-conformance tests of the facade against the OPC DA specifications and a compliance tool where available; equality tests that compare what a client sees through the tunnel with what it sees directly; protocol conformance, boundary and fuzz tests; link-failure tests with injected faults. No expected value is taken from this document where an OPC specification defines it; the specification is transcribed in the work package with a citation.

# 6. Architecture

## 6.1 Technology evaluation

| Option | Assessment | Verdict |
|---|---|---|
| C++ native | Direct COM; static linking; runs on every target; highest risk of memory errors, reduced by ownership rules, sanitiser builds and fuzzing | **Chosen** (D1) |
| C# / .NET | Fastest to write; COM interop exists; needs a .NET run-time the legacy servers may not have or may not be allowed to add; the nearest competitor already has this weakness | Rejected |
| Rust | Memory-safe; COM is workable through bindings; support for Windows before 7 has been removed from current tool-chains **[confirm]**, so the legacy build would need an old pinned compiler | Rejected for the service; reconsider if the legacy stretch target is dropped |
| Python | Not suitable for a COM server service on legacy systems | Rejected |
| WPF, WinUI, Avalonia for the configuration tool | Need run-times or newer systems | Rejected; plain Win32 dialogs with the common controls are used so that the tool runs everywhere the service does |
| SQLite, PostgreSQL | No relational data in this product. JSON file for configuration; flat files for logs, audit and buffer | Not used |

## 6.2 Third-party components

| Need | Candidate | Licence (to confirm in WP-0.2/0.6) | Selection criteria |
|---|---|---|---|
| TLS and cryptography | Mbed TLS (first choice); BearSSL; OpenSSL | Apache-2.0; MIT; Apache-2.0 **[confirm]** | Builds with the legacy tool-chain; runs on the oldest target; TLS 1.2 with forward-secret authenticated suites; maintained; static linking allowed |
| Compression | LZ4 | BSD-2-Clause **[confirm]** | Small, fast, C |
| JSON | A header-only C++11 parser | MIT **[confirm]** | No build system needs |
| OPC UA (R3, modern build) | open62541 | MPL-2.0 **[confirm]** | Server and client; C; static linking terms acceptable |
| MQTT (R3) | A small C client | To be selected | As above |
| Installer | NSIS | zlib-style **[confirm]** | Produces installers that run on every target |

No component under a licence that would oblige release of the product's source is linked.

## 6.3 Build variants

| Item | Legacy build | Modern build |
|---|---|---|
| Architecture | x86 | x64, plus an x86 COM helper |
| Tool-chain | The last Microsoft tool-set that targets the legacy systems **[confirm in WP-0.2: the Visual Studio 2017 XP-compatible tool-set is the candidate]** | Current Microsoft tool-set |
| Language level | C++14 | C++14 (same source) |
| C run-time | Static | Static |
| Protocol and features | Identical | Identical, plus UA and MQTT in R3 |
| Windows interfaces | Only those present on the oldest target; newer ones loaded at run time when present | Same code |

One CMake project builds both. Continuous integration builds and tests both on every change.

## 6.4 Processes and threads

| Process | Content |
|---|---|
| `ajtunnel.exe` | The service: all roles, command line, test client, checker. Also runs in console mode |
| `ajtunnel-cfg.exe` | The configuration tool |
| `ajtunnel-com32.exe` | Modern build only: helper for 32-bit in-process servers |

Threads in the service: one network input/output pool (completion ports); one protocol thread per link; the COM multi-threaded apartment pool for facade calls; one callback thread per client; one connector thread pool for calls to real servers with a time-out guard; one supervisor thread; one log writer. No thread holds a lock while it calls COM or the network.

## 6.5 Modules

| ID | Module | Responsibility | Release |
|---|---|---|---|
| M-01 | Service host | Service control, console mode, recovery settings, start-up order, shutdown | R1 |
| M-02 | Configuration store | JSON schema, validation, atomic save, change notification | R1 |
| M-03 | Transport | Sockets, TLS, listener and dialer, allow-list | R1 |
| M-04 | Codec | Frames, messages, VARIANT encoding, limits | R1 |
| M-05 | Link and session manager | Handshake, versions, channels, credit, keep-alive, reconnect, replay | R1 |
| M-06 | DA facade | COM server objects, class factories, registration, session model, callbacks | R1 |
| M-07 | DA connector | COM client to real servers, sinks, time-out guard, server supervision | R1 |
| M-08 | Discovery | Enumeration of installed OPC servers | R1 |
| M-09 | Security | Identity, pairing, authorised peers, rules, audit | R1 |
| M-10 | Buffer | Store-and-forward ring and file | R1 |
| M-11 | Diagnostics | Logs, event log, trace, status items, DCOM checker, support bundle | R1 |
| M-12 | Command line and test client | All commands | R1 |
| M-13 | Configuration tool | Windows of Section 7 | R1 |
| M-14 | Licence | Licence file verification, feature flags, trial timer | R1 |
| M-15 | Installer | Installer, silent mode, portable mode | R1 |
| M-16 | HDA facade and connector | HDA mapping | R2 |
| M-17 | A&E facade and connector | A&E mapping | R2 |
| M-18 | One-way mode | Sender and receiver | R2 |
| M-19 | Redundancy | Second path, fail-over | R2 |
| M-20 | UA gateway | UA server and client mapping | R3 |
| M-21 | Integration | MQTT, bridging, administration interface | R3 |

Dependency rule: M-06 and M-07 never talk to each other directly, even in the "both" role on one computer. They meet only through M-05. This keeps one code path and makes the loop-back configuration the standard automated test bench.

## 6.6 Module detail for the core

| Field | M-05 Link and session manager | M-06 DA facade | M-07 DA connector |
|---|---|---|---|
| Inputs | Configuration of links; frames from M-04; requests from M-06; callbacks from M-07 | COM calls from OPC clients; responses and notifications from M-05 | Requests from M-05; callbacks from real servers |
| Processing | State machine per link: closed → connecting → handshaking → up → down → retry. Channel table. Credit accounting. Request table with time-outs. Replay driver | Session model. Handle maps. Cache. Local handling of link-down state. Callback queues per client | Mirror of groups and items on the real server. Sink objects. Call guard that abandons a hung call after the time-out and marks the server suspect |
| Outputs | Requests and notifications delivered once and in order per channel; link state events | COM results and callbacks to clients; status items | Responses and DATA_CHANGE batches; server state events |
| Error conditions | No common version; authentication failure; credit violation; unknown request identifier; time-out | Client disappears without releasing; client callback blocks or fails | Server refuses activation; access denied; server hangs; server shuts down |
| Handling | Close with a named reason; retry by rule; never retry authentication failures faster than the maximum delay | Release the session after the callback fails repeatedly; never block other clients | Report as bad quality with the server's code; reconnect by rule |
| Performance | No copy of payloads between M-04 and M-06/M-07 beyond one encode and one decode | A cache read does not touch the network | Batching of a group update into one message |
| Tests | State-machine tests with a scripted peer; fault injection | Conformance tests; equality tests against direct connection | Tests against simulation servers including a deliberately hung server |

Full twenty-field module sheets are written per work package before coding, as in the other product packages.

## 6.7 Performance targets

These are design targets. They are not measurements and not vendor benchmarks.

| Quantity | Target | Condition |
|---|---|---|
| Items per link | 50 000 | — |
| Sustained value changes | 20 000 per second | Modern build, LAN |
| Sustained value changes | 5 000 per second | Legacy reference machine (two cores, 2 GB), LAN |
| Added delay on a data change | under 10 ms median, under 50 ms 99th percentile | LAN, excluding the server's update rate |
| Synchronous read of 1 000 items | under 50 ms more than a direct local read | LAN |
| Rebuild after reconnection | 50 000 items in under 30 s | LAN |
| Memory | under 150 MB at 50 000 items | — |
| Processor | under 10 % of one core at 5 000 changes per second | Legacy reference machine |
| Continuous run | 30 days without restart or memory growth | Soak test |

## 6.8 Files and folders

| Data | Location |
|---|---|
| Programs | `%ProgramFiles%\SpanCOM OPC Tunneler\` |
| Configuration, identity, licence | `%ProgramData%\SpanCOM OPC Tunneler\` (the all-users application-data folder on systems without it) |
| Logs, audit, trace, buffer, crash dumps | `…\SpanCOM OPC Tunneler\data\` under the same folder, with size limits |

Configuration schema outline is in Appendix C.

# 7. User interface

## 7.1 Configuration tool windows

| Window | Purpose | Main content | Validation and errors |
|---|---|---|---|
| Overview | State at a glance | Role; service state; links with state, round-trip time, peer and version; exposures with session and item counts; licence state | A broken item shows the reason and the next step |
| Role and service | First-time set-up | Role choice; service account; start type; port; firewall rule with "apply" | Account is tested for the rights it needs |
| Pairing wizard | Create or accept a pairing | Export: choose address, port, validity; save file. Import: open file; test; show the peer's fingerprint for confirmation | Expired or used token is named as such |
| Exposures (server-side) | Choose what a peer may reach | Discovered OPC servers; per peer: exposed, read-only, item rules, buffer | Pre-flight result per server |
| Remote servers (client-side) | Choose what appears locally | Servers offered by each peer; local ProgID or alias; quality rule on link loss | ProgID conflict detected before registration |
| Link settings | Timing and direction | Listen or dial; keep-alive; time-outs; reconnect; compression | Values outside range are refused with the range |
| Security | Peers and rules | Authorised peers with fingerprints; allow-list; revoke | Revoking a peer closes its link at once |
| Monitor | Live view | Sessions, groups, items, rates, queues; trace switch per exposure | — |
| Diagnostics | Find the cause | DCOM checker result; pre-flight; logs with filter; support bundle | — |
| Licence | Licence state | Licensee, features, trial time left; load licence file | Invalid file is refused with the reason |

Every action in the tool is a command of the command line, and the tool shows the equivalent command so that it can be scripted.

## 7.2 Command line

`ajtunnel service install|remove|start|stop|status` · `ajtunnel config show|validate|import|export|set` · `ajtunnel pair export|import|list|revoke` · `ajtunnel expose list|add|remove|rule` · `ajtunnel remote list|add|remove` · `ajtunnel check preflight|dcom|link` · `ajtunnel test servers|browse|read|subscribe|write` · `ajtunnel log tail|trace` · `ajtunnel support bundle` · `ajtunnel licence show|load`

## 7.3 Principal workflow (restore a broken OPC link)

1. Install on the server computer; choose server-side; run the pre-flight check; expose the OPC server; export the pairing file.
2. Install on the client computer; choose client-side; import the pairing file; the remote server appears; accept its ProgID.
3. Point the OPC client at the same ProgID on its own computer.
4. Check the status items and the monitor. Close remote DCOM when satisfied.

Target: under 15 minutes for an engineer who has not used the product before.

# 8. Differentiation

| Opportunity | What the product does | Basis |
|---|---|---|
| Legacy operating systems | Firm support for Server 2008 and 2012 families; XP/2003 if the trial succeeds | Evidence: most benchmark products dropped them |
| No prerequisites | Static native executable | Evidence: benchmark products need run-times |
| Security that cannot be left off | No plaintext mode; pairing with one-time token | Evidence: weak default found in the reference product's old version |
| Honest failure behaviour | Writes never queued; bad quality within seconds; buffered data clearly ordered and time-stamped | Proposed design |
| Self-diagnosis | Pre-flight, DCOM checker, status items, support bundle, test client | Proposed; partly evidenced by Matrikon's status tags and Softing's telegram log |
| Simple licence | Per pair, offline, with a real trial | Evidence: prices of the two vendors that publish them |
| Documented protocol | Published in R2 | Proposed |

# 9. Risks

| Risk | Level | Mitigation |
|---|---|---|
| COM facade behaves differently from a real server in some corner and breaks a particular client | High | Conformance tests; equality tests against direct connection; a test matrix of common OPC clients; trace to diagnose in the field |
| The legacy tool-chain or the TLS library does not work on the oldest systems | High | WP-0.2 trial before any other work; XP/2003 is a stretch target that can be dropped without changing the design |
| Memory or threading defects in AI-written C++ | High | Ownership rules, static analysis and sanitiser builds in CI; fuzzing of the protocol; 30-day soak test; independent review of the core |
| A hung OPC server blocks the service | High | Call guard with time-out and a suspect state per server; no shared lock across COM calls |
| A control write is delivered late or twice | High | D7 and NFR-003; request identifiers; writes fail on link loss |
| OPC Foundation terms do not allow the planned use of interface definitions or redistribution | Medium | WP-0.6 before any build ships; the installer can require the components instead of carrying them |
| Code-signing does not verify on unpatched legacy systems | Medium | WP-0.2; document the manual verification by hash |
| Users treat the tunnel as approved for safety-related control | High | NFR-007 statements; audit log; read-only exposure as the recommended default |
| Trademark | Medium | "OPC" is used descriptively; no benchmark product names in the interface; the product name is checked before sale |

# Appendix A. Requirement prefixes

| Prefix | Area | Section |
|---|---|---|
| TUN | Tunnel core | 4.1 |
| DA | Data Access | 4.2 |
| HDA, AE | Historical Data Access; Alarms and Events | 4.3 |
| NET | Network and protocol | 4.4 |
| SEC | Security | 4.5 |
| REL | Reliability | 4.6 |
| CFG | Configuration | 4.7 |
| DGN | Diagnostics | 4.8 |
| UA, INT | OPC UA; integration | 4.9 |
| PLT, LIC, NFR | Platform; licence; non-functional | 4.10 |

# Appendix B. Protocol messages (outline)

| Group | Messages |
|---|---|
| Control | HELLO, HELLO_ACK, KEEPALIVE, KEEPALIVE_ACK, CREDIT, ERROR, CLOSE |
| Pairing | ENROL, ENROL_ACK |
| Discovery | LIST_SERVERS, SERVER_LIST |
| Session | OPEN, OPEN_ACK, CLOSE_SESSION, GET_STATUS, STATUS, SHUTDOWN_NOTICE |
| Group | ADD_GROUP, SET_GROUP_STATE, REMOVE_GROUP and their responses |
| Item | ADD_ITEMS, VALIDATE_ITEMS, REMOVE_ITEMS, SET_ACTIVE, SET_DATATYPE, SET_DEADBAND, SET_SAMPLING and their responses |
| Input/output | READ, READ_RESULT, WRITE, WRITE_RESULT, ASYNC_READ, ASYNC_WRITE, REFRESH, CANCEL, READ_COMPLETE, WRITE_COMPLETE, CANCEL_COMPLETE |
| Notification | DATA_CHANGE |
| Browse | BROWSE, BROWSE_RESULT, GET_PROPERTIES, PROPERTIES |
| Replay | REPLAY_BEGIN, BUFFERED_DATA, REPLAY_END |
| R2 additions | HDA_*, AE_*, ONEWAY_SNAPSHOT, ONEWAY_UPDATE, REMOTE_CONFIG_* |

The numeric codes, field layouts and state machines are fixed in WP-1.4 and WP-1.5 and become the published description of NET-009.

# Appendix C. Configuration outline

```
{
  "schema": 1,
  "node":    { "name": "...", "role": "server-side | client-side | both" },
  "service": { "account": "...", "log_level": "info" },
  "links": [
    { "name": "to-scada", "mode": "listen | dial", "address": "...", "port": 0,
      "peer_fingerprint": "...", "allow": ["10.1.2.0/24"],
      "keepalive_ms": 2000, "missed": 3, "call_timeout_ms": 30000,
      "reconnect": { "first_ms": 1000, "max_ms": 30000 }, "compression": true }
  ],
  "exposures": [
    { "link": "to-scada", "server": "Vendor.OPCServer.1", "read_only": true,
      "rules": { "browse": ["*"], "read": ["*"], "write": [] },
      "buffer": { "enabled": false, "max_mb": 64 } }
  ],
  "remotes": [
    { "link": "to-plant", "server": "Vendor.OPCServer.1", "local_progid": "Vendor.OPCServer.1",
      "quality_on_loss": "bad-comm-failure", "status_branch": "_AJTunnel" }
  ]
}
```
