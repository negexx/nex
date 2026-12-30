# 0038. `from static`, and every receiver can be borrowed from

- Status: accepted by the owner on 29 December 2026. `from static` is implemented; the receiver rule is not built, and the owner is reconsidering it ([friction evaluation](../reviews/evaluations/friction-modules-and-receivers.md)). Revised the same day after [review](../reviews/evaluations/adr-review-borrowing.md).
- Date: 2026-12-29

## Context

The [views evaluation](../reviews/evaluations/views-and-origins.md) found two gaps.

- A signature cannot say that a result is static data. `fn kind(bytes: View<u8>) -> str { return "binary" }` keeps the caller's buffer borrowed.
- [ADR 0021](0021-feature-audit-rulings.md) ruling 9 infers a borrow from the receiver and says a private field can no longer change a signature's meaning. The checker infers it only when the receiver holds storage, so adding a private array field to a struct can stop a caller in another module from compiling.

## Decision

**`from static`.** The grammar becomes `from_clause = "from" ( IDENT | "self" | "static" )`. `static` is already a keyword.

- Every return path of such a function returns static data, such as a literal or a view of a named constant. A view of a local or a temporary is NX0202, and a view of a parameter or the receiver is NX0205.
- The caller's result borrows nothing.
- It may be written whatever parameters the function has, none included.
- It is part of the public signature and of the module interface.

```nex
fn kind(bytes: View<u8>) -> str from static { return "binary" }
```

**Receivers.** With no `from` clause, a `read` or `edit` receiver counts as a possible origin whatever its type holds, and it may be named by `from self`. This is ruling 9 as worded. The caller's result borrows the receiver whatever its type holds.

**Conformance.** An implementation may say `from static` where its interface names an origin, as a method with no origin already conforms to any ([ADR 0023](0023-call-loans.md)). Where the interface says `from static`, the implementation says it too.

```nex
pub struct Kind {
    code: u8,

    pub fn name() -> str { return "kind" }                  // borrows `self`
    pub fn family() -> str from static { return "kind" }    // borrows nothing
}
```

## Reasons

- What a method borrows follows from its signature alone.
- A function that returns only static text can say so, and its callers keep full use of their values.

## Alternatives

- **Infer a receiver's origin only when its type holds storage, and correct ADR 0023:** today's behaviour. A private field stays able to break callers.
- **Require `from self` on every `pub` method that returns a view:** explicit, but noisier in the common case.
- **Infer the static origin from the body:** a body edit would change the public signature.

## Consequences

- Programs that compile today can stop compiling. A method that returns a literal now borrows its receiver unless it says `from static`. A method with a view parameter and a view result on a type without storage now has two possible origins and needs `from` (NX0206).
- This amends [ADR 0006](0006-origin-clause.md): a receiver need not contain borrowable storage, and `from` is allowed with no eligible parameter when it says `static`. It amends [ADR 0023](0023-call-loans.md): its rules that a result borrows nothing from a receiver without storage, and that such a type cannot write `from self`, are replaced. Its statement about private fields then holds for receivers too.
- Not decided here: two returned views and what owns the storage behind a `ViewMut` of views. Several names in `from` are proposed in [ADR 0046](0046-several-origins-in-from.md), view structs in [ADR 0045](0045-returnable-view-structs.md).
- **Revisit** if most view-returning methods in real code have to write `from static`.
