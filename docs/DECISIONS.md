# Technical decisions

| # | Decision | Reason |
|---|---|---|
| D-001 | C++17 with the Microsoft compiler; legacy build with toolset v141, modern build with the current toolset; static C runtime | classic OPC is COM; one file with nothing to install on old servers; the current toolset no longer targets Server 2008 or 2012 |
| D-002 | Code split into a portable `core/` (tested on Linux) and a Windows-only `win/` | the development container is Linux; protocol and encryption can be fully tested there |
| D-003 | Own encryption library kept in the repository, not the operating system's | the encryption built into Server 2008 is outdated |
| D-004 | *Provisional:* the library choices (encryption, OPC UA) are made in T-02 and T-10 from the permitted licences and recorded here | choose with the legacy build in hand |
