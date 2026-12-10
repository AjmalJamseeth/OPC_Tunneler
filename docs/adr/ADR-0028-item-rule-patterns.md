# ADR-0028 — Item rule patterns: syntax and evaluation

- **Date:** 10 December 2026. **Work package:** WP-3.1. **Status:** *provisional*.

## Context

SEC-007 asks for "allow and deny patterns for browse, read and write separately", and says that a write to an item with no write rule is refused when rules exist. The specification does not say how a pattern is written. The configuration (WP-1.1) already holds three lists of strings per exposure: `rules.browse`, `rules.read` and `rules.write`.

## Decision

- **Wildcards:** `*` stands for any run of characters, including none; `?` stands for exactly one character. Every other character stands for itself.
- **Deny:** a pattern that starts with `!` is a deny pattern (`!Plant.Breaker*`). To match a literal `!` at the start, there is no escape in R1; no OPC item ID seen so far starts with one.
- **Case:** matching ignores upper and lower case. Many OPC servers treat item IDs without regard to case, and a deny pattern must not be dodged by writing `plant.breaker1` instead of `Plant.Breaker1`.
- **Evaluation for one operation:**
  - no `rules` object on the exposure: everything is allowed (rules are optional);
  - with rules: an item is allowed when it matches at least one allow pattern in that operation's list and no deny pattern in it;
  - an empty or missing list allows nothing;
  - so `["*", "!Plant.Breaker*"]` means "everything except the breakers", and `["!X"]` alone allows nothing.
- **Matching** takes at most the product of the two lengths (pattern and item ID), never the exponential time of naive backtracking, so a long pattern with many `*` cannot slow the service. The configuration limits patterns to 1024 characters.

## Alternatives considered

- **Regular expressions:** more powerful, but easy to get wrong in a security rule, and expensive to match safely.
- **Case-sensitive matching:** exact for servers that distinguish case. But a deny rule could then be dodged on the many servers that do not, which is the more dangerous mistake.
- **Deny lists separate from allow lists:** clearer to read, but the configuration format of WP-1.1 (already in use) has one list per operation.

## Owner

Please confirm the syntax, or say how your site writes such rules today. It is easy to change before the configuration tool (WP-4.2) shows it.
