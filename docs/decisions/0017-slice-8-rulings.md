# 0017 · Ownership rulings for slice 8

**Accepted** by the owner on 22 December 2026 · Slice 8, ownership and borrow checking. Extends [ADR 0009](0009-ownership-rulings.md).

Amended by [ADR 0021](0021-feature-audit-rulings.md), rulings 12, 13, 19 and 21. Not implemented.

## Context

The [open points of ADR 0015](0015-control-flow-form.md#open-points) and a review of 21 December 2026 ([memory safety plan](../plans/memory-safety.md#slice-8)) left cases that the reference does not decide. The answers follow that plan and the ownership notes of branch `codex/ownership-and-resources` (commit `e23817e`).

## Decision

| Case | Ruling |
|---|---|
| An index or bound edits or moves the base of a read | Rejected: NX0204 for an edit, NX0203 for a move, at the conflicting argument. The base is protected while indices and bounds are evaluated. An independent scalar read such as `p[p.len - 1]` is accepted |
| A temporary or payload consumed again after a join or on a later iteration | Each use needs an available value on every incoming path |
| A pattern binds a whole non-`Copy` borrowed value, or `holder.result?` extracts an owning field | No implicit extraction through a loan. Observation and wildcard matching stay allowed |
| `[..a, change(a)]` | The source of a spread stays borrowed until its elements are copied. The edit between is rejected |
| A view of a named constant array | It is a view of a statement temporary. Bind an owner first |
| A mutable view from a chain of slices | Any chain that crosses a shared view or `str` is rejected (NX0207). Escaping mutable subviews are deferred |
| The code for taking a value out | A field or payload is NX0210 (partial move), and an element, as in `let g = files[0]`, is NX0211, as the reference says, whatever owns the root. A whole value taken through a loan is NX0210 when the function owns the root and NX0211 when the root is a `read` or `edit` parameter |
| Part of a `ViewMut` | A subview of a `ViewMut` is allowed only as an `edit` argument, such as `fill(w[1..])`, or as the base of an immediate element read, element write or `len`. Every other site, `return` included, is NX0207. A range of an owner, such as `packet[1..]`, stays allowed |
| Code that cannot be reached | No ownership diagnostics |
| A bare `T` parameter and a returned view | It is not an eligible origin, so `fn f<T>(x: T, v: View<u8>) -> View<u8>` infers `v` |
| `_ = r` where `r` holds a view | A use of the view. An edit of its owner before it is NX0201 |
| `from` in an implementation and its interface | The effective origins, inferred ones included, must match, else NX0603 |
| The receiver of an interface method and returned views | A `read` or `edit` receiver in an interface signature is always an eligible origin. An implementation conforms when its effective origin is the same parameter by position, or when it returns only static data |
| A view in a struct field default | It must be static data, else NX0202 at the default expression |
| An `edit` receiver that holds a view | In an `impl`, `edit fn` on `View`, `str`, or an `Option` or `Result` of one is NX0208, as for an `edit` parameter |
| A view inside a constant value, such as `const unit: str = "ms"` | Static data. A view formed of a named constant array stays a view of a statement temporary |
| A `take` parameter of view type | It may be rebound and used. Its data has an opaque origin that cannot be returned and is not the storage of the binding |
| Assigning one view field of a holder | The store adds the new origins to what the holder borrows and removes none |
| A nested edit under a named view binding, as in `v[empty_out(packet)]` | NX0201 whenever a named view binding supplies the loan. NX0204 stays for conflicts inside one expression |

Whole-owner conflicts stay: no field-precise borrowing.

Slice 8 is delivered in three pull requests: moves and use after move, then loans and conflicts in one function, then returned origins across modules. `nex check` checks ownership only in part until the third merges. [ADR 0019](0019-loan-rulings.md) splits the second into two, so there are four.

[ADR 0022](0022-view-cuts.md) supersedes the rows above on views of named constant arrays (and the second half of the row on constant values), on view field defaults, on `take` parameters of a view type and on assigning a view field of a holder.

## Clarifications

Approved with the slice 8 spec on 22 December 2026. Where one differs from a row above, it wins.

1. An implementation whose signature has no eligible parameter conforms to any interface origin. Its body never decides conformance, which replaces "returns only static data" in ADR 0017. A method with an eligible parameter and a different origin is NX0603 even if it only returns static data.
2. NX0201 comes before NX0203 as well as NX0204 when a named view binding supplies the loan.
3. In a mixed path such as `pairs[0].first`, the last projection decides the code: here NX0210.
4. `edit fn` on a `ViewMut` stays legal, and `self = other` inside it is NX0207.
5. Pull request 2 resolves `from` as far as the `ViewMut` header rule needs.
6. The second cause of the conservative counter is an NX0205 whose origins are all eligible parameters.
7. `let list = [input]` is NX0208 without an annotation. NX0208 on a written type is reported in unreachable code too.
8. A whole binding of an owned temporary in a `match` moves it.
9. `fill(whole_mut(p)[1..])` is accepted: a subview as an `edit` argument.
10. A spread `[..a]` is allowed only when its elements are `Copy` (ruled by the owner on 22 December 2026, while pull request 1 was being built).

## Consequences

The reference, the diagnostic registry, the corpus and its coverage manifest change together with the pull request that enforces each ruling. Error composition, a `@drop` hook, hosted allocation and `await` are not part of slice 8.
