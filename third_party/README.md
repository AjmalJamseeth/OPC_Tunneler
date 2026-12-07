# Third-party components

Register of every third-party component in this repository (CLAUDE.md: pinned sources and licence texts; Part 2, 6.2). Nothing is fetched at build time.

| Component | Version | Source | SHA-256 of the archive | Licence used | Status |
|---|---|---|---|---|---|
| Mbed TLS with TF-PSA-Crypto | 4.1.2 (4.1 long-term-support branch), released 16 Nov 2026 | `https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-4.1.2/mbedtls-4.1.2.tar.bz2` | `392215e5e4846df04e2f4c4516079303bd73edde837d8f3e68fb4d4d7ddf0126` (equals the digest GitHub publishes for the asset) | Apache-2.0 (both parts are dual Apache-2.0 OR GPL-2.0-or-later; the Apache-2.0 option is taken) | Trial (WP-0.2); owner confirmation of the licence in WP-0.6 |

## Mbed TLS — what was kept

From the release archive, only: `include/`, `library/`, `LICENSE`, `README.md`, `SECURITY.md`, `BRANCHES.md`; and from `tf-psa-crypto/`: `include/`, `core/`, `dispatch/`, `extras/`, `platform/`, `utilities/`, `drivers/builtin/`, `LICENSE`, `README.md`. The upstream build files (`CMakeLists.txt`, `Makefile`, `*.make`, `*.cmake`; 10 files) were removed: the project builds the library with its own CMake target in `cmake/SpanComMbedTls.cmake`. Tests, programs, documentation, scripts, the `framework/` folder and the optional drivers Everest and p256-m were left out. The release archive already contains the generated source files, so no generator script (Python, Perl) is needed.

No file under `third_party/mbedtls/` is edited. Product settings are in the configuration header `src/transport/tls_config/spancom_mbedtls_config.h`, selected with `MBEDTLS_CONFIG_FILE`.

Obligations of Apache-2.0 for a binary distribution (to be confirmed in WP-0.6): ship a copy of the licence text with the product and keep any NOTICE file content (the 4.1.2 archive has none).

Why 4.1 and not 3.6: according to `BRANCHES.md` in the release, 3.6 LTS is supported until March 2027, and 4.1 (the first 4.x LTS, March 2026) has the three-year LTS lifetime. 3.6.8 was downloaded first and checked (archive SHA-256 `bc54b818…595b`) but not kept. The 4.x README names the Visual Studio 2017 compiler (our legacy tool-set) among those it is actively tested with.
