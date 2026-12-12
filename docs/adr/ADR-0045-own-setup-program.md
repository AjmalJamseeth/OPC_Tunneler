# ADR-0045 — The setup program is written in the project's own C++

- **Date:** 12 December 2026. **Work package:** WP-5.2. **Status:** *provisional*.

## Context

PLT-006: installer with silent switches, clean uninstall that keeps the configuration on request, and a portable mode. CFG-009: the installer accepts a configuration file. Part 2, 6.2 names NSIS as the candidate installer tool, its licence marked **[confirm]**. NSIS is not on the build laptop; using it means fetching and pinning a new third-party tool, and its installer stub would be linked into every setup program (a new third-party component under a licence still to be confirmed in WP-0.6). CLAUDE.md: technology changes wait for the owner; third-party code only under licences that allow closed-source distribution.

## Decision

1. The setup program `spancom-setup.exe` is a small C++14 program of this repository, built with the same toolsets as the product (x86 v141 for the legacy build, x64 for the modern build), so it runs on every target of its build. It carries the build's files as one stored ZIP in a resource, written by a build-time packing tool from the existing ZIP writer (WP-4.8), and checks each file's CRC when unpacking. No new tool and no new third-party code.
2. It does only what the product's own command line already does for the service: it runs the installed `spancom.exe` for `config import`, `service install`, `service start`, `service stop` and `service remove`, so there is one implementation of each.
3. Switches: `/S` silent; `/D=<folder>`; `/CONFIG=<file>` (checked before anything is changed; a broken file installs nothing); `/ACCOUNT=`, `/PASSWORD=` as for `service install`; `/NOSERVICE`; `/PORTABLE` (unpack only); `/UNINSTALL` with `/KEEPDATA`; `/DATA=<folder>` (another data folder). Exit codes: 0 done, 1 failed, 2 wrong switches, 3 done but a file is removed only at the next restart of Windows.
4. **What uninstall keeps:** PLT-006 says the configuration is kept "on request". Interactively the window asks, with "keep" as the default answer; silently the data folder (configuration, identity, licence, audit log, logs, buffers) is removed unless `/KEEPDATA` is given. *The owner may prefer that a silent uninstall keeps the data by default, since it holds the audit log.*
5. Not elevated: interactively the program asks Windows for administrator rights (the usual prompt); silently it fails with code 1 and says why. `/PORTABLE` needs no rights.
6. For the tests only, `/TESTREG` writes the "Programs and Features" entry under the current user instead of the computer, and `/MENU=<folder>` puts the Start-menu entry into a given folder. Neither weakens anything: both write only where the current user may write anyway.
7. The window is plain: a question before the install, the result after it. The folder is chosen with `/D=`; no wizard pages.

## Alternatives considered

- **NSIS:** the specification's candidate; a new tool to fetch, pin and confirm, a scripting language of its own, and a stub linked into the product. Kept as the fallback if the owner prefers a known installer.
- **Windows Installer (MSI, WiX):** needs WiX and .NET on the build laptop; MSI behaviour on Windows XP / Server 2003 would need its own checks.
- **A ZIP and a script:** no uninstall entry, no silent configuration import.

## Consequences

- A known installer's polish (wizard pages, folder dialog) is missing; the switches and the command line cover the work.
- Signing (PLT-008) applies to `spancom-setup.exe` like any program: unsigned until the owner buys the certificate (ADR-0007).

## Owner

To confirm: an own setup program instead of NSIS; and point 4 (what a silent uninstall keeps).
