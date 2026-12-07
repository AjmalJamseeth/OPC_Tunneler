# WP-0.2 — Trial: legacy tool-chain and TLS library on the old and new systems

- **Phase:** 0. **Module:** M-03 (transport; trial code only). **Requirements:** PLT-001, PLT-008 (evidence for the decisions; closed when the lab runs are done).
- **Branch:** `wp/0.2-tls-trial`. **Model:** Opus. **Depends on:** WP-0.1.

## Purpose

Prove, before any product code depends on it, that

1. the legacy tool-chain (v141, static run-time, SDK 10.0.26100.0, `_WIN32_WINNT=0x0600`) produces executables that run on Server 2008 SP2, 2008 R2, 2012 and 2012 R2, and say whether XP SP3 / Server 2003 SP2 is reachable;
2. the TLS library chosen from Part 2, 6.2 (first choice Mbed TLS) builds with both tool-sets, links statically, and gives a TLS 1.2 connection with a forward-secret, authenticated-encryption suite and mutual certificate authentication between the oldest and the newest system;
3. code signatures can be verified on each legacy system (PLT-008), or what the fallback is.

## Acceptance (Part 3, 3.1)

A TLS 1.2 connection with a forward-secret authenticated suite between the oldest and the newest system; decision records for tool-chain, library and legacy minimum.

## What a session can do, and what needs the owner

| Part | Who |
|---|---|
| Pin and vendor the library, licence record | Session |
| Build the library and a trial program in both variants | Session |
| Loop-back and negative tests on the build laptop (Windows 11) | Session |
| Lab kit: scripts that run the trial on a target and write a report | Session |
| Running the kit on 2008 SP2, 2008 R2, 2012, 2012 R2 (and XP / 2003) | **Owner** (VR-4, VR-5) |
| Code-signing with a real certificate | **Owner** (cost); the session tests with a self-signed test certificate |
| Agreeing the legacy minimum | **Owner** (Part 3, roadmap phase A, Definition of Done) |

## Trial program `spancom-tlstrial.exe` (not shipped)

- `selftest` — server and client in one process over the loop-back address; mutual authentication; 1 MiB echoed and compared; prints protocol version, suite, handshake time. Exit 0 on success.
- `server --port N` and `client --host H --port N --expect FPR` — the same across two machines. Each side creates a fresh P-256 key and self-signed certificate at start (as the product will at installation) and prints its SHA-256 fingerprint; the client pins the server's fingerprint; the server requires a client certificate and prints its fingerprint.
- `info` — operating-system version, build variant, library version, random-number source check.

Cipher policy (Part 2, 5.9): TLS 1.2 minimum; ECDHE-ECDSA with AES-GCM or ChaCha20-Poly1305 only; no static RSA key exchange, no CBC, no renegotiation. TLS 1.3 is tried as well when both sides have it; whether to enable it in the product is recorded in the decision record.

## Tests written first

| Test | Proves |
|---|---|
| `tls.selftest` | Loop-back handshake with mutual authentication, a permitted suite, TLS 1.2 or later, 1 MiB echoed bit-exact |
| `tls.tls12_only` | Forcing TLS 1.2 on both sides works and reports TLS 1.2 with a permitted suite |
| `tls.refuses_tls11` | A client limited to TLS 1.1 fails the handshake |
| `tls.refuses_non_fs_suite` | A client offering only a non-forward-secret suite fails (forerunner of TC-202) |
| `tls.refuses_wrong_pin` | A client expecting another fingerprint aborts |
| `tls.refuses_no_client_cert` | A client without a certificate is refused by the server |
| `pe.*` for the trial program | No run-time DLL; sub-system 6.00 |

## Files allowed to change

`third_party/**`, `src/transport/tls_trial/**`, `cmake/**`, `CMakeLists.txt`, `src/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/tls/**`, `tests/lab/wp-0.2/**`, `docs/wp/WP-0.2.md`, `docs/adr/ADR-0005*`, `docs/adr/ADR-0006*`, `docs/adr/ADR-0007*`, `docs/PROGRESS.md`, `build.cmd`.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Vendor Mbed TLS (pinned release, checksum, licence) and the third-party register.
3. Build the library in both variants with the product's cipher policy in its configuration.
4. Tests first for the trial program (they fail: no program).
5. Trial program; tests pass in both variants.
6. Lab kit for the target systems; code-signing test script with a self-signed test certificate.
7. Decision records (TLS library, legacy tool-chain and minimum, signing), each *provisional* until the lab results arrive; owner actions written; merge.

## Status (7 December 2026)

Sub-tasks 1–7 done. Open: the lab run on the legacy systems and the owner's agreement to the legacy minimum. When the reports arrive: read them, complete ADR-0005 to ADR-0007 (change *provisional* to *accepted* or record the failure), tick WP-0.2 in `docs/PROGRESS.md`.
