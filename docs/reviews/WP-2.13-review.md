# WP-2.13 — Independent review of COM semantics, threading and lifetime (Phase 2)

- **Reviewer:** independent agent on the Fable model, fresh context. It took no part in writing the code. The review was read-only: nothing was changed, built or run.
- **Date:** 10 December 2026. **Branch read:** `wp/2.13-review` at `686c284`. All line numbers are as at that commit.
- **Method:** every finding comes from reading the code at the lines quoted.
  - "Verified by reading" means the path exists in the code. Nothing was reproduced.
  - Races are interleavings the code allows.
  - "Suspected" means reading alone could not confirm it.
  - Findings that rest on the reviewer's own knowledge of DA 2.05a or of COM, not on `tests/citations/`, say so.
- **IDs:** C = critical, M = major, N = minor, O = note.
- **Depth:**
  - Read in full: `src/facade`, `src/connector`, `src/codec/session.*`, `src/discovery`, `src/facade/registration.*`, and the COM part of `src/service/host.cpp`.
  - Skimmed only (locks, callbacks, handle numbering): `tests/opcsim/opcsim.cpp`.
- **Closure:** the last section, "Closure", records how each finding was closed. The author adds it.

## Summary

| Severity | Count | IDs |
|---|---|---|
| Critical | 3 | C-01 to C-03 |
| Major | 11 | M-01 to M-11 |
| Minor | 10 | N-01 to N-10 |
| Note | 6 | O-01 to O-06 |

- **Sound:**
  - No write is executed twice, and nothing is retransmitted.
  - The facade refuses writes at once while the link is down or the session is not rebuilt.
  - Every count and length in the session codec is checked before allocation. The facade checks array sizes before it builds COM arrays.
  - Reference counting, QueryInterface and the registration's permission bits are correct.
- **Weak:**
  - the connector's job queue (C-01);
  - the connector's ignored send results (C-02);
  - the session rebuild after a reconnection (C-03, M-02, M-03, M-04, M-10).

## Critical findings

### C-01 — The connector still executes writes that were waiting in its queue after the link broke, the session was closed, or a hung call returned

`src/connector/connector.cpp`: 253–266 (`stop`), 298–321 (`run`), 673–682 (`request`), 752–757 (`handle_request`), 1235–1265 (`do_write`), 1490–1522 (`do_async_write`), 1695–1706 (`on_link`).

- **Defect:**
  - Each session runs its jobs one after another on its own thread.
  - `stop()` only sets a flag. `run()` leaves the loop only when the queue is empty (line 307), so every queued job still runs, WRITE and ASYNC_WRITE included.
  - `handle_request` checks only "server down". It does not check "stopping", "suspect" or the age of the request.
- **Scenario 1 (link break):**
  1. The session thread is 20 s into a slow call.
  2. The operator writes a setpoint. The WRITE waits in the queue.
  3. The link breaks, and the facade tells the client "interrupted" at once.
  4. When the slow call returns, the connector executes the write. The link is down, and the operator has already been told the write failed.
- **Scenario 2 (hung server, no link break):**
  1. A call hangs for 5 minutes.
  2. A write sent in the first 30 s, before the session is marked suspect, waits behind it. The facade reports a time-out.
  3. When the server recovers, the write is executed 5 minutes late. The operator may have issued a different command meanwhile.
- **Why critical:** this is a write queued across a link break (REL-004, D7). ADR-0014 accepts "outcome unknown" for a write in flight. It does not cover a write held in a queue and executed long afterwards.
- **Status:** verified by reading.
- **Proposed fix:**
  - on `stop()` and on link loss, discard queued jobs; only the release of the real server's objects should still run;
  - give every queued write a deadline (the call time-out), and refuse the write instead of executing it when the deadline has passed;
  - when a call returns after the session was marked suspect, refuse the writes queued behind it.
- **Proposed test:**
  1. Connector with the test server's `Hang.Read` item. Start a hanging read.
  2. Queue a WRITE.
  3. Call `on_link(false)`. In a second case, let the time-out pass instead.
  4. Release the hang.
  5. The test server's count of executed writes must stay 0.

### C-02 — The connector ignores refused sends: data changes, completions and responses are lost without trace

`src/connector/connector.h` 30–52: `SessionTransport::send` and `respond` return nothing, and `MuxTransport` drops the result. `src/connector/connector.cpp` 143, 156, 170, 177, 183 (sink), 323–325 (`respond`), 395. Phase 1 rule it depends on: `src/link/mux.cpp` 95–98 and 141–189.

