# ADR-0009 — Owner decisions at gate G-0 (8 December 2026)

- **Date:** 8 December 2026. **Decided by:** the owner ("yes to all three").

## Decisions

1. **OPC Foundation components (WP-0.6): require, do not carry.** The installer does not ship the OPC Core Components (proxy/stub). They are required on each computer; the pre-flight check (CFG-006) reports if they are missing. Still open before any build ships (VR-2): download the Core Components package, check which licence file it contains and whether interface definition files are included.
2. **Legacy minimum (ADR-0006): Server 2008 SP2 / Vista SP2 and later.** XP SP3 / Server 2003 SP2 are left out of R1. Agreed provisionally; confirmed when the WP-0.2 lab reports pass on the legacy systems.
3. **Phase 1 may start before the legacy lab run (exception to Part 3, 5.4 gate G-0).**
   - Allowed now: Phase 1 packages WP-1.1 to WP-1.9 (configuration, transport, TLS, codec, link, pairing, channels, fuzzing, review), built and tested on the build laptop in both builds.
   - **Not allowed until the WP-0.2 and WP-0.5 lab runs pass:** any Phase 2 package (COM facade and connector) or later, and gate G-1 is not declared closed.
   - If a lab run later fails, the affected Phase 1 work is reviewed and a decision record says what changes.

## Still open (not blocking Phase 1)

- Mbed TLS licence option Apache-2.0 (ADR-0005): owner to confirm.
- The legacy lab runs of WP-0.2 and WP-0.5 (needs the test virtual machines).
- Code-signing certificate (ADR-0007), before WP-5.2.
