# SpanCOM OPC Tunneler — Part 1 of 3: Research and Benchmark

**Category:** OPC Classic tunnelling (DCOM bypass). **Reference product:** Matrikon OPC UA Tunneller.
**Deliverables in this part:** Document 1 (commercial software research), Document 2 (feature comparison matrix), gap analysis.
**Companion parts:** Part 2 (specification), Part 3 (development plan).
**Prepared:** 7 December 2026. This part is a condensed record of the research report produced in the project conversation of the same date. The full report, with its 89 source links, stays in that conversation. Feature identifiers (F-A01 to F-F08) are preserved so that Part 2 can trace to them.

**Verification classes:** **V** verified from official documentation; **R** reported by a credible secondary source; **I** inferred; **U** unknown (not published or not retrieved). An unknown is not proof that a feature is absent.

---

## 1. Summary

- The closest equivalents to Matrikon OPC UA Tunneller are Cogent DataHub DA/UA Tunneller, Integration Objects OPCNet Broker and Softing dataFEED OPC Tunnel / OPC UA Tunnel. Each installs a component on the client node and one on the server node and carries OPC over one TCP port.
- Microsoft's DCOM hardening (KB5004442) has been mandatory since 14 March 2023 and cannot be switched off. Old unpatched OPC nodes fail against hardened ones. Vendors now present tunnelling, or conversion to OPC UA at both ends, as the remedy [V, Microsoft; R, vendor notes].
- Only OPCNet Broker (and the DA-only Kassl tools) still document Windows XP / Server 2003 support in a current release. Matrikon, Softing and Kepware start at Server 2008 R2 or later. None of the eleven products is a small native single-executable tool.
- Published prices: Matrikon USD 2,200 (UA+DA) to USD 4,800 (UA+DA+HDA+A&E); DataHub DA Tunneller pack USD 1,516.80 per endpoint including one year of maintenance; Advosol USD 2,190 for a 10-licence package. Other vendors do not publish prices.

## 2. Selection

| # | Product | Vendor | Why selected |
|---|---|---|---|
| 0 | OPC UA Tunneller (reference) | Matrikon / Honeywell | Classic↔Classic, Classic↔UA, UA↔Classic in one package |
| 1 | DataHub DA Tunneller / UA Tunneller | Skkynet (Cogent); sold by Software Toolbox | Purpose-built tunnel; strongest documented reliability and security set; outbound-only |
| 2 | OPCNet Broker DA/HDA/AE | Integration Objects | Transparent tunnel for all three Classic specifications; widest documented OS range |
| 3 | dataFEED OPC Tunnel / OPC UA Tunnel | Softing | Two tunnel types in one suite; ABB OPC Tunnel interoperability |
| 4 | UaGateway (also sold by Prosys) | Unified Automation | Classic↔UA wrapper and proxy; a tunnel when installed at both ends |
| 5 | Kepware Server + OPC UA Client driver (TOP Server is the same mechanism) | PTC | Widely deployed UA-based tunnel between two instances |
| 6 | GenBroker / DataWorX | ICONICS (Mitsubishi Electric) | Long-standing DCOM replacement with NAT traversal |
| 7 | OPC UA Wrapper (Wrapper + Proxy) | Integration Objects | Classic clients, including HDA and A&E, to UA servers |
| 8 | OAS Platform | Open Automation Software | DCOM-free networking on its own TCP service; one-way mode |
| 9 | XML-DA Client-Side and Server-Side Gateways | Advosol | Standards-based OPC XML-DA bridge with a published price |
| 10 | dOPC XGate + dOPC XCOM | Kassl | Very small XML-DA gateway pair that still lists Windows XP |

