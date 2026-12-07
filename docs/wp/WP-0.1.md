# WP-0.1 — Repository, CMake project, two builds, static run-time, static analysis

- **Phase:** 0 (set-up and trials). **Module:** none. **Requirement closed:** PLT-004.
- **Branch:** `wp/0.1-build`. **Model:** Opus (plan says Sonnet; Opus used in the continuous run).
- **Depends on:** nothing. **Next:** WP-0.2.

## Scope

1. One CMake project with presets for the two builds of Part 2, 6.3:
   - `legacy`: x86, platform tool-set v141 (MSVC 14.16), Windows 8.1 SDK or later, `_WIN32_WINNT` = 0x0600 (Server 2008 SP2), sub-system version 6.00;
   - `modern`: x64, current tool-set (v145, MSVC 14.52), `_WIN32_WINNT` = 0x0A00.
2. Static C and C++ run-time (`/MT`, `/MTd`) in every configuration.
3. Warnings as errors (`/W4 /WX`), C++14 (`/std:c++14`), `/permissive-`, `/utf-8`.
4. Static analysis on every build of the `*-analyze` presets (`/analyze` with warnings as errors).
5. A sanitiser preset for the modern build (`/fsanitize=address`), used by the nightly loop-back and protocol suites once they exist.
6. A minimal service executable skeleton that prints its name, version and build variant (no service logic yet; that is WP-2.11).
7. A small unit-test runner of our own (no third-party code), registered with CTest.
8. A check, run as a CTest test, that every shipped executable imports **no** C or C++ run-time DLL (`msvcp*`, `vcruntime*`, `ucrtbase*`, `api-ms-win-crt-*`, `msvcr*`, `concrt*`) and, for the legacy build, has sub-system version ≤ 6.00.
9. One command that builds and tests both variants from a clean checkout: `build.cmd`.
10. A continuous-integration workflow that runs the same command on GitHub-hosted Windows runners.
11. Executable names settled (ADR-0001 left them open).

## Acceptance (Part 3, 3.1)

- Both variants build from a clean machine with one command.
- The executables import no run-time library.

## Tests written first

| Test | What it proves | Fails before implementation because |
|---|---|---|
| `unit.version` | The version string has the form `major.minor.patch` and the variant name is `legacy` or `modern` matching the preset | No version module exists |
| `unit.runner_self` | The runner counts a failed check as a failure (the runner itself is trustworthy) | No runner exists |
| `pe.no_crt_imports` | Item 8 above, for every executable | No executable exists |
| `pe.subsystem_version` | Legacy executables declare sub-system 6.00 or lower; modern 6.00 or lower too (no reason to require newer) | No executable exists |

## Files allowed to change

`CMakeLists.txt`, `CMakePresets.json`, `cmake/**`, `src/service/**`, `src/core/version*`, `tests/unit/**`, `tests/tools/**`, `build.cmd`, `.github/workflows/**`, `.gitignore`, `docs/wp/WP-0.1.md`, `docs/adr/ADR-0002*`, `docs/adr/ADR-0003*`, `docs/PROGRESS.md`, `README.md`.

## Module sheet

Not applicable (no product module). The skeleton executable belongs to M-01 and is replaced in WP-2.11.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Verify the tool-chain on the build laptop; ADR-0002 with the versions.
3. Tests first: runner, `unit.version`, PE checks (they must fail: no target exists).
4. CMake project, presets, flags, skeleton executable; tests pass for both variants.
5. Static analysis and sanitiser presets clean.
6. `build.cmd` and CI workflow; executable names (ADR-0003).
7. Full run reported verbatim; merge; progress updated.
