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
