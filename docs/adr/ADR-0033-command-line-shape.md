# ADR-0033 — Command line: syntax, exit codes, commands of later packages

- **Date:** 12 December 2026. **Work package:** WP-4.1. **Status:** *provisional* (reversible until the installer, WP-5.2, ships).

## Context

Part 2, 7.2 names the command groups and sub-commands of the command line (`ajtunnel`, renamed `spancom` by ADR-0003), but not their options or exit codes. CFG-003 asks for non-zero exit codes on failure. Several sub-commands belong to functions that later work packages build:
- `check preflight` (WP-4.3);
- `check dcom` (WP-4.7);
- `test browse|read|subscribe|write` (WP-4.9);
- `log tail|trace` (WP-4.6);
- `support bundle` (WP-4.8);
- `licence show|load` (WP-5.1).

Changes applied while the service runs are WP-4.4 (CFG-007).

## Decision

1. **Exit codes**, the same for every command:

   | Code | Meaning |
   |---|---|
   | 0 | done |
   | 1 | failed; the reason is printed |
   | 2 | the command line is wrong; the usage of that group is printed |
   | 3 | the command exists but its function comes with a later work package; the package is named |

   `service status` and `check link` answer a question. They return 0 when the answer is "running" or "up", and 1 otherwise, so that a script can test them.
2. **Options** are named (`--link <name>`), never positional, except the field and value of `config set`. Every group has a usage text (`spancom help <group>`, or the group without a sub-command).
3. **Commands of later packages** are present from now on and return code 3 with the name of the package. Each package that adds the function replaces the code-3 answer and its test.
4. **The service entry.** Windows starts the service with `spancom service --data … --name …` (WP-2.11). A `service` followed by `install`, `remove`, `start`, `stop` or `status` is a command; `service` followed by anything else stays the entry used by Windows. The older single words `install`, `uninstall`, `servers`, `console` and `version` stay as synonyms, because the lab scripts use them.
5. **Changes while the service runs.** Until WP-4.4, a command that changes the configuration, the peers or the enrolments writes the files and, when the service is running, prints that the change applies at the next start (`spancom service stop`, then `spancom service start`).
6. **Pairing on the importing node.** `pair import` adds or updates a dial link with the exporter's address, port and fingerprint. It also keeps the one-time token in a protected secret file, `identity\pending.dat` (SEC-010, the same protection as the other identity files). The host gives the token to that link, which sends it once (WP-1.6). The entry is removed when the exporter has accepted it or when it has expired.
7. **Export and import** (CFG-009) cover `config.json`, which is the whole configuration. The node identity, peers, enrolments and pending tokens are secrets bound to one computer (SEC-010). They are never exported: a node is paired again instead.
8. **Item rule patterns** are edited one at a time (`expose rule … --kind read --add <pattern>`, `--remove <pattern>`, `--clear`), because item identifiers may contain any separator character.
   - When an exposure gets its first rule, the other two lists start as `*` (everything). Without that, a single write rule would stop browsing and reading, because an empty list allows nothing (ADR-0028). The command says so when it happens.
   - When a list is emptied, the command warns that nothing is allowed for that operation.
9. **Revoking** (`pair revoke`) removes the peer from the authorised-peer list. It also removes any pin of the same fingerprint from the configuration's links and any waiting token for it. Otherwise the pin alone would still admit the peer. A running service applies this at its next start, until WP-4.4.

## Evidence

The tests of WP-4.1 (`cli.*` in `tests/service/test_cli.cpp`): every command of Part 2, 7.2 has at least one test, and each failure case checks its exit code.

## Alternatives considered

- **Leaving the commands of later packages out until then.** Not taken: a script or the configuration tool would see "unknown command" (code 2), which cannot be told apart from a typing error.
- **Positional arguments** (`spancom expose add LINK SERVER`). Not taken: named options stay readable in scripts, and new options can be added later without breaking old scripts.
- **Exporting the identity and peers with the configuration.** Not taken: it would copy the private key to another computer (SEC-010, Part 2, 5.9).

## Consequences

- WP-4.2 (configuration tool) shows the same commands as its "equivalent command".
- WP-4.4 removes the "applies at the next start" note for the changes it applies while running.
- WP-5.2 (installer) uses `config import` for unattended deployment (CFG-009).

## Owner

Told in `docs/PROGRESS.md`. Nothing to decide now. Say if the exit codes or option names should follow a convention used at your sites.
