# ADR-0011 — Default port 4855

- **Date:** 8 December 2026. **Work package:** WP-1.2. **Status:** accepted (owner, 8 December 2026).

## Context

NET-001: "The default port number is chosen in WP-1.2 after checking the IANA registry." A link whose `port` is 0 in the configuration uses the default.

## Decision

The default TCP port is **4855**. It is defined once, as `spancom::config::kDefaultPort`.

## Evidence

- Source: the IANA "Service Name and Transport Protocol Port Number Registry", CSV form (`service-names-port-numbers.csv`), downloaded on 8 December 2026. It has 15 594 lines.
- Line 9252 of that file reads `,4852-4866,,Unassigned,,,,,,,,`. Port 4855 is inside that unassigned range and has no entry of its own.
- Nearby assignments, for orientation: 4840 is OPC UA (TCP and UDP); 4843 is OPC UA over TLS; 4841, 4842 and 4844 to 4850 belong to other services. 4855 is close to the OPC UA numbers that engineers already know, and does not collide with them.
- It lies in the registered range (1024–49151), not the dynamic range (49152–65535), so Windows never hands it out as a temporary client port.

## Alternatives considered

- **4840 or 4843.** Assigned to OPC UA. Using them would confuse firewalls, scanners and engineers.
- **A number in the dynamic range (for example 48400).** These are free in the registry, but Windows can use them for outgoing connections. On a busy server that could make the port unavailable at the moment the service starts.
- **Asking IANA for an assignment.** Possible and free, but it is a publication outside the repository, so it is the owner's decision. The product does not depend on it.

## Consequences

- Firewall instructions (CFG-005), the manual and the pairing file name the default port.
- "Unassigned" can change: someone may register 4855 later. Every link can set its own port, so a collision at a site is solved by configuration.

## Owner

Informed in `docs/PROGRESS.md`. To decide when convenient: keep 4855; and whether to apply to IANA for a formal assignment, which is free and leaves the repository.

**Decided, 8 December 2026:** the owner agreed port 4855 and decided not to apply to IANA for now (`docs/adr/OWNER-REPLY-2026-12-08.md`, item 2).

## Addendum — empty allow-list (owner decision, 8 December 2026)

WP-1.2 chose, provisionally, that an empty allow-list on a listening link admits any source address. The owner decided the opposite: every partner address must be listed, and **an empty allow-list admits no source address** (`docs/adr/OWNER-REPLY-2026-12-08.md`, item 3).

Implemented in the fix package `fix/allow-list-empty-admits-nobody`:

- **Behaviour:** `net::AllowList::admits` admits nothing when the list is empty.
- **The reason is given in plain words, "allow-list empty: no partner can connect":**
  - the listener refuses with this reason (audit hook, R-13);
  - the link shows it as its last error in the status, so the overview can show it;
  - an empty allow-list stays a valid configuration: the link simply admits nobody until a partner's address is listed.
- **Tests:**
  - `core.net_address`'s empty-list check was changed as the owner instructed, with a reference to the decision;
  - new tests: `transport.empty_allow_list_admits_nobody` and `link.empty_allow_list_shown_in_status`;
  - the test set-ups that listen now list the loopback addresses.

Full run of the fix package (`build.cmd full`, 9 December 2026): `100% tests passed, 0 tests failed out of 227` in the legacy, modern and AddressSanitizer builds; both static-analysis builds clean; `ALL STEPS PASSED (full)`.
