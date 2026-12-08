# ADR-0020 — OPC DA interface definitions transcribed from the specification

- **Date:** 9 December 2026. **Work package:** WP-2.1. **Status:** *provisional*.

## Context

The connector (M-07) and the facade (M-06) call and implement the OPC DA custom interfaces. A C++ program needs their exact definitions: interface identifiers, method order and parameter types, structures, constants and error codes. One wrong method position or structure layout would break every OPC client or server it meets.

The OPC Foundation publishes these as IDL files with the specification, and in its developer packages. Accepting such a package, and its licence, is the owner's decision (WP-0.6, "Core Components package check"). The owner has provided the DA 2.05a specification document, whose Appendix B contains the IDL and Appendix A the error codes.

## Decision

1. **Own header.** The definitions are written as our own C++ header (`src/opc/opc_da.h`, `src/opc/opc_error.h`). They are transcribed from DA 2.05a Appendix B (interfaces, structures, identifiers) and Appendix A (error codes): definitions only, no comments or prose from the document. Each block cites its section.
2. **IOPCCommon and IOPCShutdown** come from the OPC Common specification, which is not to hand. Their methods are transcribed from DA 2.05a sections 4.4.3 and 4.6.2, and their identifiers from the registration that the OPC Core Components installed on the build laptop.
3. **Independent check.** A test compares every identifier with the interface registration made by the OPC Core Components (name and number of methods). It also checks every method count of our declarations at compile time. A transcription error in an identifier or in the number of methods therefore fails the build's tests.
4. **No MIDL step.** The header uses plain C++ declarations, the same way the Windows SDK headers declare COM interfaces, so both builds stay free of generated code.

## Alternatives considered

- **The OPC Foundation's IDL or header files.** They are authoritative, but they mean a third-party component with its own licence terms. That needs the owner's decision (WP-0.6), and it can still replace our header later without other changes.
- **Type libraries of the installed proxies.** The OPC proxy/stub libraries carry no type library for the custom interfaces.

## Consequences

When the DA 3.0 specification arrives (VR-1), WP-2.6 adds its interfaces in the same way, with the same test.

## Owner

You are told; no decision is needed unless you would rather the project use the OPC Foundation's own files. In that case, say so with the WP-0.6 licence decision.
