# WP-5.1 — Licence file, feature flags, trial session

- **Phase:** 5, under the owner exception ADR-0043. **Module:** M-14 (licence), used by M-01 (service host), M-07 (connector), M-06 (status item), M-12 (command line), M-13 (tool), M-11 (support bundle). **Requirements:** LIC-001, LIC-002, LIC-003; DGN-001 (the `LicenceState` item).
- **Branch:** `wp/5.1-licence`. **Depends on:** WP-2.11.
- **Acceptance (Part 3, 3.6):** TC-601 (valid, altered and expired files: accepted; refused; refused with the reason) and TC-602 (no licence: full function for the session time, then links close with a clear message).

## What changes, in plain words

1. **A licence is a small text file** the owner signs on his own computer. It names the customer, the features (DA for now), the two nodes of the tunnel pair (by the fingerprint pairing already shows) and the expiry date. The product only checks the signature with the public key built into it; nothing goes over the internet.
2. **`spancom licence load <file>`** checks the file against this node and refuses a bad one with the reason ("the signature does not match: the file was changed after signing", "expired on 2026-11-30", "this licence is for other nodes"). A good one is installed and the running service takes it up within a second.
3. **Without a licence** the tunnel works fully for 2 hours from the service start. Then each link no licence covers stops, and the status, the `_SpanCOM.LicenceState` item, the log and the audit log say why and what to do. Restarting the service starts a new trial session.
4. **Feature flags:** a licence without DA does not carry DA sessions (the connector answers "not licensed"; the client side does not offer the remote servers).
5. **`spancom licence show`**, the tool's Licence tab and the overview show the state; the support bundle includes it.
6. **Keys:** a test key until the owner gives his public key. A build that trusts the test key says so everywhere, and a release build refuses it. The signing tool `spancom-licence-tool` is built with the tests and never installed.

Decision: ADR-0044 (*provisional*).

## Tests (written first)

- `licence.valid_accepted`, `licence.altered_refused`, `licence.expired_refused_with_reason` (TC-601), `licence.other_node_refused`, `licence.other_key_refused`, `licence.format_limits` (missing and repeated fields, bad header, size, bad signature text), `licence.windows_line_ends`, `licence.feature_flags` (LIC-003; unknown names ignored), `licence.trial_state` (state and text over time; covered links), `licence.expiry_warning`.
- `connector.not_licensed_refused`: an OPEN on an exposure is answered `TUNNEL_E_NOT_LICENSED` when DA is not licensed, and opens when it is.
- `service.tc601_licence_states`: a host with a valid licence shows "licensed"; an altered file shows "invalid" with the reason and the trial; an expired one the expiry date.
- `service.tc602_trial_ends_links` (acceptance): two nodes, no licence, trial of 6 s on the client side: a client reads through the tunnel during the trial; after it the link is stopped, the status names the trial and the next step, `_SpanCOM.LicenceState` says "trial ended", the audit log has the record; a restarted node works again.
- `service.licence_covers_pair`: both nodes with a pair licence and a trial of 3 s: the link is still up after 6 s.
- `cli.licence_show_and_load`: show without a licence; load of an altered file refused with the reason (code 1) and nothing installed; load of a valid file installed (code 0); show prints licensee, features, nodes, expiry and the test-key warning.
- `cfgtool.licence_rows`: overview and Licence tab rows from the licence and the status file.
- `support.bundle_has_no_secrets` (extended): the bundle has `licence.txt`, and the test key's private half appears nowhere.
- `cli.later_packages_answer_code_3` changes: `licence show` and `licence load` are no longer "later" (spec-driven change, recorded).

## Sub-tasks

