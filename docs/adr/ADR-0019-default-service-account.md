# ADR-0019 — Default service account: LocalSystem

- **Date:** 8 December 2026. **Work package:** WP-2.11. **Status:** *provisional*.

## Context

TUN-002: the service runs "under a configurable account". `spancom install` needs a default for when no account is given. Part 2 says the service account needs local launch and access permission for each real OPC server (Part 2, section 5, COM mapping). The pre-flight check (CFG-006) reports when it is missing.

## Decision

- **Default:** with no `--account`, the service runs as LocalSystem. Most OPC servers on site computers already allow it local launch and access, so a first installation works without DCOM changes.
- **Another account:** `spancom install --account <name> --password <pw>` installs the service under that account and grants it "log on as a service".
- **Secret files:** the node's secret files are readable by the account the service runs under, and by SYSTEM and Administrators (SEC-010).

## Alternatives considered

- **LocalService or NetworkService.** These are less powerful, but usually have no launch or access permission on OPC servers. The first installation would then fail on most sites until DCOM is changed.
- **No default.** The engineer must choose at install. This is safer, but it is one more decision in the first-time set-up, which the 15-minute target (Part 3, roadmap C) argues against.

## Consequences

The first-time wizard (Phase 4) offers the account choice, with LocalSystem preselected and the trade-off explained in one sentence.

## Owner

A provisional default with a security trade-off. Please confirm LocalSystem, or name the default you prefer. Not urgent: it matters from the installer (WP-5.x).
