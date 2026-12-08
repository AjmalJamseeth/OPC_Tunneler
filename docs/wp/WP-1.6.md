# WP-1.6 — Pairing: pairing file, one-time token, authorised-peer list, revoke

- **Phase:** 1. **Module:** M-09 (Part 2, 6.5). **Requirements closed:** SEC-002, SEC-003. Groundwork for CFG-004 (the wizard in Phase 4 drives these functions) and SEC-008 (the refused-peer event goes to the audit log, WP-3.2).
- **Branch:** `wp/1.6-pairing`. **Model:** Opus. **Depends on:** WP-1.5.

## Scope

Built (Part 2, SEC-002, SEC-003, 5.5 step 2, 5.9 "Pairing"):

1. **Pairing file** (`src/security/pairing.h`). This is a small JSON document written by the exporting node. It contains:
   - the format version and the exporter's node name;
   - the suggested link name;
   - the address and port at which the exporter can be reached;
   - the exporter's certificate fingerprint;
   - a one-time enrolment token (256 random bits);
   - the expiry time (default 24 hours).
   Reading checks every field and refuses an expired file, saying when it expired. The file holds a secret until it has been used or has expired, and the manual says so.
2. **Enrolments:**
   - the exporting node keeps only the SHA-256 of each token, its link, its expiry and whether it has been used, in a protected secret file (SEC-010);
   - a token works once and only before it expires;
   - checking a token compares in constant time.
3. **Authorised-peer list:** fingerprint, name, link and time added, kept in a protected secret file. The data-protection service also detects tampering. Peers can be added, listed and revoked.
4. **Enrolment on the link** (M-05; Part 2, 5.5 step 2).
   - A listening link accepts an unknown certificate in TLS only while an enrolment is open for that link. Such a connection must send ENROL with the token before anything else.
   - If the token is valid, the exporter adds the importer's fingerprint to its list, voids the token and answers ENROL_ACK. The HELLO exchange follows.
   - The importing (dialing) node pins the exporter's fingerprint from the file and sends ENROL first. After ENROL_ACK it adds the exporter to its own list and forgets the token.
   - An invalid, used or expired token is answered with ERROR `enrol.invalid`, `enrol.used` or `enrol.expired`, and both sides report the reason.
   - In normal operation each side accepts only peers in its list (or the configured `peer_fingerprint`).
5. **Unknown peer** (TC-206): a certificate that is not in the list, arriving with no enrolment open, is refused during the TLS handshake. The node reports a "peer refused" event with the fingerprint, which the audit log of WP-3.2 records.
6. **Revoke:** removing a peer closes a link that is up with it, and later attempts are refused.

Not built here:

- the command line and the wizard (`pair export|import|list|revoke`, Phase 4);
- the audit file itself (WP-3.2);
- several links on one listening port (still one link per port, as in WP-1.5).

## Acceptance (Part 3, 3.2)

TC-203 to TC-206.

| Test case | How it is proven |
|---|---|
| TC-203 Pairing | Node A exports, node B imports and connects. Both links come up. A's list holds B's fingerprint and B's list holds A's, both persisted. The token is void: a second ENROL with it is refused |
| TC-204 Token reuse | A third node C imports the same file after B has used it. C is refused, by `enrol.used` when A has another enrolment open and in TLS when it has none, and never appears in A's list |
| TC-205 Token expiry | Importing an expired file is refused locally, with the expiry time in the reason. A token that expires at the exporter before it is used is refused with `enrol.expired`, which the importer reports |
| TC-206 Unknown peer | A node with a valid certificate that is not in A's list, and no enrolment open, is refused in the TLS handshake. Exactly one "peer refused" event with its fingerprint is reported |

## Module sheet (M-09, pairing part)

| Field | Content |
|---|---|
| Inputs | Export request (link, address, port, validity); a pairing file to import; a token in ENROL; revoke requests |
| Processing | Token generation (crypto random) → hash → protected store; file written. Import: parse, check, pin. Enrolment: hash compare, expiry, single use, list update |
| Outputs | The pairing file; the updated lists; events (peer enrolled, peer refused, peer revoked) |
| Error conditions | Damaged or foreign pairing file; expired file; token unknown, used or expired; store files damaged or not readable; unknown certificate |
| Handling | Named reasons (`enrol.*`, `pairing.*`); stores left unchanged on failure. A damaged list is reported and refuses everyone, rather than accepting anyone |
| Limits | Pairing file 16 KiB; 1 000 authorised peers; 100 open enrolments; token exactly 32 bytes |
| Threads and locks | The lists are guarded by one mutex. The link calls them during the handshake with no other lock held |
| Tests | Below |

## Expected results with citations

No OPC behaviour. The rules are SEC-002, SEC-003 and Part 2, 5.5 and 5.9.

## Tests written first

| Test | Proves |
|---|---|
| `security.pairing_file_round_trip` | Write and read back; every field checked; damaged and foreign files refused with reasons |
| `security.pairing_file_expired` | TC-205, local half |
| `security.enrolment_once_and_expiry` | A token works once; expires; unknown tokens refused; only the hash is stored |
| `security.authorised_peers_store` | Add, list, revoke, persist, reload; a damaged file is refused |
| `pairing.tc203_export_import_connect` | TC-203 |
| `pairing.tc204_token_reuse` | TC-204, both variants |
| `pairing.tc205_expired_at_exporter` | TC-205, exporter half |
| `pairing.tc206_unknown_peer` | TC-206 |
| `pairing.enrol_required_first` | An enrolling connection that sends HELLO before ENROL is refused (`enrol.required`) |
| `pairing.revoke_closes_and_refuses` | Revoke while up closes the link; reconnection is refused as an authentication failure |

## Files allowed to change

`src/security/**`, `src/link/**`, `src/codec/messages.*`, `tests/security/**`, `tests/pairing/**`, `tests/codec/test_messages.cpp`, `tests/CMakeLists.txt`, `docs/protocol/AJTP.md`, `docs/wp/WP-1.6.md`, `docs/PROGRESS.md`.

## What needs the owner

Nothing.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first, with stubs: they compile and fail.
3. Pairing file, enrolment store, authorised-peer list.
4. ENROL messages and enrolment on the link; revoke.
5. Protocol description; full run (`build.cmd full`) reported verbatim; merge; progress updated.

## Result (8 December 2026)

`build.cmd full`:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 161
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 161
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 161
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

Reasons the tests printed (modern build), one per case:

- TC-204, another enrolment open: `the peer reported: enrol.used: the enrolment token has already been used`
- TC-204, none open: `a TLS record failed authentication; right after connecting this usually means the peer refused this node's certificate (-0x7180)`
- TC-205, exporter half: `the peer reported: enrol.expired: the enrolment token has expired`
- TC-205, import half: `the pairing file expired at … UTC; ask the other node for a new one`
- `enrol.required`, on both sides
- Revoke: `exporter: peer revoked`

Decisions and corrections made while passing the tests:

1. **An expired, unused token keeps the enrolment "open" for 24 hours**, so that a late importer is told `enrol.expired` (TC-205) instead of being refused in TLS without a reason. The token itself is refused all the same. The store test written first was adjusted to this before it was ever run.
2. **A used token is now kept until it is purged.** Before, creating a new token threw used ones away, and a second use was reported as `enrol.invalid` instead of `enrol.used` (TC-204).
3. **With TLS 1.3 the client finishes its side of the handshake before the server checks its certificate**, so a refused client sees a fatal alert or an undecodable record (-0x7180) after the handshake. The TLS session now says that this usually means the peer refused the certificate.
4. A peer's ERROR text is no longer prefixed twice with the check name.
