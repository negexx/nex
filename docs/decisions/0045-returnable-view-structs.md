# 0045. Returnable view structs

- Status: refused (superseded by [ADR 0060](0060-language-surface-and-ownership-simplification.md), section 2B). Previously accepted by the owner on 30 December 2026.
- Date: 2026-12-29

## Context

No struct can hold a view ([ADR 0021](0021-feature-audit-rulings.md) ruling 32, [ADR 0022](0022-view-cuts.md)). A record decoder therefore cannot return two borrowed fields as one value. It uses separate functions, ranges that can be applied to the wrong buffer, or copies. Ruling 32 says returnable view structs need their own design.

## Decision

A struct declared `view struct` borrows, as a view does. `view` is a contextual word before `struct`, so it remains usable as a name.

```nex
view struct Header {
    name: View<u8>,
    value: View<u8>,
}

fn split(line: View<u8>, at: usize) -> Header {
    return Header { name: line[0..at], value: line[at..] }
}
```

**It owns nothing that can be viewed.** Every field is a `View<T>`, a `str`, a view struct, an `Option` of one of these, or a `Copy` type that holds no view. No arrays and no owners. It has no `drop` block and cannot be `@must_finish`. It declares and implements no interface.

**Signatures.** A function has one origin for the whole value, named or inferred as for a returned view; [ADR 0046](0046-several-origins-in-from.md) lets it name several. Every view in a returned value comes from one of those origins or is static, and the caller's value holds all of them. A view struct parameter visibly holds data (ruling 9), and cannot be `take`. A view read from a view struct borrows what the value borrows, so it may outlive the variable it was read from. This holds for methods too, in place of a loan of the receiver.

**Inside a function** the value holds every source of every view put into it, which may be more than one owner:

- Assigning a field adds sources and removes none. Only assigning the whole value replaces them.
- A literal follows the conflict rules of a call.
- A view of a temporary in a field is NX0202 when the value is bound.
- A store through a `match edit` or `let edit` name adds to the value's sources.

**Changing one through `edit`.** Through an `edit` receiver or parameter that is a view struct, or an `Option` or `Result` of one, every store into the value or any part of it, the whole value included, may store only views whose sole origin is that same value, or static data. This includes a store in a closure that captures the value, and a store through a closure's own `edit` parameter. A parser can then advance:

```nex
edit fn skip(n: usize) { rest = rest[n..] }
```

**Where it cannot go.** Neither it nor a type containing it is a type argument, except of the built-in `Option` and `Result`. It cannot be stored in a container, an array, a user enum, a thrown error, a constant, or a struct that is not a view struct. [`replace`](0036-replace-through-exclusive-access.md) does not take it.

**Copying and taking.** `@derive(Copy)` is allowed, since every field is `Copy`. A view struct has no `take fn`.

**Not allowed in this version:** `ViewMut` fields, generic view structs, field defaults and two origins told apart in one value.

## Reasons

- The first use case, a zero-copy decoder, can return a whole record.
- The mark keeps a private field from silently changing what a signature means.
- With no storage of its own and no `ViewMut`, every view in the value points into its sources.

## Alternatives

- **Keep the ban:** no checker work, with the workarounds above.
- **Infer borrowing from the fields, without a mark:** a private field would change every signature that uses the struct.
- **One origin per field, or lifetime names:** more programs accepted, and much more in every signature.
- **Local-only holders, as before ruling 32:** they cannot be returned, which is the case that matters.

## Consequences

- Accepting this replaces ruling 32's ban on structs that hold views and the `str` field row of ADR 0022. It amends the rows of [ADR 0009](0009-ownership-rulings.md) on view holders and `edit` view parameters, [ADR 0006](0006-origin-clause.md) and ADR 0022's "Wrapped views and receivers".
- For view structs it replaces the rule of [ADR 0038](0038-static-origin-and-receiver-borrows.md) that a method result borrows the receiver, so two results of `p.next()` can be live at once.
- [ADR 0023](0023-call-loans.md) says to revisit its `x = f(x)` argument if structs hold views. It still holds, since a view struct has no `ViewMut` and a callee cannot store another view in one.
- A header and a remainder with separate lifetimes cannot be told apart.
- The holder checks in the type, move, place and loan checkers have to be written again. The deleted code is in git history.
- Two reviews reasoned from the text. Before it is built it still needs programs that try to break it.
- **Revisit** if real decoders often need two origins or `ViewMut` fields.
