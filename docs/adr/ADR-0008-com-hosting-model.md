# ADR-0008 — COM hosting model of the facade

- **Date:** 7 December 2026. **Work package:** WP-0.5. **Status:** *provisional* — confirmed when the lab report shows `COM trial, service started by COM: RESULT: PASS` on Server 2008 SP2 and on a modern system (owner, run as administrator).

## Decision

1. The facade's classes are registered **at run time by the service**: the class identifier with an `AppID` whose `LocalService` value names the service, so that COM starts the service when a client asks for the class (Part 2, 5.2; TUN-002, TUN-004). The service registers its class objects with `CoRegisterClassObject(…, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE)` from the multi-threaded apartment.
2. **Free-threaded** on both sides. Client callbacks are made from a thread of the service's own, never from the thread that received the client's call.
3. The service process counts its objects with `CoAddRefServerProcess` / `CoReleaseServerProcess`.
4. Access and launch permissions (SEC-009, local only) are designed in WP-2.2. The trial uses a null security descriptor in `CoInitializeSecurity`, which is acceptable only for a trial.

## Evidence (build laptop, Windows 11, without administrator rights)

`spancom-comtrial selftest` (per-user registration in `HKCU\Software\Classes`, `LocalServer32`), in both builds, 25 of 25 tests passing: COM started the server process (about 155–190 ms), the call returned, the server's callback from its own worker thread reached the client on an RPC thread (not the client's main thread), the server process ended after the client released it, and the registration was removed. With no registration the client gets `REGDB_E_CLASSNOTREG` (0x80040154) and fails cleanly.

The service mode (`service-selftest`: temporary service `SpanCOMComTrial`, LocalSystem, demand start, AppID with `LocalService`) is built and fails cleanly without administrator rights; its run needs the owner.

## Points for WP-2.2 found in the trial

- The legacy build is 32-bit; on 64-bit Windows its registration under `HKLM\Software\Classes` is redirected to the 32-bit registry view. COM finds out-of-process 32-bit registrations from 64-bit clients; the service-mode lab run on a 64-bit legacy system (2008 R2, 2012, 2012 R2 are 64-bit only) confirms it.
- The trial marshals `IDispatch`, which Windows marshals by itself. The product's OPC interfaces need the OPC proxy/stub components (WP-0.6).
