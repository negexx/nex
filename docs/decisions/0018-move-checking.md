# 0018 · Move checking

**Accepted** by the owner on 22 December 2026 · Slice 8, pull request 1.

This record fixes the decisions that the move checker took inside the approved [spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-22-slice-8-ownership.md) and [ADR 0017](0017-slice-8-rulings.md). The code is in `compiler/analysis/ownership/`. It reports NX0203, NX0210 and NX0211 and tracks no loans. At that time there was no code generation. Nothing here is a benchmark.

Amended by [ADR 0055](0055-field-moves-and-replace.md): a state for each moved field, and [ADR 0056](0056-match-payload-modes.md): pattern bindings. Both are implemented.

## Context

The [control-flow graphs](0015-control-flow-form.md) give the order of every move and use. The checker has to find the uses that a move reaches, across branches, loops and payloads, without memory that grows with blocks times locals in a valid program. Time grows with (moved values / 64) x blocks in the worst case; if that is too slow, the spec keeps pruned SSA as the fallback.

## Decision

| Subject | Decision |
|---|---|
| State | One bit for each local or owned temporary that is moved ("may be moved"), joined by union, 64 values at a time, over a sparse worklist. A value that is made and consumed once in one block is not analysed |
| Payloads | A payload move marks its root and has no bit of its own. The only payload moves accepted are by `?` and `catch`, which consume the whole `Result` |
| Rejected moves | A move of a part of a value, or of what the function does not own, is reported where it is. It counts as a use and moves nothing |
| One report for each move | At the first use in source order that the move reaches. At the move itself when the move is that use (a loop), or when the use comes before it in the source and the two lie on a cycle of blocks that does not write the value |
| The note of the limit | It counts what was left out: each rejected move once, and each value past the limit once, as its reports are not worked out. A value that is worked out and has more reports than fit counts each one |
| Defaults of generic fields | A default temporary of a field of a generic struct keeps the declared type in the graph, such as `Option<T>`. Slice 9 may need the substituted type |

### Readings of ADR 0017

The owner can veto these.

- `files[0]?` and `holder.result?` with a payload that is not `Copy` are NX0210, because the last step of the place is the payload.
- `match files[0] { f => .. }` is NX0211 and `match pair.first { f => .. }` is NX0210: the last step of the borrowed place decides.
- A whole binding of a bare borrowed scrutinee is NX0211 for a `read` or `edit` parameter, else NX0210.

## Consequences

- A move in a loop can be reported at the move although the first rejected use, as the [reference](../reference.md#use-after-move) defines it, is elsewhere: a use that comes before the move in the source, on a cycle that does not write the value, even in the same pass, such as the store of `holder.buf = eat(holder)`. This follows the loop rule of the plan.
- The cost of reporting, in time and memory, is the number of values with an error times the number of blocks. A valid program pays none of it.
- With a limit, values are chosen by their first bad use. A report made through the loop rule is at the move, so its line can come after the line that the note of the limit points at.
- On a borrowed `Result` with two payloads that are not `Copy`, `catch |e|` gives two NX0210 reports, one for each payload, and `?` gives one.
- Every check with no type error now builds and verifies the graphs. A graph that does not verify is an internal error (status 70).

## Open points

- A spread is allowed only when its elements are `Copy` ([ADR 0017](0017-slice-8-rulings.md), clarification 10). The type checker enforces this (NX0401), so the graph, which borrows the source of a spread, never gives an element a second owner.
- Without loans, a move of a value while it is lent is not reported: a nested move, an index or right side that moves the base of a pending access, or a move while a named view of the value is still used later (`let v: View<u8> = p`, then `consume(p)`, then `v.len`). Pull request 2 added loans ([ADR 0020](0020-loan-checking.md)).
