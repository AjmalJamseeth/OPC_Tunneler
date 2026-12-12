# Citation: Microsoft KB5004442, DCOM hardening (WP-4.7, TC-505)

**Source:** Microsoft support article *KB5004442 — Manage changes for Windows DCOM Server Security Feature Bypass (CVE-2021-26414)*, https://support.microsoft.com/en-us/topic/kb5004442-manage-changes-for-windows-dcom-server-security-feature-bypass-cve-2021-26414-f1400b52-c141-43d2-941e-37ed901c769c, page dated 20 March 2023, read on 12 December 2026. Read, not copied: what follows is in the project's own words.

## What the checker relies on

| Point | What the article establishes |
|---|---|
| Events | Three events in the **System** log. 10036 on the DCOM **server**: an activation was refused because the client asked for a lower authentication level than the server requires; the record names the client's user, SID and address. 10037 on the **client**: an application that sets its activation authentication level explicitly asked for less than required. 10038 on the **client**: the same with the default level |
| Required level | Packet integrity (RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, 5) or higher, for activation that is not anonymous. Anonymous activation is not affected |
| Registry | `HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Ole\AppCompat`, DWORD `RequireIntegrityActivationAuthenticationLevel`: 0 hardening off, 1 on; absent means on. Not present by default; a restart is needed after a change; later updates leave it alone |
| Phases | 8 June 2021: off by default, can be switched on. 14 June 2022: on by default, can still be switched off. 14 March 2023: always on; the registry value no longer switches it off |
| Client side | From the November 2022 update, Windows DCOM clients raise non-anonymous activation to packet integrity themselves (Server 2016 and 2019 from December 2022; an anonymous-activation fix for older systems in January 2023). A client on an older update level, or a third-party client that sets a low level explicitly, is what fails |
| Versions | The article applies to Server 2008 to 2022 and Windows 7 to 11. The error events are listed only for Server 2012 R2 / Windows 8.1 (October 2021 update) and later; Server 2008, 2008 R2 and 2012 do not log them |

## Not in the article — **[confirm]**

- **Event source name.** The article does not name it. Microsoft Q&A threads about these events (for example https://learn.microsoft.com/en-us/answers/questions/1055789/event-id-10036-distributedcom) show the source as "DistributedCOM". The checker matches the three IDs in the System log from that source. To be confirmed on a lab machine with real events (owner, TC-505).
- **Order of the insertion strings of event 10036.** The article says the record names the client's domain, user, SID and address, but not in which order. The checker assumes that order; if it differs it still counts the events, and only the names shown would be mixed up. To be confirmed in the lab.
