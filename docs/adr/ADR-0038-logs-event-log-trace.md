# ADR-0038 — Logs, event log and trace: files, limits, what goes where

- **Date:** 12 December 2026. **Work package:** WP-4.6. **Status:** *provisional*.

## Context

DGN-002 asks for logging with levels, rotation, a size limit and key events in the Windows event log; DGN-003 for a trace of OPC calls and protocol messages with results and timings, switchable per exposure while running (Part 2, 4.8). Part 2, 5.2 names one log-writer thread. The specification gives no file names, sizes or event selection.

## Decision

1. **Service log:** `data\logs\spancom.log`, rotated at 10 MiB, 5 old files kept: at most 60 MiB. Fixed in R1; no configuration field.
2. **One writer thread** takes lines from a queue of at most 10 000 lines. When full, new lines are dropped and counted; the next line written reports how many were lost. No caller ever waits for the disk.
3. **Event log:** records of level warning and error, and the service's start and stop, are also written to the Application log, source "SpanCOM OPC Tunneler", event ID 1 (error), 2 (warning), 3 (information). Only a node running as a Windows service writes to the event log; a console run (tests, troubleshooting) does not, so that test runs do not fill the Application log. The installer registers the source and a message file (Phase 5); without them Windows still stores the text.
4. **Trace:** per exposure, `exposures[].trace` (default false), applied while running without ending sessions. It is written on the server-side node, which is where the real OPC server is called: one line per protocol message of a traced exposure's sessions (direction, channel, message name, request number, size; for answers the result code and the milliseconds since the request). The time between a request and its answer is the time the real server took plus queueing on that node. Values are never written. File `data\logs\trace.log`, 10 MiB, 2 old files.
5. **Commands:** `spancom log tail [--lines N]` and `spancom log trace <server> on|off [--link <l>]` (Part 2, 7.2).

## Alternatives considered

- **Size and count in the configuration.** Deferred: fixed values keep the configuration small; can be added without breaking files.
- **Trace on the client side as well.** Not in R1: the client side only relays; the time a call takes is visible on the server side, where the trace runs.
- **Every info record in the event log.** Not taken: the event log is for operators; link flapping would flood it.

## Consequences

The configuration file gains one field, `exposures[].trace` (Part 2, Appendix C). Files without it stay valid (default false). The test that checks the exact text of a written file (WP-1.1) gains the field in its expected text.

## Owner

For information. Say if your site needs different limits or wants link up and down events in the event log.
