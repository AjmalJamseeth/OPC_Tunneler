# WP-4.2 — Configuration tool

- **Phase:** 4, under the owner exception ADR-0032. **Module:** M-13. **Requirement:** CFG-002; Part 2, 7.1.
- **Branch:** `wp/4.2-config-tool`. **Depends on:** WP-4.1.
- **Acceptance (Part 3, 3.5):**
  - runs on the oldest and newest targets;
  - shows the equivalent command for each action.

## What changes, in plain words

A windowed program, `spancom-cfg.exe` (ADR-0003), for engineers who prefer not to type commands. It has one tab per window of Part 2, 7.1. Every button builds a command of the command line (WP-4.1) and shows it in an "Equivalent command" box, which can be copied into a script. It then runs that same command and shows its answer. So the tool can never do something the command line cannot (CFG-003), and the two cannot drift apart.

## Design

1. **Action layer (`src/cfgtool/actions.*`, no windows):**
   - turns what was entered in a form into a command (a list of words);
   - writes it as text, quoted the way the Windows command prompt reads it;
   - reads the configuration and status file into the rows the Overview shows.

   All of this is tested without a screen.
2. **Windows (`src/cfgtool/ui.*`, plain Win32, no frameworks):**
   - a main window with a tab control;
   - per tab, the fields of Part 2, 7.1 and buttons;
   - at the bottom of every tab: the equivalent command and the answer.

   Only functions present on the oldest target are used: common controls version 5 and no newer window functions.
3. **Tabs:**

   | Tab | Content in this package | Later |
   |---|---|---|
   | Overview | Role, service state, links (state, peer, last error), exposures and remotes; Refresh | Session and item counts with the status items (WP-4.5) |
   | Role and service | Node name, role, log level; service install, start, stop, remove | Account test and firewall rule (WP-4.3) |
   | Pairing | Export (link, address, hours, file) and import (file, link name) | The guided wizard and link test (WP-4.3) |
   | Exposures | List; add (link, ProgID, read-write, buffer); remove; item rules | Discovered servers with pre-flight result (WP-4.3) |
   | Remote servers | List; add (link, server, local ProgID); remove | — |
   | Link settings | Per link: keep-alive, missed, time-out, reconnect, compression, address, port, allow-list; values outside range are refused with the range (by the command) | — |
   | Security | Authorised peers with fingerprints; revoke | Revoke closing the link at once (WP-4.4) |
   | Monitor, Diagnostics, Licence | Name the package that brings them | WP-4.10, WP-4.6 to WP-4.8, WP-5.1 |

4. **Self-test switch** `spancom-cfg --self-test --data <folder>`. It creates every tab without showing the window, fills each from the configuration, and ends with code 0 when all succeeded. This is how the tests, and the lab run on the oldest system, check that the windows build there.

## Tests

- `cfgtool.*` (written first):
  - command text and quoting;
  - every action's command is accepted by the command line and does what the form asked, against a temporary data folder;
  - the overview rows from a sample configuration and status file;
  - the self-test of the real program.
- **Lab (owner, with the open lab runs, ADR-0032 point 4):** start `spancom-cfg.exe` on the oldest system (Server 2008 SP2) and on a modern one; run `--self-test`, then open the tool and look at each tab.

## Sub-tasks

1. Brief, progress.
2. Tests, with an empty action layer and program (the tests fail).
3. Action layer and overview rows.
4. The windows and the self-test.
5. Full run in all builds, results, merge; lab item for the owner.

## Result

(filled in at the end)
