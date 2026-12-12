# WP-5.2 — Installer for both builds

- **Phase:** 5, under the owner exception ADR-0043. **Module:** M-15 (installer). **Requirements:** PLT-006 (silent switches, clean uninstall that keeps the configuration on request, portable mode), CFG-009 (the installer accepts a configuration file), PLT-008 (signing; the certificate is the owner's purchase, ADR-0007), SEC-009 (the installer explains how to close remote DCOM).
- **Branch:** `wp/5.2-installer`. **Depends on:** WP-4.2.
- **Acceptance (Part 3, 3.6):** TC-603: install, upgrade, uninstall, silent with configuration, portable: works on every target; uninstall leaves nothing except what the user chose to keep.

## What changes, in plain words

1. **One setup program per build**: `spancom-setup-<version>-legacy-x86.exe` and `spancom-setup-<version>-modern-x64.exe`. Each carries the programs of its build (the service and command line `spancom.exe`, the tool `spancom-cfg.exe`, for the modern build the 32-bit helper), the licence texts of the third-party code, and later the manuals.
2. **Install** (as administrator): files to `C:\Program Files\SpanCOM OPC Tunneler` (or a folder you choose), the Windows service registered, an entry in "Programs and Features", a Start-menu entry for the tool. With a configuration file (`/CONFIG=<file>`), it is checked and imported, and the service starts.
3. **Silent**: `/S` asks nothing; `/D=<folder>`, `/CONFIG=<file>`, `/ACCOUNT=` as for `spancom service install`, `/NOSERVICE`. The exit code says what happened (0 done, 1 failed, 2 wrong switches, 3 restart of Windows needed).
4. **Upgrade**: the same program over an older version stops the service, replaces the programs, starts it again. Configuration, identity, licence, logs and buffers are not touched.
5. **Uninstall** (Programs and Features, or `spancom-setup.exe /uninstall [/S] [/KEEPDATA]`): stops and removes the service and the OPC server registrations, removes the programs and the entries. The data folder (configuration, identity, licence, logs) is removed unless you keep it: the window asks (default "keep"); silently it is kept only with `/KEEPDATA`.
6. **Portable**: `/PORTABLE /D=<folder>` only unpacks the programs: no service, no registry entries. `spancom service install` and `spancom service remove` from that folder add and remove the service (PLT-006 "the service executable installs and removes itself").
7. **OPC server registrations:** a service registers the client side's OPC servers for the whole computer and keeps them after a stop (so that COM can start it, TC-302). `spancom service remove` now also removes the registrations it recorded in `data\registered.txt`, so an uninstall leaves no OPC server entries behind.
8. **Signing**: until the certificate is bought, the setup programs are unsigned and the release notes list the SHA-256 of each file (ADR-0007). The signing step is prepared (`installer\sign.cmd`), to run on the build laptop with the certificate.

Decision: ADR-0045 (*provisional*): the setup program is written in the project's own C++ with the existing toolset, not with NSIS (the specification's candidate, marked [confirm]): no new tool or third-party code, runs on every target of its build, testable by the test runner without administrator rights; and the keep-data rule of point 5.

## Tests (written first)

- `setup.payload_round_trip`: the payload built into the setup program lists every file of its build, and unpacks byte-identical.
- `setup.install_into_folder` (test mode: registry entries under the current user, no service): files, uninstall entry, start-menu entry.
- `setup.silent_with_configuration`: `/S /CONFIG=` imports and validates; a broken file fails with code 1 and installs nothing.
- `setup.upgrade_keeps_data`: an older install with data; the new one replaces the programs; data untouched; version in the entry updated.
- `setup.uninstall_leaves_nothing` and `setup.uninstall_keeps_data`: TC-603's "nothing except what the user chose to keep", checked by listing the folder, the data folder and the registry entries.
- `setup.portable`: files only, no registry entry.
- `setup.switches`: wrong switches answer 2 with the usage.
- `service.remove_recorded_registrations`: registrations recorded in `registered.txt` (current-user scope in the test) are removed.
- `manual.setup_as_administrator`: the real install with the service, in `tests/service/run-as-service.cmd`; and the lab run on the oldest and newest targets (owner).

## Sub-tasks

1. Brief, ADR-0045, progress.
2. Setup library with empty functions, packing tool, setup program skeleton; tests (they fail).
3. Payload: packing, embedding, reading back.
4. Install, upgrade, uninstall, portable; switches and exit codes.
5. Registrations removed with the service; administrator test and lab script; signing script.
6. Full run, analysis, result, merge, progress.

## Record

- **Sub-task 2, tests before the code** (modern build, empty functions; the setup program already carries its 3.9 MB payload): `17% tests passed, 10 tests failed out of 12`. The two that passed are the PE checks of the new test program; every `setup.*` test and `service.remove_recorded_registrations` failed.
- **Sub-tasks 3 and 4, payload, install, upgrade, uninstall, portable** (committed together, with the registration removal of sub-task 5): setup tests and `service.remove_recorded_registrations` `100% tests passed, 0 tests failed out of 10`. On the first run three failed: the setup program did not create the data folder, so importing a configuration on a first install failed ("cannot create …\data\config.json.tmp … The system cannot find the path specified"); a real first install would have failed the same way. The setup program now creates the data folder. TC-603 output (paths shortened):
  ```
  installing version 0.1.0 into %TEMP%\…-prog
  5 file(s) written
  spancom config import --file "…\site.json" --data "…-data" -> 0
  done
  removing SpanCOM OPC Tunneler from %TEMP%\…-prog
  removed: %TEMP%\…-data
  done
  program folder gone, data folder gone, entry gone, menu entry gone
  ```
- **Sub-task 5, administrator test, lab script, release script:** `manual.setup_as_administrator` (in `tests/service/run-as-service.cmd`) installs with a configuration, checks the machine entry and the running service, upgrades, uninstalls and checks that service, entry, programs and data are gone; it refuses to touch a computer where the product is installed. Run without administrator rights it fails as intended (the silent setup refuses: "administrator rights are needed"). `tests/lab/wp-5.2/run-tc603.cmd` runs TC-603 on a target computer and writes `tc603.log`; it needs administrator rights and has not been run yet (owner action). `installer/make-release.cmd` names the two setup programs by version and build, signs them when a certificate is configured, and writes `dist\SHA256SUMS.txt`.
