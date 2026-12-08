# WP-1.3 — TLS on the transport, cipher policy, node identity, secrets at rest

- **Phase:** 1. **Modules:** M-03 (transport) and M-09 (security), Part 2, 6.5. **Requirements closed:** SEC-001, SEC-010. Groundwork for SEC-002 (pinning is enforced here; the authorised-peer list and pairing follow in WP-1.6).
- **Branch:** `wp/1.3-tls`. **Model:** Opus. **Depends on:** WP-0.2 (library choice, ADR-0005), WP-1.2.

## Scope

Built:

1. **Crypto start-up** (`src/security/crypto.h`):
   - one object per program starts the library thread-safely (ADR-0005 addendum) and initialises the PSA crypto layer;
   - SHA-256 fingerprint helper.
2. **Secrets at rest** (`src/security/secret_store.h`, SEC-010).
   - A secret is encrypted with the Windows data-protection service under the machine scope, plus a product-specific extra value. A copy of the file is then useless on another computer.
   - The file is written atomically, with a protected access list: SYSTEM and Administrators have full control, plus read access for one named account (the service account). Nothing is inherited, and there is no access for Users, Authenticated Users or Everyone.
3. **Node identity** (`src/security/identity.h`, Part 2, 5.9).
   - A P-256 key pair and a self-signed certificate are created once, at installation; the installer calls this in WP-5.2.
   - The private key is stored as a protected secret (`node.key`). The certificate is stored in the clear (`node.crt`).
   - Loading checks that the key belongs to the certificate.
   - The fingerprint is the SHA-256 of the certificate.
4. **TLS session** (`src/transport/tls.h`, SEC-001), on top of a WP-1.2 connection. It handles the handshake as client or server, encryption and decryption, an orderly close (close-notify), and back-pressure when the connection's send queue is full. The policy (Part 2, 5.9) is fixed in code:
   - TLS 1.2 and 1.3 only;
   - TLS 1.2 suites: ECDHE-ECDSA with AES-GCM or ChaCha20-Poly1305;
   - TLS 1.3 suites: the three AEAD suites, with ephemeral key exchange only;
   - no renegotiation (compiled out), no client session tickets.
   Both sides must present a certificate. The peer's certificate is accepted only if a check function supplied by the caller approves its fingerprint. Today that is the configured `peer_fingerprint`; in WP-1.6 it becomes the authorised-peer list or a valid enrolment token. After the handshake the negotiated version and suite are checked again against the policy, as a defence in depth.
5. **Configuration:** a key that tries to switch encryption off (for example `"encryption": false` or `"tls": false`) is refused with "encryption cannot be switched off (SEC-001)". It is not reported as a merely unknown key.

Not built here:

- the handshake time-out (it needs the timers of the link state machine, WP-1.5, which will abort a connection that does not complete the handshake);
- the authorised-peer list, pairing and enrolment token (WP-1.6);
- trimming unused algorithms out of the library build. The policy is enforced at run time and proven by TC-202; trimming only makes the program smaller, and is recorded as a later task for WP-5.1 (hardening).

## Acceptance (Part 3, 3.2)

TC-201, TC-202, TC-207.

| Test case | How it is proven here |
|---|---|
| TC-201 No plaintext | (a) A configuration with `"encryption": false`, `"tls": false` or `"plaintext": true` on a link is refused with the SEC-001 reason. (b) A peer that connects and speaks plain text to a TLS server is disconnected, and no data reaches the layer above |
| TC-202 Cipher policy | Hand-made ClientHellos offering only TLS 1.1, only static-RSA key exchange, or only CBC suites are refused by the product's TLS server, for the specific reason |
| TC-207 Secrets at rest | The node key file cannot be opened for reading by a standard user (a non-elevated process whose account is not the named reader gets "access denied"). Its access list contains SYSTEM, Administrators and the named reader only, and is protected from inheritance. The file content is not the key: it is encrypted, and decrypting a modified file fails |

