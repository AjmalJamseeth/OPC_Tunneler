# WP-4.1 — Command line

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-12. **Requirements:** CFG-003, CFG-009; Part 2, 7.2.
- **Branch:** `wp/4.1-command-line`. **Depends on:** WP-2.11.
- **Acceptance (Part 3, 3.5):**
  - every command of Part 2, 7.2 has a test;
  - a failure gives a non-zero exit code.

## What changes, in plain words

Everything the configuration tool will do (WP-4.2) can be done from a command prompt with `spancom`, so that it can be scripted and run on a server without a desktop. The commands:
- change the configuration file;
- pair two nodes;
- choose what is exposed and what appears locally;
- control the service;
- check the links.

The configuration can be exported to a file and imported on another computer (CFG-009). That is what the installer will use for unattended deployment (WP-5.2).

Decisions on syntax and exit codes: ADR-0033 (*provisional*).

## Commands

All commands accept `--data <folder>` (default: the service's data root, `%ProgramData%\SpanCOM OPC Tunneler`). Exit codes: 0 done, 1 failed, 2 wrong command line, 3 function comes with a later package (ADR-0033).

| Command | What it does |
|---|---|
| `service install [--account <a> [--password <p>]] [--name <s>]` | Installs the service (WP-2.11) |
| `service remove [--name <s>]` | Stops and removes it |
| `service start` / `service stop [--name <s>]` | Starts or stops it and waits up to 30 s |
| `service status [--name <s>]` | Prints the state; 0 when running |
| `config show` | Prints the active configuration, every field |
| `config validate [--file <f>]` | Checks `config.json` or the file; the line and reason on failure |
| `config export --file <f>` | Writes the configuration to the file |
| `config import --file <f>` | Checks the file and makes it the configuration (atomic; the old one is kept as `.bak`) |
| `config set <field> <value>` | `node.name`, `node.role`, `service.account`, `service.log_level` (the names in the file, Part 2, Appendix C), or `links.<name>.<field>` (also `reconnect.first_ms`, `reconnect.max_ms`; `allow` as a comma list) |
| `pair export --link <l> --address <a> --file <f> [--hours <n>]` | Pairing file for a listening link, with a new one-time token |
| `pair import --file <f> [--link <l>]` | Adds or updates the dial link and keeps the token for the first connection |
| `pair list` | Authorised peers, and tokens waiting to be used |
| `pair revoke --fingerprint <fp>` | Removes a peer |
| `expose list` | Exposures with their settings |
| `expose add --link <l> --server <progid> [--read-write] [--buffer-mb <n>]` | Adds an exposure (read-only unless `--read-write`) |
| `expose remove --link <l> --server <progid>` | Removes it |
| `expose rule --link <l> --server <progid> --kind browse\|read\|write (--add <p> \| --remove <p> \| --clear)` | Edits an item rule list |
| `remote list` / `remote add --link <l> --server <progid> [--progid <local>]` / `remote remove --link <l> --server <progid>` | Remote servers shown locally |
| `check link [--link <l>]` | Link states from the running service; 0 when all named links are up |
| `check preflight`, `check dcom` | Code 3: WP-4.3, WP-4.7 |
| `test servers` | The OPC DA servers installed here |
| `test browse\|read\|subscribe\|write` | Code 3: WP-4.9 |
| `log tail\|trace` | Code 3: WP-4.6 |
| `support bundle` | Code 3: WP-4.8 |
| `licence show\|load` | Code 3: WP-5.1 |
| `help [<group>]` | Usage |

The older words `install`, `uninstall`, `servers`, `console` and `version` remain.

## Gap closed on the way

The pairing library (WP-1.6) could send the importer's one-time token, but nothing passed it from a pairing file to the running link. `pair import` now keeps the token in `identity\pending.dat`, a protected secret file (SEC-010). The host gives it to the link and removes it once the exporter has accepted it (ADR-0033, point 6).

## Tests (`tests/service/test_cli.cpp`, written before the implementation)

- every group and sub-command, including the code-3 answers;
- wrong command lines (code 2);
- each failure case (code 1);
- `config import`: an invalid file leaves the configuration unchanged;
- `config export` then `config import`: the result is the same as the original;
- `config set`: a value out of range is refused with the range;
- end to end: two hosts, paired only with `pair export` and `pair import`, link up and each in the other's peer list; `pair revoke` then stops the next connection.

## Sub-tasks

1. Brief, ADR-0032, ADR-0033, progress.
2. Tests, with a command-line library that does nothing yet (the tests fail).
3. Command line: dispatcher, `config`, `expose`, `remote`, `service`, `check`, `test`, and the later-package commands.
4. Pairing commands and the pending-token file in the host.
5. Full run in all builds, results, merge.

## Result

**12 December 2026: acceptance met.** Every command of Part 2, 7.2 has a test (12 tests `cli.*`); every failure case checks its non-zero exit code. A new store test, `security.pending_tokens_store`, was added.

Full run, `build.cmd full`, on the build laptop:

```
===== modern-com32: configure, build, test
100% tests passed, 0 tests failed out of 7
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 312
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 312
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 312
===== legacy-analyze: static analysis build
===== modern-com32-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Before the implementation the new tests failed: `0% tests passed, 12 tests failed out of 12`.

**Test corrections (disclosed).** Three expectations in the new tests were my own mistakes, corrected in commit 1cffb5b:
- `config set` was written with invented field names (`node_name`, `role`, `log_level`). The command now uses the file's own names (`node.name`, `node.role`, `service.account`, `service.log_level`; Part 2, Appendix C), and the tests were changed to them.
- `config show` was checked for a key (`"node_name"`) that the file never had. The check now looks for `"name": "node-a"`.
- The out-of-range test replaced one character too many, which broke the JSON instead of putting a value out of range.

**Administrator check (owner, with the weekend service run).** `manual.cli_service_commands` installs, starts, queries, stops and removes a test service through `spancom service …`. It is added to `tests\serviceun-as-service.cmd`.

**What waits for later packages:**
- **Live apply (WP-4.4):** changes made while the service runs apply at its next start, and the command says so.
- **Code 3 commands:** they answer code 3 until their packages arrive.
