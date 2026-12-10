# WP-2.13 — Independent review of COM semantics, threading and lifetime rules

- **Phase:** 2, under the owner exception ADR-0018. **Modules:** M-06 (facade), M-07 (connector), M-05 meeting point (`src/codec/session.*`), M-08 discovery, the service host (`src/service/*`), and the test simulation server (`tests/opcsim`). **Requirements:** none new; checks DA-001 to DA-010 as built for DA 2.05a, TUN-001 to TUN-006, REL-002, REL-004, NFR-004, SEC-008, SEC-009 against the code.
- **Branch:** `wp/2.13-review`. **Model:** Fable, fresh context (Part 3, 3.2, backlog row 2.13): a reviewer who did not write the code. **Depends on:** WP-2.12.

## Scope

1. **Independent review** by a fresh-context reviewer (a separate agent on the Fable model, with no part in writing the code). It reads the specification (Part 2, 5.1 to 5.4, the COM mapping, and 6.6 threads), the coding rules of CLAUDE.md, the decision records ADR-0018 to ADR-0024, the DA 2.05a citations in `tests/citations/`, and the Phase 2 source, and reports findings with:
   - a severity: **critical** (data integrity or safety broken: a write executed twice, a write queued across a link break, a crash a client can provoke); **major** (requirement not met, a crash, a deadlock, a leak, a COM rule broken); **minor** (robustness or clarity); **note**;
   - the place (file and line);
   - the reason;
   - a proposed fix or test.
2. **Checklist the reviewer must cover:**
   - **COM rules:** reference counting (AddRef/Release balance, QueryInterface identity and symmetry, IUnknown identity), out-parameter rules (set to null on failure, caller frees with CoTaskMemFree, partial results with S_FALSE), [in,out] arrays, BSTR and VARIANT ownership, no exception crossing a COM boundary, return codes as DA 2.05a lists them.
   - **Apartments and threads:** the facade's multi-threaded apartment; callbacks on the client's own callback thread; marshalling of sinks; the connector's one COM thread per session; CoInitializeEx / CoUninitialize pairing; no lock held across a COM or network call; lock order.
   - **Lifetime:** server, group and enumerator objects outliving their parent, or a client releasing in an odd order; release after shutdown; the class factory and server lock counts; the service staying alive while clients hold objects; late callbacks after a client unadvised or released; the connector's handling of a hung or dead real server.
   - **Link loss and replay:** bad quality once, writes refused at once and never queued (REL-004), session replay without duplicate handles (TC-401 to TC-408).
   - **Network input reaching COM:** every count and length from AJTP checked before allocation and before it becomes a COM array (NFR-004).
   - **Registration and security:** local-only launch and access permissions (SEC-009), the caller identity for the audit (SEC-008).
   - **Conformance:** behaviour against DA 2.05a as cited, and against the test cases TC-301 to TC-315 and TC-401 to TC-408.
3. **Closing the findings** (this session, after the review): each finding is fixed with a test that fails before the fix, or recorded with a reason (accepted, deferred to a named work package, or a decision record). Results go into `docs/reviews/WP-2.13-review.md`.
4. **Gate G-3 summary** in the progress file. G-3 needs TC-315 clean (done in WP-2.12, one-hour run listed for the owner) and this review closed.

## Acceptance (Part 3, 3.3)

"Findings closed or recorded."

## Files allowed to change

`docs/reviews/**`, `docs/wp/WP-2.13.md`, `docs/PROGRESS.md`, `docs/adr/**`. To close findings: the Phase 2 product source and its tests, and the test simulation server, each change listed in the review record.

## What needs the owner

Nothing for the review itself.

## Sub-tasks

1. Brief (this file) and progress entry.
2. Independent review; findings recorded in `docs/reviews/WP-2.13-review.md`.
3. Findings closed (fixes with tests, or recorded reasons); one commit per finding or small group.
4. Full run (`build.cmd full`) reported verbatim; merge; progress and gate G-3 summary.

## Result (10 December 2026)

- **Review:** 3 critical, 11 major, 10 minor, 6 notes (`docs/reviews/WP-2.13-review.md`). The reviewer judged reference counting, QueryInterface, the network-input limits and the facade's refusal of writes during a link break sound.
- **Closure:**
  - fixed with tests: C-01 to C-03, M-01, M-02, M-03, M-05, M-07 (in part), M-08, M-10;
  - fixed, verified by reading (no hook to provoke them): M-04, M-06, M-11, N-03, N-07, N-10;
  - deferred with a reason: M-09 (owner lab check first), N-08 (service host);
  - recorded for a named later package: N-01, N-02, N-05, O-01, O-05.
  - ADR-0025 (*provisional*): a write is never carried out late on the plant side.
- **Against the old code**, the four new facade tests all failed. Corrections to new tests, and the one real fault caught by TC-309, are disclosed in the review record. No existing test was changed.
- **TC-315, one hour**, repeated on the merged WP-2.12 code: `TC-315 (60 minutes): 2206 scripts of 1000 operations, 2019283 result lines, 0 differences`. Two server starts needed a second attempt, both logged.

`build.cmd full`, at the merge:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 275
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 275
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 275
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

**Gate G-3:** the equality run TC-315 is clean and review 2.13 is closed or recorded, so G-3 is passed. Under the plan Phases 3 and 4 may follow. Gates G-1 and G-2 are still open (lab runs, 24-hour fuzz), and the owner exception ADR-0018 covers Phase 2 only, so Phase 3 waits for the owner's word.
