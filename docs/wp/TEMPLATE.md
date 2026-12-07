# WP-x.y — <title>

- **Phase:** <n>. **Module:** M-nn (Part 2, 6.5). **Requirements closed:** <AREA-nnn …>.
- **Branch:** `wp/x.y-<short-name>`. **Model:** <Opus | Sonnet>. **Depends on:** <WP …>.

## Scope

<What is built, in plain words. What is not built.>

## Acceptance (Part 3, 3.x)

<Copied from the backlog row: the test cases TC-xxx / TB-xx that must pass.>

## Module sheet

<For product modules: inputs, processing, outputs, error conditions, handling, limits (every length and count from the network has a limit, NFR-004), threads and locks (no lock across a COM or network call), performance, tests. Extend the core table of Part 2, 6.6.>

## Expected results with citations

<For OPC behaviour: the citation file under `tests/citations/` (specification, version, clause or section, page). No specification text copied; never from memory.>

## Tests written first

| Test | Proves | Fails before implementation because |
|---|---|---|

## Files allowed to change

<List. A change outside it: stop and record why.>

## What needs the owner

<Lab runs, licences, costs, decisions. Each also goes to "Owner actions open" in docs/PROGRESS.md.>

## Sub-tasks

1. Brief (this file) and progress entry.
2. Tests first.
3. …
n. Full run (`build.cmd full`) reported verbatim; lab run if COM or the installer is touched; merge; progress updated.