## Module sheet

| Field | M-09 secrets and identity | M-03 TLS session |
|---|---|---|
| Inputs | Secret bytes; folder; reader account | A started connection (WP-1.2); the node identity; a peer check; plaintext to send |
| Processing | Data protection (machine scope, extra value) → file with protected access list → atomic rename. Key generation (PSA), self-signed certificate | Handshake driven by received bytes; records decrypted as they arrive; plaintext encrypted and handed to the connection in order |
| Outputs | Protected files; the loaded identity and its fingerprint | Established event (version, suite, peer fingerprint); plaintext in order; closed event with the reason |
| Error conditions | No access; file missing; file damaged or copied from another computer; key does not match the certificate | Peer speaks plain text or an old version; no shared suite; certificate missing or not approved; malformed record; send queue full |
| Handling | Error with the file name and the Windows reason; the service does not start without its identity | The connection is closed with a reason that names the failure; nothing reaches the layer above before the handshake and the peer check succeed. A full send queue refuses the plaintext before encrypting it (too_large) |
| Limits | Secret file at most 64 KiB | Received bytes not yet processed: 256 KiB. Plaintext per send: 1 MiB (the frame limit of WP-1.4) |
| Threads and locks | No shared state | One mutex per session guards the TLS state. It is held while handing ciphertext to `Connection::send`, which only queues bytes and never waits; this keeps records in order. Callbacks run with no lock held |
| Tests | Below | Below |

## Expected results with citations

No OPC behaviour. The TLS version and suite rules are the product's policy (Part 2, 5.9). The hand-made ClientHellos follow RFC 5246 (TLS 1.2), section 7.4.1.2, and are reused from the WP-0.2 trial.

## Tests written first

| Test | Proves |
|---|---|
| `core.config_tc201_no_plaintext_option` | TC-201 (a) |
| `security.secret_round_trip` / `secret_tamper_detected` / `secret_not_plaintext` | Data protection works and detects changes |
| `security.tc207_key_file_denied_to_standard_user` | TC-207: access denied; when the test runs elevated it says so and checks the access list only |
| `security.key_file_access_list` | Protected access list: SYSTEM, Administrators, named reader; nothing else |
| `security.identity_create_save_load` | Fingerprint stable across save and load; key matches certificate; a mismatched key is refused |
| `tls.handshake_echo_tls12` / `_tls13` | Mutual authentication with pins; 8 MiB echoed bit-exact; negotiated version and suite inside the policy |
| `tls.tc201_plain_tcp_peer_disconnected` | TC-201 (b) |
| `tls.tc202_refuses_tls11` / `_rsa_kx` / `_cbc` | TC-202 |
| `tls.pin_mismatch_refused` / `client_without_certificate_refused` | The peer check and the certificate requirement |
| `tls.parallel_sessions` | 16 sessions at once (the library is thread-safe) |
| `tls.send_back_pressure` | A full queue gives too_large, and nothing is lost or reordered |
| `tls.close_notify` | An orderly close reaches the peer as "closed", not as an error |

## Files allowed to change

`src/security/**`, `src/transport/tls.*`, `src/transport/CMakeLists.txt`, `src/transport/tls_config/**`, `src/core/config.*`, `src/CMakeLists.txt`, `tests/unit/**`, `tests/security/**`, `tests/transport/**`, `tests/CMakeLists.txt`, `cmake/SpanComMbedTls.cmake`, `docs/wp/WP-1.3.md`, `docs/PROGRESS.md`.

## What needs the owner

Nothing for this package. The access-list test runs as the logged-on user. If that user runs it from an elevated prompt, the "access denied" half cannot be shown, and the test says so. The lab run (Phase 2) repeats it as a standard user on the legacy systems.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first, with stubs: they compile and fail.
3. Crypto start-up, secret store, node identity.
4. TLS session.
5. Full run (`build.cmd full`) reported verbatim; merge; progress updated.
