# 0019 · Loan rulings for slice 8, part 2

**Accepted** by the owner on 22 December 2026, in chat ("Accept all six and ADR 18"), before any code of part 2. Extends [ADR 0017](0017-slice-8-rulings.md).

## Context

Planning part 2 of the [slice 8 spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-22-slice-8-ownership.md) found forms that the spec, ADR 0017 and the [reference](../language/reference.md) do not decide, and a part 2 too large for one review.

## Decision

| Case | Ruling |
|---|---|
| Delivery of part 2 | Two pull requests. **2a**: the `ViewMut` header rule (NX0206), view-holding types (NX0208) and mutable places (NX0207), 8 pending corpus cases. **2b**: loans and conflicts in one function (NX0201, local NX0202, NX0203 under a loan, NX0204, NX0209) and the counter of conservative rejections, 14 cases. This replaces the three pull requests of ADR 0017 with four |
| A `ViewMut` returned by a call | It is not a mutable place. `fill(whole_mut(p))` and `whole_mut(p)[0] = 1` are NX0207. A subview of it as an `edit` argument, `fill(whole_mut(p)[1..])`, stays accepted (ADR 0017, clarification 9) |
| A view of views, such as `View<str>`, `View<View<u8>>` or `ViewMut<str>` | Accepted. NX0208 stays for arrays, `Buffer` elements and enum payloads, a `const` of such an array type included |
| A view of a temporary bound inside the statement that creates the temporary | NX0202 only when the binding began before the temporary, so outlives it |
| A view holder not bound directly from a struct literal | A binding from a `match` or `catch` value is NX0208. Reading a temporary in place, `Parts { .. }.head.len`, is accepted |
| Several conflicting accesses under one live view | One NX0201 for each access |
| A struct literal with a view in one field and an edit or move of the same owner in a later one (ruled by the owner on 23 December 2026, while step S7 was being built) | The codes of a call: a move nested in the later field is NX0203, as in `H { v: p[..], n: eat(p) }`, and any other conflict is NX0204, as in `H { v: p[..], n: ch(p) }` and `K { v: p[..], b: p }`. A field that only reads the owner is accepted |
| A `read` argument that reads an owner while a named `ViewMut` of it is live, and that also conflicts with an `edit` argument of the same call (ruled by the owner on 23 December 2026, while step S8 was being built) | NX0209 alone at that read, not NX0204, as in the second argument of `append(p, p)` with `let w: ViewMut<u8> = p` used later. The `edit` argument is NX0201 |
| NX0202 and another code at one access (this row and the next three ruled by the owner on 23 December 2026, while step S9 was being built) | The first of NX0210 or NX0211, NX0208, NX0207, NX0201, NX0203, NX0202, NX0209, NX0204. A returned value that holds a use of the same owner after its move is NX0203 alone at that use, as in `return p[..1]` after `consume(p)` |
| A store of a view of a local or of a `take` parameter into a `ViewMut` of views, as in `w[0] = local[..]` with `edit w: ViewMut<View<u8>>` | NX0202 at the store, since the place outlives the function |
| A view of a temporary that is bound and then used, copied or returned, as in `let v = pass(b)[..1]` and `return v` | One NX0202, at the binding. A binding that is refused passes the view of the temporary on to nothing |
| An owner that ends with its block while several views of it are used later | One NX0202 for the owner, at the next use of one of them |
| A `ViewMut` of views that a view was stored through, as in `w[0] = p[..]` with `edit w: ViewMut<View<u8>>` or `take w: ViewMut<View<u8>>`, or `x[0] = p[..]` after `let x = w`, and that is not used later (ruled by the owner on 23 December 2026, after the final review of part 2b) | It counts as used at the function's exit, whether it is a parameter or a local: no local can own storage whose elements are views, so the storage is the caller's. So `p.clear()` after the store is NX0201 even with no later read of `w` |

[ADR 0022](0022-view-cuts.md) (proposed) supersedes the rows on a view holder not bound from a literal and on a struct literal with a view in a field, the half of the row on stores of a short view that names a `take` parameter of view type, and the `take w` half of the last row. No struct holds a view and a view is never a `take` parameter.

## Consequences

One inconsistency is kept on purpose: a part of a returned `ViewMut` may be passed for editing and the whole may not. Accepting the whole later breaks no program. The reference, the diagnostic registry, the corpus and its coverage manifest change in the pull request that enforces each ruling.
