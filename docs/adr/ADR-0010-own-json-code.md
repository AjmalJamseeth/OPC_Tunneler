# ADR-0010 — Own JSON reader and writer instead of a third-party library

- **Date:** 8 December 2026. **Work package:** WP-1.1. **Status:** *provisional*.

## Context

Part 2, 6.2 lists "a header-only C++11 parser (MIT) [confirm]" as the candidate for JSON. CFG-001 asks that an invalid configuration be refused "with the line and the reason". The configuration file is also the place where a misspelt key could silently switch off a safety setting, such as `read_only`.

## Decision

The product uses its own JSON code (`src/core/json.h`, about 600 lines): strict RFC 8259 with no comments and no trailing commas. Duplicate keys and invalid UTF-8 are refused. Nesting depth, string length, array and object sizes and document size are limited. Every value carries its line and column. The configuration layer refuses unknown keys.

## Evidence

The JSON tests (`core.json_*`, 14 tests) and configuration tests (`core.config_*`, 12 tests) pass in both builds. The cases follow RFC 8259, sections 2 and 4 to 8.

## Alternatives considered

- **A widely used header-only C++ library under MIT.** Allowed by the licence rule. Not taken for these reasons:
  - The common choices report errors by byte offset rather than by line.
  - By default they accept duplicate keys, with the last one winning, which hides mistakes.
  - They signal errors with exceptions, which our code keeps away from module boundaries.
  - They are large (tens of thousands of lines) for a few hundred lines of use.
  - Each one would add another entry to the third-party register and another licence to carry.
- **A small C parser such as a single-file tokenizer.** It gives positions but no tree, no writer and no UTF-8 checking, so most of the code would be written anyway.

## Consequences

- No new third-party component; `third_party/README.md` is unchanged.
- The JSON code is ours to maintain. It is not on the network path (the protocol uses the binary codec of WP-1.4), and its input is a local file written by an administrator or by our own tools.
- If a later package needs JSON from the network (INT-003, R3), the limits above already apply and the code will be included in the fuzzing of that package.

## Owner

Told in `docs/PROGRESS.md`. No decision needed; reversible by swapping the implementation behind `json.h`.
