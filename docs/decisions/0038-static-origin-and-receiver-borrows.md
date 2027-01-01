# 0038. `from static`, and every receiver can be borrowed from

- Status: accepted by the owner on 29 December 2026; amended by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`edit` becomes `mut`; references to [ADR 0045](0045-returnable-view-structs.md) and [ADR 0049](0049-scoped-allocators-tied-owners.md) are superseded). `from static` is implemented; the receiver rule is not built. It was confirmed and completed on 30 December 2026 after [a second review](../reviews/evaluations/adr-0038-0041-friction-fixes.md). Revised earlier after [review](../reviews/evaluations/adr-review-borrowing.md).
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

**Receivers.** With no `from` clause, a `read` or `edit` receiver counts as a possible origin whatever its type holds, `Copy` types included. This is ruling 9 as worded. A method that returns only static data says `from static`.

**What `from` may name.** `self`, for a `read` or `edit` receiver, and any `read` or `edit` parameter, whatever its type holds. So a wrapper of a method that borrows can always be written. Inference from parameters does not change: only one that visibly holds data is inferred. A `ViewMut` result still needs an `edit` origin.

**The caller's side.** The result borrows the argument at the origin whatever that argument's type holds. An argument that is a view, an `Option` or `Result` of one, or a view struct passes on what it views instead, as [ADR 0023](0023-call-loans.md) and [ADR 0045](0045-returnable-view-structs.md) say. For a result that holds an owner or an `Allocator`, [ADR 0049](0049-scoped-allocators-tied-owners.md) says what the origin passes on.

```nex
fn label(k: Kind) -> str from k { return k.name() }     // `name` borrows, so `label` says so
fn group(k: Kind) -> str { return k.family() }          // `family` is `from static`: no clause
```

**Help.** Where a borrow error comes from a call whose origin has a type with neither borrowable storage nor a type parameter, the help suggests `from static` on the called function. If the error is NX0205, it also suggests `from` with the parameter's name on the enclosing function. This reads types only, never a body, and changes only the text.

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
- **No origin for a receiver of a `Copy` type without views:** no clause on simple enum methods. But an enum that gains a payload would silently change its methods, and `Allocator`, raw pointers and view structs would each need an exclusion.

## Consequences

- Programs that compile today can stop compiling. A method that returns a literal now borrows its receiver unless it says `from static`. A method with a view parameter and a view result on a type without storage now has two possible origins and needs `from` (NX0206). So can a caller that keeps the result of a function whose `from` names a parameter without storage, such as a `T` that is a `u32`.
- This amends [ADR 0006](0006-origin-clause.md): a receiver or a parameter that `from` names need not contain borrowable storage, and `from` is allowed with no eligible parameter when it says `static`. It amends [ADR 0023](0023-call-loans.md): its rows "What `from` may name" and "The caller's side (3b)" are replaced. Its statement about private fields then holds for the origin of a result, for receivers and parameters. It does not hold for a call that may store a view: there a private array field can still make an argument borrowed.
- Not decided here: two returned views and what owns the storage behind a `ViewMut` of views. Several names in `from` are decided in [ADR 0046](0046-several-origins-in-from.md), view structs in [ADR 0045](0045-returnable-view-structs.md).
- **Revisit** if most view-returning methods in real code have to write `from static`.
