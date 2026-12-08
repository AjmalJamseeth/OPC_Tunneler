# ADR-0011 — Default port 4855

- **Date:** 8 December 2026. **Work package:** WP-1.2. **Status:** *provisional*.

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