- **Defect:**
  - `Mux::send` refuses a message when the channel's waiting queue (1 MiB) is full.
  - A message over 1 MiB can go only if the queue is empty and less than a quarter of the credit window is in use.
  - The connector never looks at the result, sets no merge key, and does not split large updates.
- **Scenario:**
  1. A slow link, or a burst. After a reconnection, five groups of 20 000 items each send their first update (about 560 KB each) on the same session channel within one round trip.
  2. The first is sent, the second waits, and the third is refused and dropped.
  3. An OPC server reports a value only when it changes. The client keeps old values with good quality for every item of the dropped update until each one changes again.
- **Other effects:**
  - A dropped READ_COMPLETE or WRITE_COMPLETE leaves the client's transaction open for ever.
  - A dropped response over 1 MiB (a read of 50 000 items, or the item attributes of a large group) makes the facade's call time out.
- **Why critical:** stale values are shown as good, with no error or log entry (REL-010, DA-005).
- **Status:** verified by reading. How often it happens depends on link speed and group size.
- **Proposed fix:**
  - return the send result to the connector;
  - for DATA_CHANGE: split large updates; on refusal, keep the latest value per item and send it when there is room (the merge key exists for this), or mark the group for a refresh;
  - for completions and responses: wait for room instead of dropping;
  - count and log every refusal.
- **Proposed tests:**
  - A test transport that refuses the second of three DATA_CHANGE sends. Every item must still reach its latest value at the facade.
  - Over a real Mux with a small queue limit: three large groups updated at once must all arrive.

### C-03 — After a reconnection the facade can use handles of the old session on the new one: the wrong item or group is read, written or removed

`src/facade/facade.cpp`: 887–953 (`replay`: 923, 934, 941), 1392–1406 (`map_handles`), 1109, 1172, 1188, 1216 (`remote_group` read without lock), 1380–1388 (`request`), 2423–2441 (`replay_all`). `src/connector/connector.cpp` 1015–1024 and 1121–1127: handles count from 1 in every new session, and a failed add uses up no number.

- **Defect, part 1 (no race needed):**
  - During the rebuild, re-adding a group can fail (line 923), or re-adding its items can fail as a whole (line 934).
  - The group then keeps the old session's handles, and the session is still marked ready.
  - The new session numbers groups and items from 1 again, so the old numbers now mean other objects.
- **Scenario:**
  1. Three groups G1, G2, G3 have connector handles 1, 2 and 3.
  2. After a reconnection, the real server refuses G2. G3 receives handle 2, and G2 still holds 2.
  3. From then on:
     - a Write to G2's item k is executed on G3's item k;
     - a Read of G2 returns G3's values with good quality;
     - `RemoveGroup(G2)` removes G3 on the real server.
- **Defect, part 2 (race):**
  - A call maps its handles (`map_handles`) before the rebuild updates them. It checks "session ready" (`request`) only afterwards.
  - If the rebuild finishes between those two steps, the call goes out with old item handles.
  - Item numbers differ between sessions whenever an item was removed earlier.
  - The window is short (microseconds to a millisecond), but a client that retries reads or writes during an outage can reach it.
- **Status:** part 1 verified by reading. Part 2 is an interleaving the code allows; not reproduced.
- **Proposed fix:**
  - on link loss, mark every group and item handle "not valid" with a separate flag, not with the value 0 (see M-11); a call on a group or item without a valid handle fails locally;
  - each call reads the link generation once at its start, and `request()` compares against that value, not the current one;
  - read `remote_group` under the group's lock.
- **Proposed tests:**
  - Loop-back, with the test server set to refuse the second AddGroup after a reconnection. A write to an item of group 2 must fail, and group 3's item must be unchanged.
  - For the race: a test hook pauses a Write after `map_handles` until the rebuild has finished. The Write must fail with a tunnel code.

## Major findings

### M-01 — Connector crashes on a group that could not be re-created after the real server restarted

`src/connector/connector.cpp` 460 (`reconnect`), 1083–1114 (`do_add_items`), 1149–1161 (`do_item_handles`), 1180–1188 (`do_set_datatypes`).

- **Defect:**
  - When AddGroup fails during `reconnect()`, the group stays in the table with empty interface pointers, and the session is marked up again.
  - `do_read` and `do_write` check for the missing interface.
  - `do_add_items`, `do_item_handles` and `do_set_datatypes` call `g->items->…` without a check.
