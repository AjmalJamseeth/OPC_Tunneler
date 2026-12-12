# ADR-0040 — Support bundle: what goes in, what never does

- **Date:** 12 December 2026. **Work package:** WP-4.8. **Status:** *provisional*.

## Context

DGN-005 (Part 2, 4.8): "A support bundle command collects configuration (secrets removed), logs, versions, operating-system and patch level." Part 3: the bundle contains no key, token or licence secret, scanned by a test. The node keeps its secrets in the `identity` folder (private key, peer list, open and imported pairing tokens), protected for the service account (WP-1.6).

## Decision

1. **One ZIP file**, written by the program (entries stored, CRC-32), so that nothing is needed on old systems; default `data\support\spancom-support-<node>-<yyyymmdd-hhmmss>.zip`, or `--file`.
2. **Included:** `about.txt` (build, Windows version, build, service pack and update revision, computer name, time, service state, pre-flight and DCOM checks as text, the list of files left out), `config.json`, `status.json`, `registered.txt`, the service log and its old files, the trace, the audit log.
3. **Never included, by design not by filtering:** the whole `identity` folder; crash dumps (a dump is a copy of the program's memory and can hold the key; listed by name and size); the store-and-forward buffer (process values).
4. **Redaction of what is included:** every run of exactly 64 hexadecimal digits is replaced with `<removed>`, except this node's fingerprint and the fingerprints configured for peers (public, needed by support). Pairing tokens have that form, so one that reached a log by mistake is not sent.
5. **The configuration holds no secret today** (the service account's password goes to Windows when the service is installed and is never stored by the program; WP-4.1). If a later package adds a secret to it, that package adds it to the redaction and to the acceptance test.
6. **Licence secret:** none exists before the licence package (WP-5.1); it must keep its secret out of the bundle and extend the acceptance test.

## Alternatives considered

- **Including dumps.** Not taken: they can hold the key. Support asks for one separately, knowing what it is.
- **A compression library.** Not needed: logs are at most 60 MiB and the bundle is sent rarely.

## Owner

For information. Say if your site's rules forbid sending the audit log (it names the accounts and values of writes), and it will be left out or made optional.
