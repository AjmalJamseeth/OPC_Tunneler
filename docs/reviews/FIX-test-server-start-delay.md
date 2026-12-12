# Investigation — slow start of the test OPC server (TC-212, TC-407)

- **Date:** 12 December 2026. **Branch:** `fix/test-server-start-delay`. **Result:** cause located outside the product. No product or test change. An owner decision is needed (see the end).

## Symptom

In the WP-4.2 full runs:
- `connector.tc212_audit_failure_refuses_writes` failed three times in a row in the modern build;
- `facade.tc407_hung_server` failed straight after the fresh build, as it has since WP-3.2.

In each case the first OPEN to the test OPC server took longer than the 10 s the test waits. Both tests pass when run on their own.

## Measurements (build laptop, modern build)

1. **TC-212 alone:**
   - started back to back: 2.2, 0.3, 4.4, 0.9, 1.0 and 0.3 s;
   - started 3 s apart: 0.3 s every time (6 of 6).
2. **COM start of the test server from a separate PowerShell probe, outside the tests:**
   - registered once, back to back: `370 1507 304 4486 828 239 770 217 ms`;
   - registered and removed between each start: `228 13393 710 955 571 995 768 228 ms`;
   - 3 s apart: `332 281 3186 503 4397 ms`;
   - while one copy stays running, so no new process is needed: `1 0 1 0 0 0 0 0 ms`.
3. **Plain process starts, not through COM:**
   - the test server itself: `25 21 19 18 21 18 19 21 20 27 ms`;
   - a Windows program: 93 to 128 ms.
4. **Timeline:** timestamps were taken in the client and inside the test server. This was a temporary diagnostic build, not committed. Taken from the client's request:

   | Start | Request to first line of the test server | First line to "ready" (registered with COM) |
   |---|---|---|
   | 1 | 208 ms | 10 ms |
   | 2 | 1 534 ms | 10 ms |
   | 4 | 4 688 ms | 8 ms |
   | 9 | 11 329 ms | 20 ms |

   The time is spent **before the test server's first line runs**, while Windows' COM service starts the process. Inside the test server, start-up always takes about 10 ms.

## Conclusion

The delay is in the launch of a COM server process by Windows on this laptop, not in our code:
- the same program starts in 20 ms when started directly;
- it is ready 10 ms after its first line.

Kaspersky (`avp`, `ksde`) and Windows Defender (`MsMpEng`) are running. Security software that checks processes started by the COM service is the likely cause. This also explains the TC-407 failures "straight after a fresh build", where new executables are checked first.

**For the product:** a real OPC server started by the connector on a plant computer meets the same Windows launch path. The connector allows the call time-out (30 s by default, REL-005) for the open, and reports a failure in plain words if it is exceeded. Nothing to change.

**For the tests:** the 10 s waits in the test helpers are below the worst launch delay measured here (11.3 s). The tests are not changed without the owner's decision (project rule).

## Owner decision

Choose one, recorded in "Owner actions open":
- **(a) Recommended:** add a Kaspersky exclusion (scan and process monitoring) for `D:\Dev\OPC_Tunneler\build` on the build laptop. The next session repeats the probe above to confirm that the delay is gone.
- **(b)** Allow the test helpers' wait for the *first* open of the test server to be raised from 10 s to 30 s, the product's own call time-out. This is recorded in a decision record. Expected results are not changed, only how long a test waits for the test server to start.