- **Scenario:**
  1. The real server restarts and refuses one group.
  2. The client then calls AddItems, RemoveItems, SetActiveState or SetDatatypes on that group.
  3. The service on the server computer uses a null pointer and crashes, which ends every session.
- **Status:** verified by reading.
- **Fix:** check `g->items` in the three functions and answer E_FAIL. Better, also retry failed groups (M-02).
- **Test:** the test server refuses AddGroup once after a restart. ADD_ITEMS on that group must return an error, not crash.

### M-02 — A session or group that fails during the rebuild is marked ready and never retried

`src/facade/facade.cpp` 1650–1652, 923, 934. `src/connector/connector.cpp` 973–978 (a failed OPEN ends the connector session), 460.

- **Defect:**
  - If OPEN fails at the real server during the rebuild, the facade marks the session ready, but the connector has already ended its side.
  - Every later call gets an error, and all items stay bad until the link happens to break again.
  - A group refused during the facade's rebuild, or during the connector's `reconnect()`, is likewise never tried again.
- **Scenario:**
  1. The server computer reboots. The tunnel service starts before the OPC server can be created.
  2. The link comes up, and OPEN fails once.
  3. 30 s later the OPC server is fine, but the clients stay on bad quality indefinitely (TUN-006, REL-003, REL-005).
- **Status:** verified by reading.
- **Fix:** keep such a session "not ready", and retry its rebuild with the increasing delay. In the connector, retry failed groups in the reconnect cycle.
- **Test:** the exposure lookup (or the test server) fails the first OPEN after a reconnection and accepts the second. Values must return without another link break.

### M-03 — One time-out during the rebuild stops the rebuild of all remaining sessions

`src/facade/facade.cpp` 1646, 1655, 2434–2440.

- **Defect:**
  - `replay_session` returns false on any tunnel failure, including a time-out or "busy" while the link is still up.
  - `replay_all` then returns, and leaves every remaining session not ready until the next link break.
  - Sessions are also rebuilt strictly one after another.
- **Scenario:** ten clients, and the real server of client 3 hangs on open. Clients 3 to 10 stay dead, although the link and their servers are fine.
- **Status:** verified by reading.
- **Fix:** stop only when the link generation has changed. Otherwise continue with the next session, and put the failed one on the retry list of M-02.
- **Test:** two sessions, and the first one's OPEN times out after a reconnection. The second must become ready.

### M-04 — A client that releases its server object during the rebuild leaves a remote session behind

`src/facade/facade.cpp` 1836–1846 (`~FacadeServer`), 2423–2441, 1634–1658.

- **Defect:**
  - The rebuild worker holds its own reference to the session's record.
  - If the client releases the server object while the rebuild runs, the destructor sends CLOSE_SESSION. The worker then sends OPEN and the groups on the same channel.
  - Nobody closes that new remote session. Its groups keep running on the real server until the next link break.
- **Status:** verified by reading (an interleaving; the rebuild of a large session takes seconds).
- **Fix:** the destructor marks the session closed. The worker checks the mark after the rebuild and sends CLOSE_SESSION if it is set.
- **Test:** a hook releases the server object between OPEN and the first group of the rebuild. The connector's session count must return to 0.

### M-05 — Memory grows with every asynchronous call

`src/facade/facade.cpp` 1331–1336 and 1260–1268 (`cancels_`). `src/connector/connector.cpp` 290, 1476, 1510, 1531 (`cancel_ids`).

- **Defect:**
  - Every asynchronous read, write and refresh adds an entry to the cancel table of the facade and of the connector.
  - Entries are removed only by a Cancel, so completed calls stay for the life of the group.
- **Scenario:** a client that polls with one asynchronous read per second per group adds 86 400 entries per group per day on each side. The 32-bit legacy service runs out of memory after weeks.
- **Second effect:** `Cancel2` for a call that has already completed returns S_OK and sends a cancel, instead of failing.
- **Status:** verified by reading.
- **Fix:** remove the entry when the completion is delivered (facade: in `GroupLink::complete`; connector: when the sink forwards the completion).
- **Test:** 10 000 asynchronous reads with completion. Both tables must be empty afterwards, and `Cancel2` on a finished call must return E_FAIL.

### M-06 — No barrier against C++ exceptions at the COM boundary or on the worker threads

