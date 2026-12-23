# 0023 · Origins of signatures and loans through calls

**Proposed** · 23 December 2026 · Slice 8, part 3. Rows marked "owner" were answered by the owner on that date.

This record covers part 3a, the origin of a signature. Part 3b, loans through calls, adds its decisions here when it is built. The [spec](../specs/2026-12-23-slice-8-part-3.md) is approved. It extends [ADR 0020](0020-loan-checking.md) and [ADR 0022](0022-view-cuts.md), both still proposed.

## Context

A caller must learn what a returned view borrows from the signature alone. [ADR 0006](0006-origin-clause.md), clarification 1 of [ADR 0017](0017-slice-8-rulings.md) and decision 9 of [ADR 0021](0021-feature-audit-rulings.md) give the rules. They leave open where the origin is computed and how a return is checked against it.

## Decision

| Subject | Decision | By |
|---|---|---|
| Inference | Decision 9 is implemented in part 3: an origin is inferred only from a `read` or `edit` parameter that visibly holds data, or the receiver | owner |
| Delivery | Two pull requests: 3a, then 3b | owner |
| Visibly holds data | A view, an array, a `Buffer`, a `String`, an `Option` of one or a `Result` with one as its success type, after aliases. A bare `T`, a struct and an enum do not | proposed |
| What `from` may name | Any `read` or `edit` parameter that contains borrowable storage, structs included, or `self`. Anything else, and `from` on a result with no view, is NX0206 | proposed |
| Nothing to infer from, no `from` | The header is accepted, unless the result is a `ViewMut` (NX0206). The signature has no origin: its result is static data for every caller | proposed |
| A struct parameter that no `from` names | NX0205 at the `return` that borrows from it, not a header error, so a function that returns only static data stays valid | proposed |
| One computation | The header check records the origin in `Analysis::origins`. Conformance, the check of returns and `--emit=interface` read it there. No entry means no origin | proposed |
| Conformance | Origins are compared by parameter position, or as the receiver (NX0603). A method with no origin conforms to any interface origin. Two constraints that give one method must have equal origins | proposed |
| Returns | One forward pass over the holders of ADR 0020 finds the returns that hold a view of a lent parameter other than the origin. It is linear in holders and edges, whatever the number of parameters | proposed |
| A view stored through a `ViewMut` parameter | It is from then on what that parameter views, so it may be returned from that origin | proposed |
| NX0205 among the other codes | After NX0202 and before NX0209, in the order of ADR 0019. A return with an NX0202 has no NX0205 | proposed |
| Conservative counter | An NX0205 counts as "more than one origin" when `from` could name every parameter that the view is of and that is not the origin | proposed |

## Consequences

- A private field no longer changes what a signature means. A function that borrows from a struct parameter needs `from`.
- The result of a call still holds nothing. `return whole(scratch)` in a function with `from input` is accepted, and so are the NX0201, NX0202 and NX0205 errors that need a loan through a call, a view that a method of a bare `T` gives, and a call that stores a view. Part 3b covers them.
- The second cause of the counter, always 0 in ADR 0020, now counts. One corpus case, `inspect_clear_while_view_live`, still waits for part 3b.
- A type with no storage cannot implement `fn f(v: View<u8>) -> View<u8> from self`: its method infers `v`, and may not write `from self`.
- Once part 3b follows loans through calls, `fn f<T: Named>(t: T) -> str { return t.name() }` will be NX0205 with no signature that can fix it, because `from t` is NX0206 for a bare `T`. The same applies to a method of `Box<T>` that forwards a view of its `T` field. This needs a ruling before 3b.

## Rejected

- Inferring origins from bodies: a caller would depend on a body, and a cycle of calls would need a fixed point.
- Computing the origin again at each use: the uses could disagree.
- One solver run for each parameter to find NX0205: one linear pass is enough.
