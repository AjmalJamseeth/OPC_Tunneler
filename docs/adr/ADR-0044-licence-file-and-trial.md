# ADR-0044 — Licence file, signing key and trial session

- **Date:** 12 December 2026. **Work package:** WP-5.1. **Status:** *provisional* (points 2, 4, 6 and 7 are commercial choices for the owner).

## Context

Part 2: D8 "offline signed licence file per tunnel pair; trial is full-function and time-limited per session"; D9 a free DA-only tier by licence flag; LIC-001 (offline signed file naming licensee, feature set and the node or pair; no activation over the internet); LIC-002 (without a licence every feature of the tier for a limited session, default 2 hours, and it can be restarted); LIC-003 (flags gate DA, HDA, A&E, redundancy, one-way, UA). Part 2, 6.x: the order of checks ends with "licence flag"; configuration, identity and licence live in the data folder. Part 3: TC-601 (valid, altered, expired file: accepted; refused; refused with the reason), TC-602 (no licence: full function for the session time, then links close with a clear message). CLAUDE.md: the licence signing key must not be in the repository.

The specification does not fix the file format, the signature method, how a node or pair is named, what happens when a licence expires while running, or what a trial session ends.

## Decision

1. **The file** (`licence.lic` in the data folder, UTF-8 text, at most 16 KiB and 64 lines), readable by a person:
   ```
   SpanCOM OPC Tunneler licence
   format: 1
   id: L-2027-0001
   licensee: Example plant operator
   features: DA
   nodes: <fingerprint of node 1>, <fingerprint of node 2>
   issued: 2027-01-15
   expires: 2028-01-14            (or "never")
   signature: <128 hexadecimal digits>
   ```
   The signature covers every byte before the `signature:` line, with Windows line ends read as plain line ends (so a file passed through e-mail or Notepad still verifies). Every field is required once; unknown fields are allowed (they are signed) and ignored. The first line must be exactly the title.
2. **Node or pair:** a node is named by its certificate fingerprint (the one pairing already shows). The licence is valid on a node whose fingerprint it lists. A **link** is covered when the peer's fingerprint is listed too: one licence file per tunnel pair (D8), and a hub with several peers gets one file listing all of them. *Commercial choice for the owner.*
3. **Signature:** ECDSA on the P-256 curve with SHA-256, the same algorithm and library (Mbed TLS) the node identities already use; no new third-party code. The product contains only the **public** key, set at build time with the CMake setting `SPANCOM_LICENCE_PUBLIC_KEY`. A licence is never checked over the network.
4. **Keys:** the owner's private key never enters the repository or the build laptop's source tree. Until the owner provides his public key, builds trust a **test key** whose private half is in `tests/licence/test-signing-key.txt` (marked as a test key). A build with the test key says so in `spancom licence show`, the status file and the tool ("test licence key: not for release"), and a release configuration (`SPANCOM_RELEASE=ON`) refuses to build with it. The signing tool `spancom-licence-tool` (keygen, sign, check) is built with the tests and never installed. *Where the owner keeps his private key is his decision.*
5. **Flags (LIC-003):** `DA`, `HDA`, `AE`, `REDUNDANCY`, `ONE-WAY`, `UA`. Unknown names are ignored and shown, so an older product still accepts a newer licence. Only DA exists in Release 1: on the server side the connector refuses an OPEN with `TUNNEL_E_NOT_LICENSED` when DA is not licensed (checked last, after link, exposure, read-only and item rules, as Part 2 orders); on the client side the remotes are not offered to COM, with a note in the status.
6. **Trial session (LIC-002):** without a valid licence (missing, refused, expired, or for other nodes) the node runs with every feature from the service start for the trial time (2 hours). When it ends, every link that no licence covers is stopped; its status, the status item `LicenceState`, the log, the event log (as a service) and the audit log say: "The trial session ended after 2 h: this link is not covered by a licence. Load a licence (spancom licence load <file>) and restart the service, or restart the service for a new trial session." The service itself keeps running, so the tool, the command line and the status items still work. A covered link never stops. A shorter trial time can be set for tests and demonstrations (`console --trial-seconds N`, never longer than 2 hours). *The trial length and that a restart gives a new session are the specification's default (LIC-002); a different trial length is the owner's choice.*
7. **Expiry while running:** a licence is checked at service start and when `licence.lic` changes. One that expires while the service runs stays in force until the next start, so a plant link never stops at midnight on the expiry date; from 30 days before the expiry date the status and `licence show` warn. *Commercial choice for the owner.*
8. **Loading:** `spancom licence load <file>` checks the file against this node first and refuses a bad one with the reason (the installed licence is kept); a good one is copied to `licence.lic`, and the running service takes it up within a second (audit record "licence"). `spancom licence show` and the tool's Licence tab show licensee, id, features, nodes, expiry, the trial time left and the test-key warning.
9. **Support bundle (ADR-0040 point 6):** the licence holds no secret (the signature is public, and the private key never exists on a node). The bundle includes `licence.txt` (the `licence show` text); its test is extended to prove the test signing key's private half is not in the bundle.

## Evidence

Tests of WP-5.1: `licence.*` (format, signature, expiry, nodes, flags, trial), `connector.not_licensed_refused`, `service.tc601_licence_states`, `service.tc602_trial_ends_links`, `service.licence_covers_pair`, `cli.licence_show_and_load`, `cfgtool.licence_rows`, and the extended `support.bundle_has_no_secrets`. Results in `docs/wp/WP-5.1.md`.

## Alternatives considered

- **JSON licence with a signature field:** needs a byte-exact canonical form of JSON on both sides; the line format signs the bytes as they are.
- **Ed25519:** not offered by Mbed TLS 4.1; would need a second crypto library.
- **Node named by computer name or hardware id:** changes with a rename or a hardware swap and can be copied; the fingerprint is already what pairing trusts.
- **Stopping every link the moment a licence expires:** safer commercially, but stops a plant link without warning; rejected (point 7).
- **Ending the whole service at the end of the trial:** the status items and the tool would go too, and the client would see only "server unavailable"; stopping the links keeps the clear message visible.

## Consequences

- The owner must provide his public key before a release build; the release checklist (WP-5.7) checks that the build does not trust the test key.
- Licences are issued per pair from the fingerprints the customer reads with `spancom pair` or `licence show`.

## Owner

To decide (not urgent before the pilot): where the private signing key is kept (recommendation: generated with `spancom-licence-tool keygen` on a computer that is not on the network, kept on two encrypted USB sticks in different places; only the public key comes into the build); whether a licence covers a pair (point 2); the trial length (point 6); expiry while running (point 7).
