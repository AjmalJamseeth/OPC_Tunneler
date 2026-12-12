# WP-4.8 — Support bundle with secrets removed

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-11 (diagnostics). **Requirement:** DGN-005; Part 2, 7.2 (`support bundle`).
- **Branch:** `wp/4.8-support-bundle`. **Depends on:** WP-4.6.
- **Acceptance (Part 3, 3.5):** the bundle contains no key, token or licence secret (scanned by a test).

## What changes, in plain words

`spancom support bundle [--file <zip>]` (and a button on the tool's Diagnostics tab) writes one ZIP file to send to support. Without `--file` it goes to `data\support\spancom-support-<node>-<date>-<time>.zip`; the command prints the path.

**In the bundle:**
- `about.txt`: program build, computer name, Windows name, version, build, service pack and update revision, the time, the service's state; the pre-flight check and the DCOM check as text; the names and sizes of the files left out (below);
- `config.json` (the configuration; it holds no secret, see below);
- `status.json`, `registered.txt`;
- `logs\spancom.log` and its old files, `logs\trace.log`, `audit.log`.

**Never in the bundle:**
- the `identity` folder: the node's private key, the authorised-peer list, the pairing tokens (open and imported). Their names are listed in `about.txt` as "present, not included";
- crash dumps (`data\dumps`): a dump is a copy of the program's memory and can hold the node's key. Their names and sizes are listed; support asks for one separately if needed;
- the store-and-forward buffer files (process values, not diagnostics).

**Secrets removed from what is included:** every run of 64 hexadecimal digits (the form of a pairing token) is replaced with `<removed>`, except the certificate fingerprints the bundle may name: this node's and the configured peers'. These are public and support needs them. So a token that ended up in a log by accident is still not sent.

The ZIP is written by the program itself (stored, not compressed), so no library is needed on old systems.

Decision: ADR-0040 (*provisional*).

## Tests (written first)

- `support.zip_round_trip`: the ZIP writer's output read back by a separate reader in the test (headers, CRC-32, names, contents), and by Windows' own reader (`tar.exe`, part of Windows 10 and 11, on the build laptop).
- `support.redaction`: a 64-digit token in a log line is replaced; this node's and a configured peer's fingerprints stay; shorter and longer hexadecimal runs stay.
- `support.bundle_has_no_secrets` (acceptance): a data folder with an identity, an open pairing token (a pairing file exported), a configured peer, a crash dump, and the token written into the log by hand. The bundle contains `about.txt`, `config.json`, the logs; and nowhere, in any entry: the token, the private key file's bytes, the key itself (as loaded), the dump, or any file from `identity`.
- `cli.support_bundle`: the command writes the file at `--file` and prints its path; without `--file`, under `data\support`.

## Sub-tasks

1. Brief, ADR-0040, progress.
2. Tests with empty functions (they fail).
3. ZIP writer and redaction.
4. The bundle; `support bundle`; the tool's button.
5. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `support.*` and `cli.support_bundle` 4 of 4 fail. `cli.later_packages_answer_code_3` no longer lists `support bundle`.
- **Correction of a new test before it ever passed:** `support.zip_round_trip` first used PowerShell's `Expand-Archive` as the outside reader. Started from a PowerShell 7 session, Windows PowerShell 5.1 loads PowerShell 7's Archive module and fails inside it (`Cannot find an overload for "ExtractToDirectory"`), whatever the file. The outside reader is now Windows' `tar.exe`. Expected results unchanged.
- **Sub-tasks 3 and 4, ZIP writer, redaction, bundle, command and tool button** (committed together): support, command-line and tool tests `100% tests passed, 0 tests failed out of 25`. Acceptance output:
  ```
  entry about.txt (3444 bytes)
  entry config.json (654 bytes)
  entry logs/spancom.log (181 bytes)
  pairing token: not in the bundle
  key file bytes: not in the bundle
  private key bytes: not in the bundle
  crash dump: not in the bundle
  ```
- **Sub-task 5, full run** (`build.cmd full`):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 359
  modern:        100% tests passed, 0 tests failed out of 359
  modern-asan:   100% tests passed, 0 tests failed out of 359
  ALL STEPS PASSED (full)
  ```

## Result

Done. DGN-005 holds; the acceptance (no key, token or licence secret, scanned by a test) passes. The licence package (WP-5.1) must extend the scan with its secret (ADR-0040 point 6). Decision ADR-0040 (*provisional*).