**Rejected or merged:** Prosys OPC UA Gateway (same product as UaGateway, I); TOP Server and Kepware LinkMaster / OPC Connectivity Suite (merged into 5); Matrikon OPCtoUA MDB Adapter (same vendor); OPC Expert "OPC Tunneler" (free download, commercial licensing U, noted as freeware); OPCTI OPC Rescue and Advosol OpcSecurityAnalyzer (diagnostic tools, not tunnellers). For Triangle MicroWorks, Takebishi, inray OPC Router, Peakboard, B-Scada, Graybox, Tani, SAE-IT, Bihl+Wiedemann, Eurotherm/Schneider, HMS/Beijer, Rockwell FactoryTalk Linx Gateway, OPC Labs and Novotek, no primary-source evidence of client/server Classic tunnelling was found in the research budget. They were not validated and are not proven absent.

## 3. Summary table

| # | Product | Current version | OPC specifications | Transport and port | Legacy OS in current release | Licence and price | Class |
|---|---|---|---|---|---|---|---|
| 0 | Matrikon OPC UA Tunneller | 8.0.1.9820 | DA 3.0, HDA 1.2, A&E 1.1; UA DA, HA, AC | Proprietary TCP (classic default 21379) and OPC UA; AES 64/96/128 | Server 2008 R2 SP1, 2012 R2. Old classic v4.1 covered 2000/XP/2003/2008 | USD 2,200–4,800 perpetual; 30-day trial | V |
| 1 | DataHub DA/UA Tunneller | V11 | DA 2 and 3; A&E add-on; UA, UA A&C, UA HDA server | DHTP over TCP with SSL; outbound-only; proxy; diode | Server 2008/R2 SP1, 2012/R2. XP and 2003 in v8 only | USD 1,516.80 per endpoint (DA); subscription option; 1-hour restartable trial | V |
| 2 | OPCNet Broker | U | DA, HDA, AE; no UA | .NET Remoting over TCP; one configurable port; encrypted (cipher U) | XP, 2003, 2008, 2012 to 2025 | Per machine and specification; 30-day trial; price U | V |
| 3 | Softing dataFEED OPC Tunnel / UA Tunnel | Suite V5.72 | DA 1.0a, 2.05, 3.0; UA 1.04 tunnel | Proprietary Softing/ABB tunnel; OPC UA tunnel; ports U | Server 2008 R2, 2012 R2; no XP/2003 | Licence SKUs; 72-hour demo; price U | V |
| 4 | UaGateway | 1.7.4 | DA 2.05a, 3.0, A&E, HDA (raw only), XML-DA; UA | OPC UA binary; ReverseConnect | U (32-bit service) | Feature keys; 1-hour evaluation; price U | V |
| 5 | Kepware Server | 7.0.236.0 | DA 1.0 and 2.05a tunnel; UA | OPC UA, port 49320 (R) | 7.0 drops Server 2012; V6 covered 2008 R2 and 2012; V5 covered XP/2003/2008 | Licence per instance; price U | V/R |
| 6 | ICONICS GenBroker / DataWorX | GENESIS64 10.97 | DA 3.0, A&E 1.10, HDA 1.20 | Proprietary TCP/IP and SOAP/XML; NAT | U | U | V (older documents) |
| 7 | IO OPC UA Wrapper | U | DA, HDA, AE clients to UA | OPC UA over TCP, HTTPS, HTTP | U | U | V (limited) |
| 8 | OAS Platform | U | DA; UA | OAS TCP 58727; one-way mode | U | U | V |
| 9 | Advosol XML-DA Gateways | U | DA 2.05 and 3.0 through XML-DA 1.0.1 | HTTP | U | USD 2,190 for 10 licences | V |
| 10 | Kassl dOPC XGate + XCOM | U | DA 2 clients through XML-DA 1.01 | HTTP | XP, Vista, 7 to 11 | Trial and paid; price U | V |

Facts worth carrying into the design:

- Matrikon's old classic Tunneller ran in open mode by default, and an empty key field fell back to a hard-coded key [V, v4.1 manual on a third-party mirror]. A new product must not copy this.
- Matrikon UA Tunneller needs several Visual C++ and .NET runtimes plus OPC Core Components [V]. OPCNet Broker needs .NET 2.0 or 4.0 [V].
- UaGateway is 32-bit only, passes raw HDA data only, and maps only the six standard DA properties [V].
- Softing's UA Tunnel creates the client configuration by importing a file exported by the tunnel server [V]. Softing logs tunnel telegrams [V].
- DataHub mirrors data between two instances instead of relaying calls, detects breaks in milliseconds and keeps the OPC client connection alive [V, vendor].
- OPC Expert's free tunneller needs the port open in one direction only and offers 128- and 256-bit encryption [V, vendor].

