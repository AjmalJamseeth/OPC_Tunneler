# CLAUDE.md — OPC Tunneler

Read this file first in every session. Owner: Ajmal Jamseeth Rahim (power electrical maintenance engineer). The owner is an experienced SCADA engineer but not a software developer: explain decisions in plain language, keep the repository easy to build, and never leave `main` broken.

## What this is
**OPC Tunneler**: a Windows service that carries classic OPC data between two computers without DCOM. One copy is installed beside the OPC server, one beside the OPC client program; the two copies talk over one encrypted network port. The role of each copy (server side or client side) is chosen in its settings.

It exists for legacy installations that cannot move away from classic OPC, so it must run on **Windows Server 2008 and Windows Server 2012** as well as on current Windows. It is also the bridge through which the owner's SCADA product (PowerStudio – NEXUS SCADA, repository `SCADA_APP`) reaches classic OPC programs. It may later be released on its own as shareware.

Requirements: `docs/REQUIREMENTS.md`. Plan: `docs/PLAN.md`. Tunnel protocol: `docs/TUNNEL_PROTOCOL.md`.

## How the work is organised
- **`docs/PLAN.md`**: the ordered steps (T-00, T-01, …). Work strictly in that order, one step per pull request.
- **`docs/PROGRESS.md`**: the handover file. Its top section **"Current position"** always says: last finished step, step in progress with its sub-task checklist, the branch, and the next action.
- **`docs/OWNER_DECISIONS.md`**: decisions that belong to the owner, made or open, in plain language with a recommendation.
- **`docs/DECISIONS.md`**: technical decisions, one line each (decision, reason).

### Resume-safe working
Sessions can stop at any time. Split each step into numbered sub-tasks. After each sub-task: run the checks for what changed, commit and push to the working branch, tick it in "Current position" (same commit). Never keep more than one sub-task uncommitted. On resume: read this file and "Current position", check out the named branch, pull, continue with the first unticked sub-task.

### Owner decisions
**Must wait for the owner:** changing the technology below; costs, licences, code signing, publishing or anything leaving the repository; anything that weakens the safety rules below. Everything else: take the recommended reversible option, mark it *provisional* in `docs/OWNER_DECISIONS.md` and `docs/DECISIONS.md`, and go on.

## Technology (decided 2026-12-06; do not change without asking)
- **Language: C++17**, one set of source code, built twice with the Microsoft compiler:
  - **legacy build**: toolset v141 (Visual Studio 2017 generation), for Windows Server 2008 and later;
  - **modern build**: the current toolset, for Windows 10 / Server 2016 and later.
  Both builds in 32-bit and 64-bit. C runtime linked statically: nothing to install on the target except our own files.
- **Build system: CMake**, with presets for the four Windows builds and one for Linux.
- **Two layers of code:**
  - `core/`: tunnel protocol, encryption session, configuration, logging. Portable C++ with no Windows headers. It builds and its tests run on Linux (the development container).
  - `win/`: Windows service, COM, OPC DA client and server, settings window. Windows only; built and tested on the owner's build laptop.
- Third-party libraries: permissive licences only (MIT / BSD / Apache-2.0; MPL-2.0 accepted for an OPC UA library), source kept in `third_party/` so builds need no download. Record each in `docs/DECISIONS.md`.
- No .NET, no runtime installers, no dependency on the encryption built into the operating system (too old on Server 2008).

## Non-negotiable rules
1. **Read-only by default.** Writing a value to an OPC server is possible only when it is enabled in the settings of **both** copies. Every write is logged with time, item and source address.
2. **Only named partners.** A copy accepts a tunnel connection only from addresses on its permitted list and only after the partner proves it holds the shared secret or certificate. No open listening port without both.
3. **Never crash the OPC server or client beside us.** Time-outs on every COM call; a failing item or partner must not stop the others.
4. **The legacy build is a first-class target.** A change that does not build with the legacy toolset, or uses a Windows function missing on Server 2008, is not finished.
5. **Protocol changes are versioned.** Two copies of different versions must either work together or refuse with a clear message; never misread data. Every protocol message has a known-good and a known-bad test.
6. **Original work only.** Do not copy another vendor's product, screens, names or texts. Cite standards by name and version; never paste their text.
7. Never commit company data, real plant item lists, real IP addresses, captures from site or credentials. Test files go in `testfiles/` (ignored).

## Checks
On Linux, before every push:
```sh
cmake --preset linux && cmake --build --preset linux && ctest --preset linux
```
Windows builds (legacy and modern, 32-bit and 64-bit) and all COM behaviour are checked on the owner's build laptop at the end of each step that touches `win/`. State plainly in the pull request what was and was not tested on Windows.

## Commits
Short imperative subject, then a line naming the step (e.g. `Step T-03`). End with the attribution lines the session gives.