`src/facade/facade.cpp`: every COM method (for example 1015, 1461, 1708, 1820, 2337), the callback thread 402–416, the rebuild worker 2370–2382. `src/connector/connector.cpp`: the sink methods 133–186, the session thread 298–321. Neither file has a `catch`.

- **Defect:**
  - The methods allocate vectors, strings and objects and start threads, and any of these can throw.
  - The coding rule says: "No exceptions across COM boundaries".
  - An exception out of a COM method reaches the COM run-time. One on a session or callback thread ends the whole service.
- **Scenario:** memory pressure during an AddItems of 50 000 items on the 32-bit build.
- **Status:** verified by reading (the handlers are absent).
- **Fix:** one wrapper around every COM method body and every thread loop. It turns `std::bad_alloc` into E_OUTOFMEMORY and anything else into E_FAIL. Thread loops log and continue.
- **Test:** an allocation-failure hook in the test build. AddItems must return E_OUTOFMEMORY, and the service must keep running.

### M-07 — A client that blocks in its callback makes the facade's queue grow without limit; failed callbacks are ignored

`src/facade/facade.cpp` 164–173 and 394–401 (`post`, no limit), 356–362 and 390 (callback results not looked at).

- **Defect:**
  - Every DATA_CHANGE is queued for the client's callback thread, with no limit.
  - If the client does not return from `OnDataChange`, the queue grows until the service, which all clients share, runs out of memory.
  - The facade takes each message at once, so the link's flow control never slows the sender.
  - Part 2, 6.6 asks to "release the session after the callback fails repeatedly; never block other clients". This is not implemented.
- **Status:** verified by reading.
- **Fix:**
  - bound the queue (bytes or entries);
  - when it is full, merge data changes per item (keep the latest), or stop consuming the channel (`set_consuming`);
  - count failed callbacks, and close the session after a limit.
- **Test:** a client sink that blocks, and 100 000 data changes pushed. Memory in the queue must stay under the bound, and a second client must keep receiving.

### M-08 — SetName is not passed to the real server, which leads to a false "duplicate name"

`src/facade/facade.cpp` 1087–1095 (`SetName`, local only), 1678–1679 (AddGroup sends the name).

- **Scenario:**
  1. AddGroup("A"), then SetName("B"), then AddGroup("A") again.
  2. The facade finds "A" free, but the real server still has the first group as "A". It answers OPC_E_DUPLICATENAME.
  3. A direct connection succeeds (citation 4.5.3.3; DA-007).
- **Status:** verified by reading.
- **Fix:** relay the name (a field in SET_GROUP_STATE, or a new message). Or give remote groups unique names generated by the facade, and keep the client's names only in the facade.
- **Test:** the three calls above, through the tunnel and direct. The results must be equal.

### M-09 — The local-only access permission is probably not in force (suspected; reviewer's own knowledge of COM)

`src/facade/registration.cpp` 116–132. `src/service/host.cpp` 340–377 (no `CoInitializeSecurity`).

- **Looks correct:** the permission values (local launch, local activation, local access; no remote bits) and the launch permission, which COM applies through the class's AppID.
- **Suspected defect:**
  - COM takes a process's access permission from the registry only in two cases: when the program name is mapped to the AppID (`AppID\<program>.exe` with an `AppID` value), or when the process calls `CoInitializeSecurity` itself. The code does neither.
  - The service would then run with the machine's default access permission.
  - On many OPC computers, old DCOM guides opened that default widely, remote access included. On a clean computer it may refuse local clients without administrator rights.
- **Status:** suspected. The tests run in per-user scope under one account and cannot show it.
- **Fix:** call `CoInitializeSecurity` in the host with the local-only descriptor, which does not depend on the registry. Or write the program-name mapping.
- **Test (lab), in service mode:**
  - a local client without administrator rights must connect;
  - a call from another computer with a valid account must be refused;
  - the effective descriptor is read back and checked.

### M-10 — A completion can reach the client twice after a quick reconnection (suspected interleaving)

`src/facade/facade.cpp` 105–112, 307–319, 367–392: a completion is delivered whether or not the call is still outstanding. `src/connector/connector.cpp` 1695–1706 (old sessions stop in the background) and sink 133–179.

- **Defect:**
  - On link loss, the facade completes outstanding calls with a failure.
  - The old connector session stops in the background. Its sink stays connected until then, and longer if it is inside a slow call.
  - The rebuilt session uses the same channel and the same handles.
  - A late READ_COMPLETE or WRITE_COMPLETE from the old session, or one from a drained job (C-01), is delivered to the client as a second completion of the same transaction.
  - ADR-0014 point 1 says every call is completed exactly once.
