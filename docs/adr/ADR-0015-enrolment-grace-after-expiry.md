# ADR-0015 — An expired enrolment keeps TLS open for unknown certificates for a day

- **Date:** 8 December 2026. **Work package:** WP-1.6 (behaviour), recorded in WP-1.9 (review note R-15). **Status:** *provisional*.

## Context

Part 2, 5.5, step 2: an unknown certificate is accepted "only together with a valid enrolment token". TC-205 requires that a token that expires at the exporter before it is used is "refused with the reason".

To give that reason, the exporter must let the unknown certificate complete TLS. Only then can it read ENROL and answer `enrol.expired`. WP-1.6 therefore keeps an expired, unused token listed for 24 hours (`EnrolmentStore::open_for`), and during that time any certificate may complete TLS on that link. The independent review (WP-1.9, R-15) pointed out that this is a deviation from step 2 that no decision record covered.

## Decision

The behaviour of WP-1.6 stays as it is for now.

- For 24 hours after an unused token expires, an unknown certificate may complete TLS on that link.
- Such a connection can do nothing but present a token. Every token is refused: the expired one with `enrol.expired`, any other with `enrol.invalid` or `enrol.used`.
- Every failed enrolment is reported as refused (R-13), so it reaches the audit log from WP-3.2.

## Evidence

- `security.enrolment_once_and_expiry` asserts the 24-hour window.
- `pairing.tc205_expired_at_exporter` asserts the reason reaches the importer.
- The review found no way for a token to succeed during the window.

## Alternatives considered

- **Close at expiry.** This meets step 2 to the letter, but a late importer is then refused in TLS without a reason, against the wording of TC-205.
- **Shorten the window to 1 hour (recommended).** The importer already refuses an expired pairing file itself, and the file carries the same expiry time. So the exporter-side reason is only needed for a file that expired in transit, or for a small clock difference between the nodes, and an hour covers both. It was not done in WP-1.9, because it changes the expected result of an existing test, and that needs the owner's agreement.

## Consequences

The window lengthens the exposure of the robustness items R-02 and R-08 (both now fixed) from the enrolment period to that period plus a day.

## Owner

A deviation from Part 2, 5.5, step 2, so it needs your decision:

- **(a)** keep 24 hours;
- **(b)** shorten to 1 hour (recommended);
- **(c)** close at expiry, accepting that a late importer gets no reason.

Not urgent: no Phase 1 or Phase 2 work depends on it.
