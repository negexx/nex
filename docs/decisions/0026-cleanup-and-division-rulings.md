# 0026. Rulings on the order of cleanup and on division

- Status: accepted (by the owner on 26 December 2026)
- Date: 2026-12-26

## Context

The reference did not say in which order the parts of one value are cleaned, where a reassigned `var` stands in the cleanup order, or what `/` and `%` do for a signed minimum and `-1`. Lowering needs each answer. The owner decided the first three rows below on 24 December 2026 ([spec](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-9-lowering.md#spec)).

## Decision

| Question | Ruling | By |
|---|---|---|
| Parts of one value | Cleaned in reverse: fields in reverse declaration order, elements from the last to the first | owner (decision 4) |
| A reassigned `var` | Keeps the cleanup position of its first initialization | owner (decision 5) |
| A signed minimum divided by `-1` | `/` traps; `%` of that pair is `0` | owner (decision 6) |
| A case with more than one payload | The payloads are cleaned from the last to the first | assumption, as decision 4 names no payloads; the owner accepted it with this record on 26 December 2026 |

A `Buffer` is cleaned after its elements. The [reference](../reference.md#cleanup-order) and its [trap table](../reference.md#traps-and-runtime-failure) say all four.

## Consequences

One order for every kind of part, and no hardware division fault is visible as anything but a specified trap or result. A backend must test for the pair `minimum`, `-1` before it divides. A change of the ruling on payloads would change only the interpreter's drop order, the cleanup of the native backend and one line of the reference.