- **Status:** the path exists by reading; not reproduced.
- **Fix:** the facade delivers a completion only when a matching outstanding call exists. The connector silences a session's sink as soon as the session is told to stop.
- **Test:** inject a WRITE_COMPLETE for a transaction that link loss has already completed. The client sink must count one completion.

### M-11 — Handle 0 is sent to the real server as "invalid handle"

`src/connector/connector.cpp` 575–586 (`real_items`), 488. `src/facade/facade.cpp` 940–941.

- **Defect:**
  - An unknown item, or one the server refused at the rebuild, is passed to the real server as handle 0, expecting "invalid handle" back.
  - Whether 0 can be a valid item handle depends on the server. The reviewer knows of no DA 2.05a rule that reserves it (own knowledge, no citation).
  - On a server that numbers from 0, a read or write for an unknown item would hit a real one.
- **Status:** verified by reading that 0 is sent. The effect depends on the server; the test server numbers from 1, so it cannot show this.
- **Fix:** answer unknown items locally with OPC_E_INVALIDHANDLE, and send only known handles.
- **Test:** a test server option "handles from 0". A write with an unknown handle must not change any item.

## Minor findings

- **N-01 — Locale and error texts do not come from the real server.**
  - Where: `facade.cpp` 1860–1862 (the first OPEN sends no locale); 2078–2083 (SetLocaleID is only stored, and reaches the server at the next reconnection); 2097–2111 (GetErrorString is answered locally, so OPC codes come out as "error 0xC004…").
  - Part 2, 5.4 says "error strings come from the real server", and DA-006 says the locale is passed. Strictly this is a requirement gap; graded minor because only texts are affected.
  - Fix: relay both, or record the deviation in a decision record. Test: GetErrorString(OPC_E_UNKNOWNITEMID) is equal direct and through the tunnel.
- **N-02 — Cache reads are always relayed.**
  - Where: `facade.cpp` 1099–1117.
  - Part 2, 5.4 and 6.6 say a cache read of an active, subscribed group is answered from the facade's last values. WP-2.4 deferred this to WP-2.8; it was not done, and no decision record exists. Results are still correct.
  - Fix: implement, or record the deviation.
- **N-03 — Out-parameters on failure paths.**
  - `facade.cpp` 2132–2135, 2157–2159, 2183–2185: when one allocation fails, the other arrays leak and the pointers stay set.
  - 1101–1104 and 1152: E_INVALIDARG is returned before the out-pointers are set to null.
  - 1034: GetState returns S_OK with a null name when the allocation fails.
  - Only visible in-process or under memory pressure. Fix: set to null first, free on failure.
- **N-04 — Enumerators.**
  - `facade.cpp` 501–508, 549–556, 1582–1589: `Skip` adds without an overflow check. On the 32-bit build a very large count wraps and moves backwards with S_OK.
  - The position is unprotected, although the objects are free-threaded.
  - Fix: clamp before adding; a small lock.
- **N-05 — Failed asynchronous calls complete without per-item errors; some never complete.**
  - `connector.cpp` 1479–1487, 1515–1521, 723–747: completions for refusals (read-only, server unavailable, bad group) carry no items. The facade passes a failure code as the master error with count 0 (`facade.cpp` 385–391), although it knows the items of the outstanding call and could fill in per-item errors.
  - `connector.cpp` 415–427: calls outstanding when the real server dies are never completed.
  - Test: an asynchronous write on a read-only exposure must give one error per item.
- **N-06 — RemoveGroup.**
  - `facade.cpp` 2026–2042: the group is removed locally first. With the link down, the client gets a tunnel error although the group is gone, and a repeat gives E_INVALIDARG.
  - With `force` FALSE and references still held, a direct server answers OPC_S_INUSE (own knowledge of 4.4.4.4, not in the citations). The tunnel answers what the real server says about the connector's references.
  - Fix: decide and record.
- **N-07 — The sink holds a plain pointer to its session.**
  - `connector.cpp` 520–523, 180–186. A ShutdownRequest that arrives after the session object is gone (a failed Unadvise, or a server that calls late) uses freed memory.
  - Fix: a shared flag or a weak reference.