1. Brief, ADR-0043, ADR-0044, progress.
2. Signing tool and test key; licence module with empty functions; tests (they fail).
3. Licence module: format, signature, expiry, nodes, flags, trial.
4. Host, connector, facade item: trial timer, links stopped, flags, status.
5. Command line, tool, support bundle.
6. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions): `28% tests passed, 18 tests failed out of 25`. The seven that passed: `service.tc601_licence_states`, `service.licence_covers_pair` and `service.licence_without_da_refused` took their "this build trusts another key" path because the test key did not exist yet (they run in full from sub-task 3); the other four are older tests in the selection that this package does not change in substance. `licence.format_limits` ended with 0xC0000409 on the empty functions' results.
- **Test helper fix:** `Child::ctrl_break` in `tests/service/test_service.cpp` sent Ctrl+Break to process 0 when the child had never started, which reaches every process of the console and ended the test run itself. It now sends only to a started child. No test expectation changed.
- **Sub-task 3, licence module** (modern build): `100% tests passed, 0 tests failed out of 12` (`licence.*`). The test key was made with `spancom-licence-tool keygen` and is in `tests/licence/test-signing-key.txt`, marked as a test key; `SPANCOM_LICENCE_PUBLIC_KEY` is empty by default, which means the test key, and a release configuration refuses it. Sample reasons:
  ```
  licensee changed: the signature does not match: the file was changed after it was signed, or it was signed with another key
  expired: the licence expired on 2026-11-30
  other node: this licence is for other nodes (this node's fingerprint bbbb…1111 is not listed)
  "format" is missing
  this licence uses format 2, newer than this product understands: update the product
  line 10 comes after the signature, which does not cover it
  ```
- **Sub-task 4, host, connector, status item** (modern build): service, connector and status-item tests `100% tests passed, 0 tests failed out of 44`. TC-602 output:
  ```
  during the trial: status S_OK, LicenceState "trial: 6 s left", status file "trial: 6 s left"
  link stopped after 7187 ms
  last_error: The trial session ended after 8 s: this link is not covered by a licence. Load a licence (spancom licence load <file>) and restart the service, or restart the service for a new trial session.
  LicenceState after: "trial ended"
  after a restart: link up, licence trial
  ```
  Two corrections to new tests before they had ever passed: (1) `service.tc601_licence_states` compared the status file's `test_key` with the string "true", but the test helper returns a JSON value with its line end; it now checks the start of the text. (2) `service.tc602_trial_ends_links` added its OPC group for the `LicenceState` item after the link had stopped; adding a group needs the link (the status items keep answering in groups that exist, WP-4.5). The group is now added during the trial and read again after it. Neither change touches what the product must do.
- **Sub-task 5, command line, tool, support bundle** (modern build): command-line, tool and support tests `100% tests passed, 0 tests failed out of 33`. One older test changed with this package, as the brief foresaw for `cli.later_packages_answer_code_3`: `cli.program_exit_codes` used `licence show` as its example of a command answering 3 ("later package"); that command now exists, so the line checks that it answers 0. No command answers 3 any more; the code stays reserved. Output of `cli.licence_show_and_load` (abridged):
  ```
  spancom licence show -> 0
    | Licence:    no licence installed: the service runs a 2 h trial session from each start
    | Warning:    test licence key: not for release
    | This node:  5cf40044…5585 (give this fingerprint when ordering a licence)
  spancom licence load …\order.lic -> 1
    | failed: the licence is refused: the signature does not match: the file was changed after it was signed, or it was signed with another key. The installed licence, if any, is kept.
  spancom licence load …\order.lic -> 1
    | failed: the licence is refused: the licence expired on 2020-01-31. The installed licence, if any, is kept.
  spancom licence load …\order.lic -> 0
    | licence installed: …\licence.lic
  ```
- **Sub-task 6, full run, first attempt:** modern-com32 `100% tests passed, 0 tests failed out of 7`; legacy `99% tests passed, 1 tests failed out of 389`:
  ```
  link.tc108_reconnect_timing
    gap 4: 1381 ms (nominal 1600 ms, band 1280..2020)
    gap 5: 2180 ms (nominal 1600 ms, band 1280..2020)  OUTSIDE
  ```
  The link code is not changed by this package. Run again on its own straight after, three times: `100% tests passed, 0 tests failed out of 2` (with `link.tc108_policy_bands`), all three repeats passed. The run stops at the first failure, so it was started again in full.
- **Sub-task 6, full run** (`build.cmd full`, second attempt):
  ```
  modern-com32:  100% tests passed, 0 tests failed out of 7
  legacy:        100% tests passed, 0 tests failed out of 389
  modern:        100% tests passed, 0 tests failed out of 389
  modern-asan:   100% tests passed, 0 tests failed out of 389
  ALL STEPS PASSED (full)
  ```

## Result

Done. LIC-001 to LIC-003 hold; TC-601 and TC-602 pass. Decisions ADR-0043 (owner) and ADR-0044 (*provisional*). Until the owner gives his public key, builds trust the test key and say so.
