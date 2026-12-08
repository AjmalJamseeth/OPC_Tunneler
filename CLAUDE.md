# CLAUDE.md — SpanCOM OPC Tunneler

Read this file first in every session, then `docs/PROGRESS.md` ("Current position").

Owner: Ajmal Jamseeth Rahim. Experienced SCADA engineer, not a software developer. He cannot review code himself, so explain decisions in plain language, report test results verbatim, and never leave `main` broken. He follows progress from the Claude mobile app, so `docs/PROGRESS.md` must always tell him where things stand.

## The specification is binding

The complete specification is in `docs/spec/`:

| File | Content |
|---|---|
| `Part1-Research-and-Benchmark.md` | Market research, feature matrix (F-xxx), gap analysis |
| `Part2-Specification.md` | Feature register, requirements (AREA-nnn), COM mapping, protocol AJTP, architecture, modules M-01..M-21, user interface |
| `Part3-Development-Plan.md` | Roadmap, backlog (work packages WP-x.y), test cases (TC-xxx, TB-xx), gates G-0..G-6, execution guide |

Do not change the specification silently. A deviation becomes a decision record in `docs/adr/` with the reason, and the owner is told. Items marked **[confirm]** in the specification are not facts until the work package named beside them confirms them.

## Technology (spec decisions D1–D9; do not change without asking the owner)

- **C++14 common subset**, one source tree. **Not C# / .NET**: the NEW_APP_BUILD project instructions about .NET 10 do **not** apply to this repository, because .NET cannot run on the legacy targets.
- Two builds from the same source with one CMake project and two presets:
  - **legacy**: x86, the VS 2017 generation toolset (v141, MSVC 14.16 is installed on the build laptop), for Server 2008 SP2 / 2008 R2 / 2012 / 2012 R2; XP SP3 / Server 2003 SP2 only if WP-0.2 succeeds;
  - **modern**: x64 with the current toolset (MSVC 14.52 installed), plus the optional 32-bit COM helper.
- Static C run-time. No .NET, no redistributables, no run-time installers (PLT-004).
- Own protocol AJTP inside TLS 1.2+ with a statically linked TLS library (chosen in WP-0.2). No vendor protocol is copied or imitated.
- Third-party code only under licences that allow closed-source commercial distribution with static linking; pinned sources and licence texts in `third_party/`.

## Coding rules (Part 3, 5.2)

- Warnings as errors. Static analysis on every build.
- No exceptions across COM boundaries. No raw owning pointers: COM smart pointers and standard smart pointers only.
- No lock held across a COM call or a network call.
- Every length and count from the network checked against a limit before allocating (NFR-004).
- Writes are never queued during a link break (D7, REL-004).
- Only Windows functions present on the oldest target; newer ones loaded at run time when present.
- M-06 (facade) and M-07 (connector) never call each other directly; they meet only through M-05.

## Order of work

- **Gate G-0 first:** WP-0.1, then WP-0.2, WP-0.5 and WP-0.6 must be decided before any other package starts. Follow the R1 sequence in Part 3, section 5.4.
- **Owner exception (ADR-0009, 8 Dec 2026):** Phase 1 (WP-1.1 to WP-1.9) may proceed before the legacy lab runs of WP-0.2 and WP-0.5. No Phase 2 package starts, and G-1 is not closed, until those lab runs pass.
- One work package per branch and pull request, using the protocol in Part 3, 5.3: brief in `docs/wp/WP-x.y.md` → tests first → implementation → full test run reported verbatim → lab run where COM or the installer is touched → merge → progress updated.
- A failing test is never edited to make it pass. Expected results from the OPC specifications are transcribed with a citation in `tests/citations/`, never written from memory, and no specification text is copied.

## Resume-safe working

Sessions can stop at any time.
- Split each work package into numbered sub-tasks.
- After each sub-task: run the checks for what changed, commit and push to the working branch, tick it in "Current position" in `docs/PROGRESS.md` in the same commit.
- Never keep more than one sub-task uncommitted.
- On resume: read this file and "Current position", check out the named branch, pull, continue with the first unticked sub-task.

## What must wait for the owner

Changing the technology above; costs, licences, code signing, publishing or anything that leaves the repository; legacy-system lab runs he has to perform; anything that weakens the security or safety rules (SEC-xxx, REL-004, NFR-007). For anything else, take the recommended reversible option, record it as *provisional* in `docs/adr/`, and continue.

## Content rule

No file, comment, string, test fixture or document in this repository may refer to the owner's employer or its contractors by name. Use neutral words such as "site" or "plant".

## Build laptop

- Repository: `D:\Dev\OPC_Tunneler`, GitHub `AjmalJamseeth/OPC_Tunneler` (private).
- Tools found: Visual Studio 2026 Build Tools (MSVC 14.52 and 14.16, CMake, vcpkg), Windows SDK 10 / 8.1 / 8.0, Git. Verify versions in WP-0.1 and record them in `docs/adr/`.

## Continuous run

When the owner starts a session with "start" or "continue", keep working without waiting for him:
1. Finish the current sub-task, commit, push, update "Current position", then go straight on to the next sub-task and the next work package in the sequence of Part 3, 5.4.
2. Do not stop to ask for confirmation between sub-tasks or work packages, and do not stop to summarise.
3. When a step needs the owner (a lab run on a legacy system, a licence or cost decision, a test-lab machine he must provide, anything in "What must wait for the owner"), write it under "Owner actions open" in `docs/PROGRESS.md` with exactly what he must do, then continue with the next step that does not depend on it.
4. Stop only when every remaining step is blocked on the owner, or when a gate (G-0 to G-6) cannot be passed without him. Before stopping, make sure `docs/PROGRESS.md` states plainly: what was finished, what is blocked and why, and the exact next action.
5. If the session is cut off, the next session resumes from "Current position" (see Resume-safe working).
