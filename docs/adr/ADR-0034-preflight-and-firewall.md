# ADR-0034 — Pre-flight check and firewall rule: what is checked, and two added commands

- **Date:** 12 December 2026. **Work package:** WP-4.3. **Status:** *provisional*.

## Context

CFG-005 asks the tools to "show the exact Windows firewall rule needed and apply it on request". CFG-006 lists what the pre-flight check reports. Part 2, 7.2 has no command for the firewall rule, yet every action of the tool must be a command (Part 2, 7.1, last line).

## Decision

1. **Two commands are added to Part 2, 7.2:**
   - `spancom check firewall [--link <l>]` shows the rule and whether it is in place;
   - `spancom service firewall [--link <l>]` applies it.
   Showing is a check. Applying changes the system like the other `service` commands and, like them, needs administrator rights.
2. **The rule.** One inbound rule per listening link:
   - TCP on the link's port;
   - limited to the program `spancom.exe`;
   - named `SpanCOM OPC Tunneler - <link>`;
   - remote addresses: the link's allow-list where it lists addresses or ranges (NET-005), otherwise any.
   It is shown as the equivalent `netsh advfirewall firewall add rule …` line and applied through the Windows Firewall interface (`INetFwPolicy2`, present from Vista and Server 2008). Applying again replaces the rule of the same name. Dialing links need none.
3. **Account permissions.** Launch and access rights are read from:
   - the server's AppID when it has its own `LaunchPermission` and `AccessPermission`;
   - otherwise the computer's defaults (`DefaultLaunchPermission`, `DefaultAccessPermission`).
   They are evaluated for the service account's SID with the Windows authorisation functions (Authz), without logging on as that account. The machine-wide limits (`MachineLaunchRestriction`, `MachineAccessRestriction`) are evaluated the same way. A right missing in either place is a problem.

   The check covers the permissions only. Whether the server then starts under that account is shown by the test client (WP-4.9).
4. **Service account.** The account is `service.account` from the configuration; empty means LocalSystem (ADR-0019).
5. **Proxy/stub.** The OPC interfaces checked are IOPCServer, IOPCItemMgt, IOPCSyncIO, IOPCAsyncIO2, IOPCGroupStateMgt, IOPCBrowseServerAddressSpace, IOPCItemProperties, IOPCDataCallback, IOPCCommon and IConnectionPointContainer (DA 2.05a, Appendix IDL). An interface is "registered" when `Interface\{IID}\ProxyStubClsid32` names a class whose `InprocServer32` file exists. The modern build checks both registry views and reports each.
6. **Severity:**
   - **problem:** the tunnel cannot work this way; the exit code is 1;
   - **warning:** it may work, but it is fragile (an "interactive user" server, the Windows Time service stopped);
   - **ok.**

## Alternatives considered

- **Applying the rule by running `netsh`.** Not taken: the output of netsh is localised and hard to check. The interface returns errors as codes. The netsh line is still shown, so that an administrator can type it.
- **Logging on as the service account to test real activation.** Not taken: it needs the account's password, and the activation itself belongs to the test client (WP-4.9).

## Consequences

- WP-4.7 (DCOM-hardening checker) adds its findings to the same report format.
- WP-5.2 (installer) can call `spancom service firewall` when asked.

## Owner

Told in `docs/PROGRESS.md`. The two added commands are a small extension of Part 2, 7.2. Say if you want the rule shaped differently, for example without the program limit.
