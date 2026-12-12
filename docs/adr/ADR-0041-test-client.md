# ADR-0041 — Test client: commands, write guard, local only

- **Date:** 12 December 2026. **Work package:** WP-4.9. **Status:** *provisional*.

## Context

DGN-006 (Part 2, 4.8): "A built-in test client in the command line: list servers, browse, read, subscribe and, when explicitly enabled, write." Part 2, 7.2 names `test servers|browse|read|subscribe|write`. Options are not given.

## Decision

1. **Options:** `--server <progid>` for every command; `--branch`, `--flat` (browse); `--items <id>[,<id>...]` (read, subscribe; item IDs containing a comma cannot be given, which is rare in DA); `--cache` (read); `--rate <ms>` 10 to 3 600 000 and `--seconds <n>` 1 to 3 600 (subscribe); `--item`, `--value`, `--type i4|r8|bool|string` (write).
2. **Write guard:** `test write` without `--enable-write` writes nothing and ends with code 2 (usage), naming the flag. There is no configuration switch: every write is a deliberate act typed by a person.
3. **Local only:** the client connects to servers on this computer (CLSCTX_LOCAL_SERVER, or in-process, or the 32-bit helper of WP-2.10). Across computers the tunnel's local servers (remotes) are used, which also tests the tunnel; remote DCOM is what the product replaces.
4. **Output:** one line per item: item ID, value, VARTYPE name, quality as text (`good`, `bad (comm failure)`, ...), timestamp in UTC; errors as the HRESULT and its text from the server's `GetErrorString`.

5. **The 32-bit helper** is the one next to `spancom.exe` (where the installer puts it); the environment variable `SPANCOM_COM32_HELPER` names another, for tests whose program lies elsewhere.

## Alternatives considered

- **Writes enabled by a configuration field.** Not taken: a field left on makes every later write casual.
- **A graphical test client.** Not in R1; the tool's monitor (WP-4.10) shows the tunnel's own view.

## Owner

For information. Name the third-party simulation servers that may be used (see "Owner actions open"), and the acceptance is repeated with them.
