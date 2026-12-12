# ADR-0036 — Configuration changes while running: what applies at once, and how

- **Date:** 12 December 2026. **Work package:** WP-4.4. **Status:** *provisional*.

## Context

CFG-007 (Part 2, 4.7): "Changes that do not need a restart (exposures, rules, logging level) apply while running." The specification does not say how a running node learns of a change, what happens to sessions already open on an exposure whose rules change or which is removed, or which settings need a restart.

## Decision

1. **Noticing a change.** The service host compares the size and last-write time of `config.json` once per status interval (1 s by default) and reloads it when either differs. A file change notification is not used: it is not reliable for every way the file is replaced, and polling one file once a second costs nothing. The store's rules apply: an invalid file is refused and the running configuration stays (CFG-003); the error appears in the status file as `config_error`.
2. **Applied at once:** exposures (added, removed, changed) and the logging level.
3. **Open sessions on a removed or changed exposure are ended.** "Changed" means the server, the read-only flag or the item rules differ. The connector sends the session's client the OPC shutdown request (DA 2.05a, IOPCShutdown) with the reason "The tunnel's configuration for this server changed", then ends the session; the client's later calls fail. A client that connects again gets the new settings, or is refused if the exposure is gone. Rules are never changed under a running session, because items already added under the old read rule would go on delivering values the new rule forbids (SEC-007).
4. **Store-and-forward size** changes apply to sessions opened afterwards; ending sessions for a size change would lose the buffer it is meant to protect.
5. **Need a restart:** node name, role, service account, links and remotes. These change the node's identity, its listeners or its registrations with Windows. They are saved, the node runs on with the old values, and the status file shows `restart_needed` with the names of the changed settings.
6. Sessions on exposures that did not change are never touched.

## Alternatives considered

- **Change the rules of a running session in place.** Not taken: the read rule is applied when items are added; items already in a group would keep delivering values. Re-checking every item of every group on a change is possible but adds a path that is hard to test against every server; ending the session is simple, visible to the client, and safe.
- **Let sessions of a removed exposure run until the client closes them.** Not taken: an administrator who removes an exposure expects access to stop (SEC-005).
- **Apply links and remotes while running too.** Deferred: it means restarting listeners and re-registering COM classes while clients may hold them. A restart of the service does this already and is the documented step.

## Consequences

- Clients of a changed exposure see one shutdown request and must reconnect. OPC clients normally do this on a shutdown request.
- The tool shows "Restart the service" when `restart_needed` is set.

## Owner

For information. Say if a running session should instead keep going with its old rules until the client disconnects, or if links or remotes must apply without a restart.
