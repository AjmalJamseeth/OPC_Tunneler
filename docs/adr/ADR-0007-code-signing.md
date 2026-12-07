# ADR-0007 — Code signing (PLT-008)

- **Date:** 7 December 2026. **Work package:** WP-0.2. **Status:** *provisional*; the purchase of a certificate is an owner decision (cost).

## What was tested

The trial programs in the lab kit are signed with a throw-away self-signed **test** certificate (RSA 2048, SHA-256 file digest, no time stamp) by `tests/lab/wp-0.2/sign-test.ps1`; the certificate and its private key are deleted from the store right after signing. The trial program's `verify-signature` mode asks Windows itself (`WinVerifyTrust`, no revocation check, no network) whether it can verify the signature.

On the build laptop (Windows 11): `SIGNED-UNTRUSTED-ROOT` (0x800B0109) for both programs — the signature and the file hash verified; only the test root is not trusted, as intended. An unsigned build reports `NOT-SIGNED` (test `tls.verify_signature_unsigned`).

The same check on each legacy system is part of the lab run. Older systems may need an update to check SHA-256 signatures; the report will show which.

## Decision (proposed)

- Release builds are signed with an RSA code-signing certificate using SHA-256, with an RFC 3161 time stamp (the time stamp needs a network call at signing time only, on the build laptop).
- Where a legacy system cannot verify SHA-256 signatures, the manual describes verification by the SHA-256 hash of each file, published with the release (Part 3, risk R-09).

## Owner

- Choose and buy a code-signing certificate before WP-5.2 (installer). Not needed earlier.