## 4. Feature comparison matrix

**Legend:** F fully supported; P partially; O optional module; E external integration; N not supported; ? not publicly confirmed. Columns: M Matrikon; 1 DataHub; 2 OPCNet Broker; 3 Softing; 4 UaGateway; 5 Kepware; 6 ICONICS; 7 IO UA Wrapper; 8 OAS; 9 Advosol; 10 Kassl. **Imp** engineering importance (C critical, H, M, L). **Cx** implementation complexity. **Pri** suggested priority for the new product.

| ID | Feature | M | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | Imp | Cx | Pri |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| F-A01 | Classic DA 2.05a tunnelling | F | F | F | F | F | F | F | P | P | F | F | C | M | P0 |
| F-A02 | DA 3.0 through the tunnel | F | F | ? | F | F | ? | F | ? | ? | F | P | H | M | P1 |
| F-A03 | HDA tunnelling | F | ? | F | ? | O | ? | F | F | ? | N | N | H | H | P2 |
| F-A04 | A&E tunnelling | F | O | F | ? | F | ? | F | F | ? | N | N | H | H | P2 |
| F-A05 | UA clients to Classic servers (wrap) | F | F | N | F | F | F | ? | F | F | N | N | M | H | P3 |
| F-A06 | Classic clients to UA servers (proxy) | F | F | N | F | F | F | ? | F | F | N | N | M | H | P3 |
| F-A07 | Single configurable TCP port | F | F | F | F | F | F | F | F | F | F | F | C | L | P0 |
| F-A08 | Open or documented wire protocol | P | N | N | P | F | F | N | F | N | F | F | M | H | P2 |
| F-A09 | Transparent ProgID proxy | F | P | F | ? | P | N | P | F | N | P | P | C | H | P0 |
| F-A10 | Runs as a Windows service | F | ? | F | F | F | ? | ? | ? | F | P | ? | C | L | P0 |
| F-B01 | Outbound-only or reverse connection | O | F | ? | ? | F | ? | ? | ? | P | N | N | H | M | P1 |
| F-B02 | Proxy, DMZ and NAT traversal | ? | F | F | ? | F | P | F | ? | F | P | P | H | M | P1 |
| F-B03 | Data-diode or one-way mode | ? | F | ? | ? | ? | ? | ? | ? | F | N | N | M | M | P2 |
| F-B04 | Store-and-forward buffering | ? | P | P | F | O | ? | ? | ? | F | N | N | H | H | P1 |
| F-B05 | Fast link-loss detection, local session kept, quality flagged | ? | F | F | F | ? | ? | ? | ? | ? | ? | ? | C | M | P0 |
| F-B06 | Redundancy or failover path | ? | O | ? | ? | P | O | O | ? | ? | N | N | M | H | P2 |
| F-B07 | Data compression | F | ? | F | ? | ? | ? | ? | ? | ? | N | N | M | L | P1 |
| F-B08 | Several servers over one tunnel | F | F | ? | F | F | F | F | F | F | ? | ? | H | M | P0 |
| F-B09 | MQTT or cloud output | N | F | N | O | N | ? | ? | N | F | N | N | L | M | P3 |
| F-B10 | Server-to-server bridging | ? | O | N | F | F | ? | F | ? | F | N | N | L | M | P3 |
| F-C01 | Transport encryption | F | F | F | F | F | F | P | F | F | P | ? | C | M | P0 |
| F-C02 | User or certificate authentication | P | F | F | F | F | F | ? | ? | ? | P | ? | C | M | P0 |
| F-C03 | Item-level access control or read-only mode | O | F | O | P | P | P | ? | ? | ? | ? | ? | H | M | P1 |
| F-C04 | IP allow-list | F | ? | P | ? | ? | ? | ? | ? | ? | ? | ? | H | L | P0 |
| F-C05 | Audit log of connections and writes | ? | ? | ? | P | ? | ? | ? | ? | ? | ? | ? | H | L | P1 |
| F-C06 | IEC 62443 certification (not only a claim) | ? | ? | P | ? | ? | ? | ? | ? | ? | ? | ? | M | H | P3 |
| F-D01 | Health and status tags for OPC clients | F | P | ? | ? | P | P | ? | ? | ? | ? | ? | H | L | P0 |
| F-D02 | Protocol or telegram trace logging | P | ? | ? | F | ? | F | ? | ? | ? | ? | ? | H | L | P0 |
| F-D03 | Remote configuration | ? | F | ? | P | P | ? | ? | ? | P | ? | ? | M | M | P2 |
| F-D04 | Pairing by configuration export and import | ? | ? | ? | F | ? | ? | ? | ? | ? | ? | ? | H | L | P0 |
| F-D05 | Built-in or bundled test client | E | P | ? | F | ? | ? | ? | ? | ? | E | E | M | L | P1 |
| F-E01 | Scripting or API | ? | F | ? | P | P | ? | ? | ? | F | E | E | L | M | P3 |
| F-E02 | Auto-discovery of servers | ? | ? | ? | ? | F | P | ? | ? | ? | ? | ? | M | M | P1 |
| F-F01 | Windows XP / Server 2003 in the current release | N | N | F | N | ? | N | ? | ? | ? | ? | F | H (niche) | M | P0 (legacy build) |
| F-F02 | Server 2008 / 2008 R2 | P | F | F | P | ? | P | ? | ? | ? | ? | ? | C (niche) | M | P0 |
| F-F03 | Server 2012 / 2012 R2 | P | F | F | P | ? | P | ? | ? | ? | ? | ? | C (niche) | L | P0 |
| F-F04 | Server 2025 | F | ? | F | F | ? | F | ? | ? | ? | ? | ? | H | L | P0 (modern build) |
| F-F05 | Native 64-bit | F | F | ? | ? | N | ? | ? | ? | ? | ? | ? | H | M | P1 |
| F-F06 | Non-Windows endpoint | N | P | N | N | ? | N | ? | ? | ? | ? | N | L | H | P3 |
| F-F07 | Free time-limited trial | F | F | F | F | F | ? | ? | ? | F | F | F | H | L | P0 |
| F-F08 | Published price | F | F | N | N | N | N | N | N | N | F | N | H | L | P0 |

