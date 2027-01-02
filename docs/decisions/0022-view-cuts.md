# 0022 · View cuts: readings of rulings 32 and 36

**Accepted** by the owner on 29 December 2026 · 23 December 2026. Rows marked "owner" were answered by the owner on that date. The acceptance covers the rows marked "proposed" too.

Partly superseded by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (generalized `view` types prototype replaces the blanket ban on view-holding structs; exact-instance `impl` cut NX0606 and static constant arrays stay).

## Context

Rulings 32 and 36 of ADR 0021 (feature audit, accepted 23 December 2026, on `main` since negexx/nex#23) cut `take` on views, structs that hold views and `impl` for one exact generic instance, require `edit` on a `ViewMut` parameter and make named constant arrays static data. They leave open what follows.

## Decision

| Question | Ruling | By |
|---|---|---|
| `impl` for an array or a built-in type with arguments | Cut too: no impl target with type arguments and no array target. `impl I for File`, `str`, `String` and plain structs stay | owner |
| A rejected `impl` and constraints | It still counts where a constraint is checked, so one mistake is one report | owner |
| Wrapped views and receivers | The parameter rules also cover `Option` and `Result` of a view, and receivers. So `Option<ViewMut<..>>` cannot be a parameter | owner |
| A `str` field | Banned like any view field, even if it only holds literals | owner |
| What is static | All storage of a named constant, also an array inside another constant | owner |
| Codes | NX0208 for the three view rules; NX0606 for the exact impl | proposed |
| Order of landing | The audit documents, with ADR 0021, reach `main` before this code; no copy in this change | proposed |

## Superseded

- ADR 0006: the amendment on view holders.
- ADR 0014: S6, the methods of an impl for an exact type.
- ADR 0009: the rows that let a struct with a view field be a local holder.
- ADR 0011: ruling E4c, and what decision 5 says of an `impl` whose target has type arguments or is an array.
- ADR 0015: a view of a named constant array is a view of a temporary.
- ADR 0017: the rows on named constant arrays, `take` view parameters, assigning a field of a holder, and view field defaults.
- ADR 0019: the rows on holders not bound from a literal and on struct literals that hold views, the `take w` half of the last row, and the half of the `take` parameter row about a view (the half about owners stays).
- ADR 0020: the holder parts of the design table, which now describes the checker without them.

## Consequences

- A header error stops body checks, so no accepted body contains a view holder, and the holder code of slice 8 is deleted. A later design of returnable view structs starts again from git history.
- Until generic impls are designed, no `Buffer` or array can conform to a user interface.
- Order-independent generic inference, the third part of ruling 36, needs its own spec.
