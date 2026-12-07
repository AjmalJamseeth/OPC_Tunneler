# ADR-0004 — One build command and continuous integration

- **Date:** 7 December 2026. **Work package:** WP-0.1. **Status:** *provisional*.

## Decision

1. `build.cmd` at the repository root configures, builds and tests the legacy and modern builds, then builds both with static analysis. `build.cmd full` adds the AddressSanitizer build. It finds the CMake bundled with Visual Studio by itself, so no developer prompt is needed.
2. The GitHub workflow `.github/workflows/build.yml` runs `build.cmd ci` on a GitHub-hosted `windows-2022` runner on pushes to `main`, on pull requests and on demand, but **not** on every branch push.
3. The CI presets (`ci-*`) use the Visual Studio 2022 generator with tool-sets v141 (legacy) and v143 (modern), because the hosted runner image carries Visual Studio 2022, not the 2026 Build Tools of the build laptop. The legacy build uses the same v141 tool-set in both places. The modern build differs in tool-set version only (v143 in CI, v145 on the laptop); releases are built on the laptop with v145.

## Reason

- One command for a clean machine is the WP-0.1 acceptance criterion.
- Windows minutes count double against the free Actions allowance of a private repository. Building on every branch push (one push per sub-task) would use it up; one run per pull request and per merge does not. With GitHub's default spending limit of zero for Actions, nothing is charged; runs stop when the allowance is used.

## Open

- Whether the hosted runner image really carries the v141 tool-set is confirmed by the first CI run. If it does not, the workflow installs the component, or the legacy CI job is dropped and the laptop stays the reference (owner informed).
- The session that wrote this could not read CI results (the GitHub command-line tool is not logged in on the build laptop). See "Owner actions open".