Technical method and standards per feature: a local COM OPC client at the server node and a local COM OPC server facade at the client node, with calls or data carried over TCP (F-A01, F-A09); OPC DA 2.05a and 3.0, OPC HDA 1.20, OPC A&E 1.10; IEC 62541 for the UA paths; Microsoft DCOM and KB5004442 as the reason; IEC 62443 for security claims.

## 5. Gap analysis

| # | Question | Finding | Basis |
|---|---|---|---|
| 1 | Common to most products | DA tunnelling, one configurable port, encryption, Windows service, free trial, several servers over one link | Evidence |
| 2 | Only in selected products | Data-diode mode (DataHub, OAS); outbound-only (DataHub, UaGateway; Matrikon only in a separate adapter); ABB tunnel interoperability (Softing); all three Classic specifications in a transparent tunnel (Matrikon, OPCNet Broker, ICONICS); XP/2003 in a current release (OPCNet Broker, Kassl) | Evidence |
| 3 | Needing extra modules or licences | Matrikon prices HDA and A&E as tiers; DataHub sells A&E, redundancy and bridging as add-ons; OPCNet Broker charges per specification and sells tag security separately; UaGateway needs add-on keys for store-and-forward; Kepware needs a redundancy plug-in | Evidence |
| 4 | Poorly implemented or hard to use | Hard-coded default key in Matrikon's old classic Tunneller; UaGateway 32-bit and lossy on HDA aggregates and vendor properties; Kepware documents Classic tunnelling for DA 1.0/2.05a only; Advosol states limited security; heavy runtime prerequisites; undisclosed ciphers and ports | Evidence. User-forum reports were not collected |
| 5 | Workflow improvement | One wizard on both nodes with a signed pairing file; firewall rule generated; a pre-flight check of local COM access | Proposed |
| 6 | Automation | Discovery of local OPC servers; scripted mass deployment from a configuration file and a command line | Proposed (UaGateway already lists local COM servers) |
| 7 | Diagnostics and reporting | Link round-trip time, queue depth, reconnect count and last error as OPC items; a DCOM-hardening checker that reads the documented events 10036 to 10038; one-click support bundle | Partly evidence (Matrikon status tags), partly proposed |
| 8 | Interoperability | Optional OPC UA endpoint on the server role; own documented framed protocol. No vendor's proprietary protocol is documented, and none may be reverse-engineered | Proposed |
| 9 | AI-assisted diagnostics | Local, offline explanation of log patterns and error codes | Proposed, unproven |
| 10 | Differentiated product | Legacy operating systems, a small native service with no runtime dependencies, simple low-cost per-pair licensing | Proposed, grounded in items 2 to 4 |

