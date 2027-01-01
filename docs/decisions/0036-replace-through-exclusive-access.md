# 0036. `replace` takes a value out of a place and leaves another

- Status: accepted by the owner on 29 December 2026. Implemented, as [ADR 0055](0055-field-moves-and-replace.md) amends it; amended by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`replace(mut place, take fresh)`, joined by `swap` and `items.swap`). Revised the same day after [review](../reviews/evaluations/adr-review-borrowing.md).
- Date: 2026-12-29
- Amended by [ADR 0055](0055-field-moves-and-replace.md): a move of the place nested in the second argument is NX0203, not NX0204.

## Context

Through an `edit` parameter there is no way to take an owned value out: moving it is NX0211 or NX0210. [ADR 0021](0021-feature-audit-rulings.md) ruling 13 allows field moves only from an owned struct, and ruling 31 cut `option.take()`. The [access modes comparison](../reviews/evaluations/access-modes-six-languages.md) names this as the gap the accepted design leaves.

## Decision

A prelude function exchanges the value in a place for a new one and returns the old one. Its signature is `fn replace<T>(edit place: T, take fresh: T) -> T`, and `T` holds no view (NX0602).

```nex
fn rotate(edit current: Buffer<u8>, take fresh: Buffer<u8>) -> Buffer<u8> {
    return replace(edit current, fresh)
}
```

- The first argument is a place that could be assigned to: a `var`, an `edit` parameter, or a field or element reached through one. It is written with `edit` at the call, as ruling 1 requires.
- The second argument is taken. Arguments are evaluated left to right, and the place is lent while the second is evaluated, so it cannot move from or borrow the place (NX0204).
- The call needs exclusive access to the place, under the same rules as any `edit` argument.
- The place holds a value before and after, so there is no new move state. A struct with `drop` and a container element are therefore allowed.
- The old value is the result. Nothing is dropped by the call.
- Taking from an `Option` is `replace(edit slot, .none)`. There is still no `option.take()`.

Unchanged: transfer has no marker at the call ([ADR 0003](0003-language-surface.md)), and method receivers are unmarked (ruling 1).

## Reasons

- It covers fields, elements and `Option` slots with one function, and needs no rule for a partly empty borrowed value.
- The mutation is visible at the call, and the cost is one move in and one move out.

## Alternatives

- **Move out, then require a refill before the borrow ends:** as Swift and Hylo do. It needs move state for borrowed places and rules for every early exit.
- **Restore `option.take()`:** covers only `Option`.
- **`swap`:** still a proposal; it does not produce an owned value from one place.

## Consequences

- Depends on call-site `edit` (ruling 1). No roadmap slice is assigned.
- The reference, corpus and diagnostics change with the implementation. NX0210 and NX0211 should then suggest `replace`.
- Not decided here: `swap`, marking a transfer at the call, marking a mutating receiver, and `self` as the place.
