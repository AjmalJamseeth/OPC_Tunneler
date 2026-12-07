# WP-0.5 — Trial: COM local server hosted by a service, class registered at run time, callback to the client

- **Phase:** 0. **Module:** M-06 (facade; trial code only). **Requirements:** none closed; evidence for TUN-002, TUN-004, SEC-009 and Part 2, 5.2.
- **Branch:** `wp/0.5-com-trial`. **Model:** Opus. **Depends on:** WP-0.2 (tool-chain; provisional).

## Purpose

Prove the hosting model of the facade before WP-2.2 depends on it: a process — in the product, the service — registers a COM class at run time, COM activates it for a local client, the client calls it, and the server calls back into the client from its own thread. The OPC data callbacks (`IOPCDataCallback`, `IOPCShutdown`) follow exactly this pattern.

## Acceptance (Part 3, 3.1)

A test client activates the class, calls it and receives a callback, with the service started by COM — on the oldest and the newest system.

## What a session can do, and what needs the owner

| Part | Who |
|---|---|
| Trial program, per-user registration (no administrator rights), automated test on the build laptop | Session |
| Service mode: registration of the service and the class for all users needs administrator rights | Code by the session; **run by the owner** as administrator, on the build laptop and on the legacy lab machines |

## Trial program `spancom-comtrial.exe` (not shipped)

- The COM object implements `IDispatch` with one method, `Ping(callback, text)`. It returns `"pong:<text>"` with the server's process id and whether it runs as a service, and 100 ms later calls `callback.Invoke("callback:<text>")` from a worker thread of its own. `IDispatch` is marshalled by Windows itself, so the trial needs no proxy/stub DLL and no type library; the OPC interfaces of the product use the OPC proxy/stub components instead (WP-0.6).
- Free-threaded (multi-threaded apartment) on both sides, as Part 2, 5.2 prescribes for the facade.
- The server process ends by itself when the last object is released.
- Modes:
  - `selftest` — registers the per-user class (`HKCU\Software\Classes`), runs the client, checks that the server process has exited afterwards, removes the registration in every case. No administrator rights.
  - `register-user` / `unregister-user`; `client [--service]`;
  - `service-install` / `service-remove` (administrator): a demand-start service `SpanCOMComTrial` running as LocalSystem and a class whose AppID names it (`LocalService`), so COM starts the service on activation;
  - `service-selftest` (administrator): install, stop the service if running, client, remove.
  - `-Embedding` / `service-run`: started by COM / by the service control manager.

## Tests written first

| Test | Proves |
|---|---|
| `com.user_server_callback` | `selftest`: activation through COM, call, callback from a server thread received by the client, server process exits after release, registration removed |
| `com.unregistered_fails_cleanly` | With no registration the client reports "class not registered" (0x80040154) and fails cleanly |
| `pe.*` for the trial program | No run-time DLL; sub-system 6.00 |

The service-mode acceptance is a lab step (owner), not an automated test: it needs administrator rights.

## Files allowed to change

`src/da_facade/com_trial/**`, `src/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/com/**`, `tests/lab/wp-0.5/**`, `docs/wp/WP-0.5.md`, `docs/adr/ADR-0008*`, `docs/PROGRESS.md`.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first (they fail: no program).
3. Trial program with per-user mode; tests pass in both builds.
4. Service mode; lab instructions; owner action written.
5. Decision record (provisional); merge.

## Trial identifiers (not used by the product)

- Per-user class: `{E9BA28A7-504F-4953-A81B-A14AFF5C4B07}`, ProgID `SpanCOM.ComTrial.User.1`
- Service class: `{BE049760-CC3E-4D5D-AABD-069766EEFAAA}`, ProgID `SpanCOM.ComTrial.Service.1`
- Service AppID: `{194C7BAB-38EE-4A08-95BC-D6EC48ED45E6}`, service name `SpanCOMComTrial`

## Status (7 December 2026)

Sub-tasks 1–5 done. Open: the service-mode run as administrator on the build laptop and on the legacy lab machines (Phase 0 lab kit, `tests/lab/wp-0.2/README.md`). When the reports arrive: confirm ADR-0008 and tick WP-0.5 in `docs/PROGRESS.md`.
