# WP-2.10 — Modern build: 32-bit helper for in-process servers

- **Phase:** 2, under the owner exception ADR-0018. **Module:** M-07 (connector). **Requirement:** TUN-007.
- **Branch:** `wp/2.10-com32-helper`. **Depends on:** WP-2.1.
- **Acceptance (Part 3, 3.3):** "A 32-bit in-process simulation server is reached from the 64-bit service."

## The problem, in plain words

Some OPC servers are not programs of their own but DLLs, loaded into the client's process ("in-process servers"). A 32-bit DLL can only be loaded into a 32-bit process. The modern build's service is 64-bit, so it cannot load such a server. The legacy build is 32-bit and loads it directly.

## Design

1. **The helper, `spancom-com32.exe`** (ADR-0003), is a small 32-bit program in the modern build's package.
   - The connector starts it when it needs it, with the server's class identifier, a private class identifier made for this start, and an event to signal readiness.
   - The helper loads the server's DLL in its own (32-bit) process and offers the server's class factory to COM under the private identifier (`CoGetClassObject` with in-process context, then `CoRegisterClassObject` as a local server).
   - The connector then creates the server object through that private identifier. COM carries every call between the two processes with the OPC Foundation's proxy/stub, which is registered for both 32-bit and 64-bit on every computer with the Core Components (checked on the build laptop: `opcproxy.dll` in both registry views).
   - The helper ends when the service process ends (it waits on the service's process handle), or when told to stop.
   - The helper never touches the network and holds no keys. It is local to the computer, and only the service's own account starts it.
2. **When the helper is used:** the connector first creates the server as now. Only if that fails because the class cannot be loaded into a 64-bit process (bad image format 0x800700C1, or the class registered only in the 32-bit registry view) and the helper is installed next to the service, it tries again through the helper. Nothing changes for servers that already work.
3. **Registry:** the real server's registration is never changed (no surrogate entries are written into a vendor's keys).
4. **Builds (ADR-0026, *provisional*):** a third preset, `modern-com32` (x86, the same current toolset as the modern build), builds only the helper and the 32-bit test server DLL. `build.cmd` builds it before the modern build, whose tests use it. The legacy build is unchanged.

## Tests

- **Test server as a 32-bit DLL:** the same test simulation server, built in the `modern-com32` preset as an in-process server, registered for the current user.
- **Acceptance test (modern build):** the 64-bit connector opens a session on the 32-bit in-process test server through the helper; read, write, subscription and shutdown work as with the out-of-process test server.
- **Unit tests:** the helper's start-up, readiness, and its end when the parent ends; the fallback is used only on the two errors above.
- **Legacy build:** the in-process DLL loads directly; the helper is not built and not used.

## Files allowed to change

`src/connector/**`, a new `src/com32/**` (the helper), `tests/opcsim/**`, `tests/opc/**`, `CMakeLists.txt`, `src/CMakeLists.txt`, `tests/CMakeLists.txt`, `CMakePresets.json`, `build.cmd`, `.github/workflows/**` (the CI build of the new preset), `docs/**`.

## What needs the owner

Nothing to start. The lab run of the modern build later includes a real 32-bit in-process server, if the plant has one.

## Sub-tasks

1. Brief, ADR-0026, progress.
2. The `modern-com32` preset and the 32-bit test server DLL; `build.cmd` and CI.
3. The helper program and its unit tests.
4. The connector's fallback to the helper; the acceptance test.
5. Full run; merge.

## Result (10 December 2026)

- **Acceptance:** `connector.inproc32_server_reached` passes in both builds.
  - In the modern (64-bit) build, the 32-bit in-process test server cannot be loaded (0x800700C1). The connector reaches it through `spancom-com32.exe`: read, write and subscription work.
  - In the legacy (32-bit) build it loads directly, and no helper is used (TUN-007).
- **The helper:**
  - its own tests pass (start, readiness, the object living in the helper, the end on stop and with the parent, refusal of a bad start);
  - only its own account and LocalSystem may call into it;
  - it touches no vendor registration.
- **Build:**
  - the `modern-com32` preset (ADR-0026) is built first by `build.cmd`, because the tests of both builds use its 32-bit test server DLL;
  - CI does the same through `build.cmd ci`.
- **Found and fixed while closing (each with a test that failed on the old code):**
  - **The connector's stop did not wait for sessions still stopping after a link loss.** A service that stopped right after a link break left the real server's objects held until COM's own clean-up, minutes later. A test server left over this way (by TC-405 under AddressSanitizer) could serve the next run's tests. `close_all` now waits for them, for at most a call time-out and 5 s. Test: `connector.close_all_waits_for_sessions_stopping_after_link_loss` (old code: returned after 0 ms).
  - **The initial callback after a late Advise was lost through the tunnel.** The remote group has a callback from the start, so its first values can reach the facade before the client connects its own; the facade dropped them. DA 2.05a 4.5.6.3 (page 106, cited) expects an initial OnDataChange after Advise. The facade now keeps note of values that arrived while no callback was connected, and gives them to the client once when it connects. This explains the TC-407 runs that missed the first good value. The runs where TC-407 could not open its session fit the first fault (a leftover server answering the next run). TC-407 itself was not changed. Test: `facade.initial_callback_after_late_advise` (old code: no callback).
- **Earlier runs, disclosed:**
  - TC-407 failed in four full runs before the second fix: twice it could not open its session (a crash on the empty result followed), twice it missed the first good value. Each time it passed alone.
  - One full run was stopped by the session because the computer was low on memory.

`build.cmd full`, at the merge:

```
===== modern-com32: configure, build, test
100% tests passed, 0 tests failed out of 7
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 278
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 278
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 278
===== legacy-analyze: static analysis build
===== modern-com32-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```
