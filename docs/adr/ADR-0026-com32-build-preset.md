# ADR-0026 — A third build preset for the modern build's 32-bit parts

- **Date:** 10 December 2026. **Work package:** WP-2.10. **Status:** *provisional*.

## Context

Decision D2 gives the modern build "an optional 32-bit COM helper". A CMake build tree with the Visual Studio generator builds for one processor architecture only. The modern build is x64, and the helper, together with the 32-bit test server DLL that tests it, must be x86.

## Decision

- A new preset, `modern-com32`: x86, the same current toolset as `modern` (v145, MSVC 14.52), variant `com32`. It builds only the helper (`spancom-com32.exe`) and the 32-bit in-process test server, with the core code they need.
- `build.cmd` builds and tests `modern-com32` before `modern`. The modern tests find the helper and the test DLL in that build tree. The CI script gets the same step with the CI toolset.
- The legacy build does not change: it is 32-bit already and needs no helper (TUN-007).
- The modern installer (WP-5.2) will carry the helper next to the service.

## Alternatives considered

- **The Windows COM surrogate (`dllhost.exe`)**, by writing a `DllSurrogate` entry into the real server's AppID. That would change a vendor's registration on a plant computer, which the tunnel never does.
- **The legacy build's x86 output as the helper.** That mixes the two tool-chains in one package, and the legacy toolset is the old one; the modern package should not carry it.
- **A second CMake project built from the first with ExternalProject.** This hides the step inside the modern build and makes errors harder to read. One preset per architecture is plainer.

## Owner

For information. No cost, no licence, nothing visible changes for the operator.
