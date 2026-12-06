# OPC Tunneler: requirements

**Issue 1 - 6 December 2026.** These rows detail requirements PRO-028 and PRO-033 to PRO-035 of the PowerStudio – NEXUS SCADA specification (repository `SCADA_APP`, `docs/srs/SPECIFICATION.md`). IDs here are fixed and are never renumbered. P = priority: M must, S should, C could.

## 1 The product in one picture

```
 OPC client program            network             OPC DA server
 (historian, report tool)                          (old SCADA, PLC server)
        |  local COM                                     |  local COM
 [ Tunneler, client-side role ] ===== one encrypted port ===== [ Tunneler, server-side role ]
     modern or old computer                                 often the old computer
```

Neither side uses DCOM across the network. Each copy talks to its neighbour program on the same computer only.

## 2 Requirements

| ID | The product shall | P | Accepted when |
|---|---|---|---|
| TUN-001 | run as a Windows service that starts with the computer and restarts itself after a failure | M | service survives a restart of the computer and a killed process |
| TUN-002 | take its role from its settings: server side, client side, or both at once towards different partners | M | one installation package serves both ends |
| TUN-003 | in the server-side role, connect to one or more classic OPC DA servers on its own computer (Data Access 2.05a and 3.0), browse their items, read, and subscribe to changes | M | items of a third-party DA server browsed and updating |
| TUN-004 | in the client-side role, present itself on its own computer as a classic OPC DA server (2.05a and 3.0) that client programs can browse, read and subscribe to, showing the remote server's items with value, quality and time stamp unchanged | M | a third-party DA client reads remote items with DCOM disabled between the computers |
| TUN-005 | carry all data between the two copies over one TCP port, chosen in the settings, with the connection opened from whichever side the settings say (so a firewall needs one rule in one direction) | M | works through a firewall with a single rule |
| TUN-006 | encrypt and authenticate the tunnel with its own encryption library (TLS 1.2 or later), independent of the operating system, using a shared secret or certificates | M | capture shows no clear text; a partner without the secret is refused |
| TUN-007 | accept connections only from addresses on a permitted list | M | unlisted address refused and logged |
| TUN-008 | be read-only unless writing is enabled on both copies; log every write | M | write refused with either switch off |
| TUN-009 | reconnect automatically after a network break or a restart of either OPC program, and mark values as bad quality while the link is down | M | cable pulled for 5 minutes: values go bad, then recover with no action |
| TUN-010 | never block or crash the neighbouring OPC program: time-outs on every call, one failing item or partner does not affect others | M | a hung OPC server stops only its own items |
| TUN-011 | install and run on Windows Server 2008 and Windows Server 2012, 32-bit and 64-bit, with nothing else to install (legacy build), and on current Windows (modern build); the two builds work with each other | M | legacy copy on Server 2008 serves a modern copy on Windows 11 |
| TUN-012 | install into one folder; settings, logs and secrets stay in that folder; uninstall removes everything | M | no file outside the folder except the service registration and the OPC registration |
| TUN-013 | provide a settings window: role, partner address, port, secret, permitted addresses, read-only switch, list of connected OPC servers, connection test | M | a tunnel set up from the window with no file editing |
| TUN-014 | show status: link up or down, partner version, items subscribed, updates per second, last error; also offered as OPC items so a SCADA can alarm on them | S | link loss visible in the window and as an item |
| TUN-015 | write a log with levels and size limit, and export a support package | S | log does not grow without limit |
| TUN-016 | handle at least 20,000 items and 5,000 value changes per second on one tunnel | S | load test with no lost update |
| TUN-017 | reduce traffic with send-on-change, an optional deadband per group and compression | S | idle items cause no traffic |
| TUN-018 | present its data as an OPC UA server, and connect to OPC UA servers, so classic and UA programs can be mixed on either side | S | a UA client reads items that come from a classic DA server |
| TUN-019 | serve several partners and several client programs at once | S | two clients on one copy, two server-side copies behind it |
| TUN-020 | carry historical data access (HDA) and alarms and events (A&E) | C | later; not in the first release |
| TUN-021 | offer a time-limited or item-limited free mode and a licence key for full use | C | decided when the shareware release is planned |
| TUN-022 | speak a documented tunnel protocol, so that the SCADA core can connect to a tunneler directly without COM | M | SCADA_APP step R-29 reads items through a tunneler |

## 3 Not in scope

Changing the OPC server or client programs; DCOM configuration help; any protocol other than classic OPC and OPC UA.

## 4 Open points

- Whether the Server 2008 machines on site are the original release or R2, and their service-pack level (owner to check).
- Terms for shipping the OPC Foundation core components (proxy/stub files and the server browser) with the installer: to be read before any release outside the owner's company.
- Product name for release, and whether the ajpowerapps.com branding of the owner's other tools applies.
