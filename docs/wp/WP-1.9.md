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
