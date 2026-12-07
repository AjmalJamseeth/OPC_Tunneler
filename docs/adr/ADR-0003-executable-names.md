# ADR-0003 — Executable names

- **Date:** 7 December 2026. **Work package:** WP-0.1. **Status:** *provisional* (reversible until the installer, WP-5.2, ships).
- **Context:** ADR-0001 renamed the product to SpanCOM OPC Tunneler and left the executable names (`ajtunnel*.exe` in Part 2, 6.4 and 7.2) to WP-0.1.

## Decision

| Part 2 name | New name | Role |
|---|---|---|
| `ajtunnel.exe` | `spancom.exe` | Service, command line, test client, checker |
| `ajtunnel-cfg.exe` | `spancom-cfg.exe` | Configuration tool |
| `ajtunnel-com32.exe` | `spancom-com32.exe` | Modern build only: 32-bit helper |

The command line of Part 2, 7.2 reads accordingly: `spancom service install`, `spancom pair export`, and so on. The default status branch `_AJTunnel` (Appendix C) becomes `_SpanCOM`. The protocol working name AJTP is not changed here (ADR-0001).

## Reason

Short, matches the product name, no initials of a person. Nothing is installed anywhere yet, so the change costs nothing now.

## Owner

Told in `docs/PROGRESS.md`. Say if another name is wanted before WP-5.2.
