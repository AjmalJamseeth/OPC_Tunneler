# ADR-0002 — Tool-chain on the build laptop

- **Date:** 7 December 2026. **Work package:** WP-0.1. **Status:** accepted for WP-0.1; the legacy part is *provisional* until the WP-0.2 trial confirms that the output runs on every legacy target.

## Versions found and verified

| Tool | Version | Where |
|---|---|---|
| Visual Studio Build Tools 2026 | 18.12.12412.261 | `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` |
| MSVC, legacy tool-set v141 | 14.16.27023 (compiler 19.16.27054, x86) | same |
| MSVC, modern tool-set v145 | 14.52.37025 (compiler 19.52.37029, x64 and x86) | same |
| CMake (bundled with the Build Tools) | 4.3.1-msvc1 | `…\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin` |
| Ninja (bundled) | 1.13.2 | `…\CMake\Ninja` (not used by the presets) |
| Windows SDK 10 | 10.0.26100.0 (complete: shared, um, ucrt, winrt) | `C:\Program Files (x86)\Windows Kits\10` |
| Windows SDK 8.1 | Partial: 34 headers in `um` only, no `shared` folder | Not usable on its own |
| Windows SDK 8.0 | Present | Not used |
| Windows SDK 7.0A | `Bin` only | Not usable |
| Git | 2.56.1.windows.2 | |
| AddressSanitizer libraries | Present for v145 x64 | Used by the `modern-asan` preset |

Visual Studio Community 2026 is also installed but has no C++ tool-set; it is not used.

## Decisions

1. **Generator:** the CMake "Visual Studio 18 2026" generator with an explicit platform tool-set (`-T v141` for legacy, `-T v145` for modern) and platform (`-A Win32`, `-A x64`). Reason: it needs no developer command prompt, so one plain command builds both variants; MSBuild selects the tool-set.
2. **Windows SDK for both builds:** 10.0.26100.0, with `_WIN32_WINNT=0x0600` and `WINVER=0x0600` in the legacy build so that the headers hide functions newer than Windows Vista / Server 2008. Sub-system version 6.00 for the legacy executables.
3. **Windows XP / Server 2003:** the XP-compatible tool-set (`v141_xp`) needs the Windows 7.1A SDK, which is **not installed**. The XP stretch target therefore cannot be built yet. Whether to add it is decided in WP-0.2 (see the open question there).

## Open, to be confirmed in WP-0.2

- The static Universal C run-time from SDK 10.0.26100.0 must run on Server 2008 SP2. This is checked by running the trial program on that system (lab run), and on the build laptop by listing every imported Windows function of the legacy executables for comparison with the oldest target.
