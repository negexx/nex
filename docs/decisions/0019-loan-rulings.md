# 0019 · Loan rulings for slice 8, part 2

**Accepted** by the owner on 22 December 2026, in chat ("Accept all six and ADR 18"), before any code of part 2. Extends [ADR 0017](0017-slice-8-rulings.md).

## Context

Planning part 2 of the [slice 8 spec](../specs/2026-12-22-slice-8-ownership.md) found forms that the spec, ADR 0017 and the [reference](../language/reference.md) do not decide, and a part 2 too large for one review.

## Decision

| Case | Ruling |
|---|---|
| Delivery of part 2 | Two pull requests. **2a**: the `ViewMut` header rule (NX0206), view-holding types (NX0208) and mutable places (NX0207), 8 pending corpus cases. **2b**: loans and conflicts in one function (NX0201, local NX0202, NX0203 under a loan, NX0204, NX0209) and the counter of conservative rejections, 14 cases. This replaces the three pull requests of ADR 0017 with four |
| A `ViewMut` returned by a call | It is not a mutable place. `fill(whole_mut(p))` and `whole_mut(p)[0] = 1` are NX0207. A subview of it as an `edit` argument, `fill(whole_mut(p)[1..])`, stays accepted (ADR 0017, clarification 9) |
| A view of views, such as `View<str>`, `View<View<u8>>` or `ViewMut<str>` | Accepted. NX0208 stays for arrays, `Buffer` elements and enum payloads, a `const` of such an array type included |
| A view of a temporary bound inside the statement that creates the temporary | NX0202 only when the binding began before the temporary, so outlives it |
| A view holder not bound directly from a struct literal | A binding from a `match` or `catch` value is NX0208. Reading a temporary in place, `Parts { .. }.head.len`, is accepted |
| Several conflicting accesses under one live view | One NX0201 for each access |

## Consequences

One inconsistency is kept on purpose: a part of a returned `ViewMut` may be passed for editing and the whole may not. Accepting the whole later breaks no program. The reference, the diagnostic registry, the corpus and its coverage manifest change in the pull request that enforces each ruling.
