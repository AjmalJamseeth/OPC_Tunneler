# WP-0.6 — Licence note: OPC Foundation components and third-party register

- **Date:** 7 December 2026. **Status:** **owner decided on 8 December 2026: require the components, do not carry them** (ADR-0009). Before any build ships, the owner still checks the Core Components package licence and contents (VR-2).
- Pages read on 7 December 2026, without login: the OPC Foundation "Classic Core Components" page (`https://opcfoundation.org/developer-tools/samples-and-tools-classic/core-components`) and the "OPC Foundation REDISTRIBUTABLES Agreement of Use", version 1.3 of 6 February 2017 (`https://opcfoundation.org/license/redistributables/1.3/`). This note paraphrases them; it is not legal advice and does not replace reading the texts.

## What the product needs from the OPC Foundation

| Need | Why | Where it comes from |
|---|---|---|
| **Proxy/stub components** for the OPC interfaces (the DLLs that marshal OPC DA calls between processes) | The facade and the connector talk to OPC clients and servers through local COM across process boundaries; Windows needs these to marshal the OPC interfaces (ADR-0008) | "OPC Core Components Redistributable" (current package 3.1.4.132, posted 6 July 2026) |
| **Interface definitions** (interface and category identifiers, method signatures; normally the OPC IDL / header files) | To compile the facade (WP-2.2) and the connector (WP-2.1) | OPC Foundation IDL files, or own declarations written from the specification |

## Findings

1. **The Core Components page now says the package "is now covered by the OPC MIT license"** and shows an MIT notice (copyright 2008–2026, OPC Federation AISBL). MIT allows closed-source commercial use and redistribution with the copyright and licence notice kept.
2. **The Redistributables Agreement v1.3 is still published** and is not stated to be withdrawn. Read alone, it allows any licensee (no membership condition appears) to install and redistribute the files as part of their own programs, on conditions: the program must add significant primary functionality; end users must be bound by terms at least as protective; own copyright notice shown; **indemnity** of the OPC Foundation; no change to notices; **no use of OPC Foundation trademarks in program names** or in a way suggesting endorsement; no "Excluded License" (copyleft); and no component that directly links or loads the files "without accepting the corresponding source license" (the term is not defined).
3. **Which text governs is not stated.** Neither page says whether the MIT licence replaces the v1.3 agreement for this package. This is the open question.
4. **Download:** marked "Access: Registered User"; a fetch without login was refused. Registration (not necessarily membership) appears to be needed.
5. **Status of the package:** described as legacy, unmaintained, end-of-life, with no further fixes.
6. **Interface definitions (IDL/headers):** neither page mentions them. The page links a GitHub repository with the code used to build the installers (`OPCF-Members/OPC-Classic-CoreComponents`); its contents and access were not checked (the organisation name suggests members-only access).

## Recommendation (provisional, reversible)

1. **Do not carry the proxy/stub components in the installer for R1; require them on the computer.** Nearly every computer running an OPC client or server already has them. The pre-flight check (CFG-006, WP-4.3) reports when they are missing and names the package. This avoids the indemnity and end-user-terms conditions of v1.3 if that agreement still governs. Reverse later if the MIT licence is confirmed to apply: then carrying them costs only a notice in the licence file.
2. **Interface definitions:** if the owner can obtain the OPC Foundation's IDL/header files under the MIT licence (registered account; confirm the licence in the files themselves), use them with their notice in `third_party/`. Otherwise write own declarations from the specification documents (identifiers are facts; no specification text copied), as Part 2, 5.2 already foresees. Decided before WP-2.1.
3. **Name:** "OPC" stays descriptive only (Part 2, 9) — the v1.3 agreement forbids OPC Foundation trademarks in program names. "SpanCOM OPC Tunneler" contains "OPC"; whether this is descriptive use acceptable to the Foundation belongs to the trademark check of VR-10.

## Third-party register

Kept in `third_party/README.md`. Current content: Mbed TLS 4.1.2 with TF-PSA-Crypto, Apache-2.0 option (ADR-0005). Apache-2.0 obligations for a binary distribution: ship the licence text; keep NOTICE content (none in 4.1.2); state changes (none: the sources are unmodified). The trial programs and the lab kit already carry `LICENSE-MbedTLS.txt`.

No component under a copyleft licence is used.

## Owner actions

- Log in (or create a free account) at opcfoundation.org, open the Classic Core Components page, and check: does the downloaded package (and the GitHub repository, if you can open it) carry the MIT licence, and does it contain the IDL/header files? Tell the next session what you find.
- Decide: (a) require the components on the computer (recommended for now), or (b) carry them in the installer.
- Confirm the Apache-2.0 option for Mbed TLS (ADR-0005).
- Before sale: legal review of these terms and of the product name (VR-10).
