# WP-1.9 — Independent review of protocol and security (design and code)

- **Phase:** 1. **Modules:** M-02, M-03, M-04, M-05, M-09 (everything built in Phase 1). **Requirements:** none new; checks NET-*, SEC-001 to SEC-004, SEC-010, REL-001, REL-003, REL-004, NFR-002 to NFR-004, CFG-001 against the code.
- **Branch:** `wp/1.9-review`. **Model:** Fable, fresh context (Part 3, 3.2): a reviewer who did not write the code. **Depends on:** WP-1.8.

## Scope

1. **Independent review** by a fresh-context reviewer (a separate agent on the Fable model, with no part in writing the code). It reads the specification (Part 2, 5.5 to 5.9 and 6.6), the coding rules of CLAUDE.md, the decision records, the protocol description and the Phase 1 source, and reports findings with:
   - a severity: **critical** (security or data integrity broken); **major** (requirement not met, a crash, or a lock or resource defect); **minor** (robustness or clarity); **note**;
   - the place (file and line);
   - the reason;
   - a proposed fix or test.
2. **Checklist the reviewer must cover:**
   - **Coding rules:** no raw owning pointers; no lock held across a network or COM call; every length and count from the network checked against a limit before allocating; writes never queued during a link break; only Windows functions present on Vista / Server 2008; no exceptions across module boundaries.
   - **TLS:** the policy (versions, suites, groups, signatures); pinning and the verify callback; renegotiation and tickets; the handshake time-out; the close-notify and truncation behaviour.
   - **Pairing:** token entropy, storage (hash only), single use, expiry, constant-time comparison; the enrolment state machine; revoke.
   - **Secrets at rest:** data protection and the access list; atomic writes; wiping key material in memory.
   - **Protocol robustness:** frame and message decoders; compression; credit accounting; request table; sequence numbers; replacement of connections.
   - **Concurrency:** lock order; callbacks after close; lifetimes of objects captured by callbacks; races around close and abort; timer cancellation.
   - **Conformance:** behaviour against Part 2, 5.5 and 5.6, and against the test cases TC-101 to TC-114 and TC-201 to TC-207.
3. **Closing the findings** (this session, after the review): each finding is either fixed with a test that fails before the fix, or recorded with a reason (accepted, deferred to a named work package, or a decision record). Results go into `docs/reviews/WP-1.9-review.md`.
4. **Gate G-1 summary** in the progress file. The gate needs the protocol suite clean (done), the 24-hour fuzz run (owner action) and this review closed.

## Acceptance (Part 3, 3.2)

"Findings closed or recorded."

## Files allowed to change

`docs/reviews/**`, `docs/wp/WP-1.9.md`, `docs/PROGRESS.md`. To close findings: the product source of Phase 1 and its tests, each change listed in the review record.

## What needs the owner

Nothing for the review itself. Gate G-1 still needs the 24-hour fuzz run (already under "Owner actions open").

## Sub-tasks

1. Brief (this file) and progress entry.
2. Independent review; findings recorded in `docs/reviews/WP-1.9-review.md`.
3. Findings closed (fixes with tests, or recorded reasons).
4. Full run (`build.cmd full`) reported verbatim; merge; progress and gate G-1 summary.

## Result (8 December 2026)

**Review:** 0 critical, 7 major, 7 minor, 2 notes (`docs/reviews/WP-1.9-review.md`). The reviewer judged the security design sound: no way was found past TLS, to enrol without a valid token, to reuse a token, or to queue a write across a link break.

**Closure:**
- R-01 to R-14 are fixed. Each fix has a new test, which failed before the fix wherever it could be run against the old code. Three tests needed a new hook or handler and could not be run against the old code, as the record says.
- The parts not taken (one each in R-06, R-07, R-08 and R-11) are recorded with a reason or a later work package.
- R-15 and R-16 (notes) are handled. Three provisional decision records were added: ADR-0015, ADR-0016 and ADR-0017.

**Test changes, disclosed:**
- No existing test was changed.
- One fix was withdrawn because it would have needed a test change: shortening the enrolment grace period, which is now ADR-0015, for the owner.
- The new R-04 test got a check on `accept` that the static analysis asked for.

`build.cmd full`, after the last change:

```
===== legacy: configure, build, test
100% tests passed, 0 tests failed out of 216
===== modern: configure, build, test
100% tests passed, 0 tests failed out of 216
===== modern-asan: configure, build, test
100% tests passed, 0 tests failed out of 216
===== legacy-analyze: static analysis build
===== modern-analyze: static analysis build
ALL STEPS PASSED (full)
```

An earlier full run had passed every test but stopped in the static analysis on two warnings:
- the unchecked result of `DeleteTimerQueueTimer` (C6031) in the new close linger;
- an unchecked `accept` (C28193) in the new R-04 test.

Both were fixed and the full run repeated, with the result above.

**Gate G-1:**
- The protocol suite is clean, and this review is closed.
- The 24-hour fuzz run (TC-114) is the one open item. It is an owner action.
- Under ADR-0009, G-1 also waits for the legacy lab runs of WP-0.2 and WP-0.5.