## 6. Caveats

- Prices are list prices seen at the time of research. Two DataHub pages disagree on the UA+DA pack (USD 1,762.80 and USD 1,818.00). Whether one Matrikon purchase covers both ends is not confirmed.
- Facts about the old classic MatrikonOPC Tunneller come from a 2012 manual on a third-party mirror and may not describe later versions.
- "IEC 62443-aligned" (Integration Objects) and "50,000+ changes per second" (DataHub) are vendor claims without an independent certificate or test.
- Prosys OPC UA Gateway equals UaGateway, and TOP Server equals the Kepware mechanism, by inference.

## 7. Principal sources

| Subject | Source |
|---|---|
| DCOM hardening timeline | Microsoft KB5004442: https://support.microsoft.com/en-us/topic/kb5004442-manage-changes-for-windows-dcom-server-security-feature-bypass-cve-2021-26414-f1400b52-c141-43d2-941e-37ed901c769c |
| Windows Server 2012 end of support | https://learn.microsoft.com/en-us/lifecycle/announcements/windows-server-2012-r2-end-of-support |
| Matrikon OPC UA Tunneller | https://www.matrikonopc.com/opc-ua/products/opc-ua-tunneller.aspx ; https://www.matrikonopc.com/opc-ua/products/which-tunneller.aspx |
| Cogent DataHub tunnellers | https://cogentdatahub.com/products/tunnellers/datahub-da-tunneller/ ; https://softwaretoolbox.com/datahub/pricing-and-ordering |
| Integration Objects OPCNet Broker | https://integrationobjects.com/faq ; https://integrationobjects.com/opc-products/opc-tunneling/opcnet-broker-da/ |
| Softing dataFEED tunnels | https://industrial.softing.com/products/opc-opc-ua-software-platform/opc-server-middleware/datafeed-opc-tunnel.html ; https://industrial.softing.com/us/products/opc-opc-ua-software-platform/opc-server-middleware/datafeed-opc-ua-tunnel.html |
| Unified Automation UaGateway | https://www.unified-automation.com/products/ua-runtime-software/uagateway.html ; https://documentation.unified-automation.com/uagateway/1.7.4/html/limitations.html |
| Kepware OPC UA Client driver | https://www.kepware.com/de-de/products/kepserverex/drivers/opc-ua-client/ |
| ICONICS GenBroker | https://docs.iconics.com/V10.96/GENESIS64/Help/Com/Tools/Data/DATA10001002_GenBroker.htm |
| Integration Objects OPC UA Wrapper | https://opcconnect.opcfoundation.org/2017/12/upgrade-your-legacy-opc-systems-to-opc-ua/ |
| Open Automation Software | https://openautomationsoftware.com/knowledge-base/getting-started-opc-client/ |
| Advosol gateways | https://advosol.com/category/15/servers-and-tools |
| Kassl dOPC XCOM | https://www.kassl.de/opc/xcom.shtml |
| OPC Expert tunneller | https://opcexpert.com/opc-tunneler/ |