- **N-08 — Service stop waits without limit on a hung real server.**
  - `connector.cpp` 1729–1736 and 253–266; `host.cpp` 325. `close_all()` joins every session thread. A thread stuck in a hung server never ends, so the service hangs in "stopping".
  - Fix: a bounded wait, then abandon the thread.
- **N-09 — A timed-out AddGroup or AddItems can leave objects on the real server that the facade does not know.**
  - `facade.cpp` 1689–1698, 1490. They stay active until the session ends, and their updates are dropped.
  - The deadline of C-01 covers most of it. Alternative: a clean-up request after a time-out.
- **N-10 — Asynchronous call racing with link loss.**
  - `facade.cpp` 1363–1374. If the link drops between recording the call and sending it, the client can get both a failed return and a completion callback for the same transaction.
  - Fix: when the send was refused, remove the outstanding entry and deliver nothing.

## Notes

- **O-01 — SEC-008.** No code reads the caller's Windows identity yet: there is no `CoQueryClientBlanket` or `CoImpersonateClient` in `src`. Part 3 puts the audit log in WP-3.2. WRITE and ASYNC_WRITE have no field for the account, so WP-3.2 will need a protocol addition.
- **O-02 — Outdated comment.** `src/codec/session.h` 11–14 says the connector keeps no handle maps. It does (`connector.cpp` 274–296). The numbering matters for C-03.
- **O-03 — Test server.** `tests/opcsim` numbers handles from 1 and was only skimmed. Its callbacks are made without its group lock.
- **O-04 — Stop of the tunnel service.** Clients get no shutdown notice when the tunnel service itself stops (`host.cpp` 392–407); they see RPC errors. DA-009 covers only the real server's notice. Worth a decision.
- **O-05 — Decoding on the link's thread.** `facade.cpp` 164–173 decodes DATA_CHANGE on the link's thread and copies it twice. ADR-0016 and TC-307 moved the same work off the link's threads on the connector side.
- **O-06 — Server listing.** `connector.cpp` 1620–1650 starts one thread per LIST_SERVERS request, and `facade.cpp` 2479 opens a new channel for every listing.

## Checklist coverage (reviewer)

| Item | What was examined | Result |
|---|---|---|
| **COM rules** | Reference counting of all facade objects, enumerators, connection points, the factory and the connector's sink; QueryInterface identity and symmetry; out-parameters; CoTaskMem ownership on both sides; VARIANT handling; return codes against the citations | Reference counting and QueryInterface: nothing found. Findings: M-06 (exceptions), M-08, N-03, N-04, N-05, N-06 |
| **Apartments and threads** | Multi-threaded apartment on the facade's callback thread, the connector's session thread, the discovery thread and the host; CoInitializeEx / CoUninitialize pairing; locks around COM and network calls; lock order (registry → group → group link; record; session core) | Pairing correct (host start and stop run on one thread). No lock held across a COM or network call. No lock-order inversion. Findings: C-01 (job queue), M-07 (callback queue), O-05 |
| **Lifetime** | Group after server release; enumerators as snapshots; release during the rebuild; factory and lock counts; late callbacks after Unadvise; hung or dead real server | Groups and enumerators outlive their parents safely. After Unadvise, at most the one callback already in progress is delivered (acceptable). Findings: M-01, M-04, M-05, N-07, N-08, O-04 |
| **Link loss and replay** | Bad quality once; refusal of calls while down or not rebuilt; completion of outstanding calls; the rebuild; the connector's own reconnect to the real server | Bad quality is reported once per break. The facade refuses writes at once and queues nothing. Nothing is executed twice. Findings: C-01, C-03, M-02, M-03, M-10, N-10 |
| **Network input reaching COM** | Every decoder in `src/codec/session.cpp`; the facade's size checks before building arrays; the connector's use of decoded vectors | Counts are checked before allocation. Values and handles, types and handles, and errors and handles must match in number. Strings and blobs are limited. Nothing found. Related: C-02 (send results, not input), M-11 |
| **Registration and security** | Registry entries against the citation (5.1, 5.2); permission descriptors; process security; caller identity | Entries and permission bits correct. Findings: M-09 (suspected), O-01 |
| **Conformance** | Facade methods against `tests/citations/da-2.05a.md`; ADR-0021 to ADR-0024 as built | The cited return codes (AddGroup, AddItems, Read, Write, enumerators, CloneGroup, Refresh2, connection points, public groups) match by reading. Findings: M-08, N-01, N-02, N-05, N-06 |

## Closure

To be added by the author, finding by finding.
