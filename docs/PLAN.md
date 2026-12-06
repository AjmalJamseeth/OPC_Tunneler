# OPC Tunneler: plan

**Issue 1 - 6 December 2026.** One step per pull request, in this order. "Closes" lists IDs from `REQUIREMENTS.md`. This plan covers steps R-27 and R-28 of the SCADA development plan.

| Step | Work | Closes | Done when |
|---|---|---|---|
| T-00 | Repository documents. | none | done 6 December 2026 |
| T-01 | **Prove the builds first.** CMake project with the two code layers, `core/` and `win/`. A tiny service that only starts, writes a log line and stops. Presets: Linux (core and tests), legacy 32/64-bit (toolset v141), modern 32/64-bit. The owner runs the legacy build on a Windows Server 2008 machine or virtual machine. | TUN-001, TUN-011 (proof) | the legacy service starts on Server 2008 and on Server 2012; the modern one on Windows 11. **Stop here if it does not; report to the owner.** |
| T-02 | Tunnel protocol in `core/`: full definition in `TUNNEL_PROTOCOL.md`, frame codec, session with Hello and keep-alive, encryption with the chosen library, permitted-address list. Tested on Linux with two in-process ends. | TUN-005, TUN-006, TUN-007, TUN-022 | every message has a good and a bad test; a wrong secret is refused |
| T-03 | Service shell: settings file in the installation folder, logging with size limit, install and remove the service from the command line, automatic restart. | TUN-001, TUN-012, TUN-015 | installs, starts with Windows, removes cleanly |
| T-04 | Server-side role: OPC DA client. List local servers, browse, groups, items, subscribe, read; time-outs on every call. | TUN-003, TUN-010 | values of a simulation DA server flow into the tunnel |
| T-05 | A small command-line monitor for the far end that lists and prints tunnelled items. This proves the whole path before the hardest step. | none | values from the old computer appear on the new one |
| T-06 | Client-side role: OPC DA server. COM registration, browse, groups, items, change callbacks, read; quality and time stamp unchanged; bad quality when the link is down. | TUN-004, TUN-009 | a third-party DA client reads the remote items with DCOM disabled between the computers |
| T-07 | Settings window (native, works on Server 2008) with connection test and status. | TUN-013, TUN-014, TUN-002 | a tunnel is set up with no file editing |
| T-08 | Writing, behind the two switches, with the write log. | TUN-008 | refused with either switch off; logged when on |
| T-09 | Robustness and load: reconnection in every order of failure, several partners and clients, 20,000 items, send-on-change, deadband, compression. | TUN-009, TUN-010, TUN-016, TUN-017, TUN-019 | load test passes; cable-pull test passes |
| T-10 | OPC UA face on both sides. | TUN-018 | a UA client reads classic items |
| T-11 | Installer into one folder for both builds, user guide, and a test with the OPC programs the owner names. | TUN-012 | installed and removed on Server 2008 and Windows 11 |

Later, only when the owner asks: historical data and alarms (TUN-020), licence and free mode (TUN-021).

## Stopping points
- T-01 is a gate: no further step starts until the legacy build is proven on a real Server 2008.
- Ask the owner before: adding a third-party library with a licence outside the permitted list, anything that leaves the repository, any release.

## What the owner provides
- Microsoft C++ build tools on the build laptop, with the v141 toolset and ATL for it.
- A Windows Server 2008 and a Windows Server 2012 machine or virtual machine for tests.
- A classic OPC DA server and client to test against (a free simulation server is enough to start).
