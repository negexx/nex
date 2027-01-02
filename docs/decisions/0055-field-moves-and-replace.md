# 0055. Moving a field out, and `replace`

- Status: accepted by the owner on 31 December 2026 ("accept"), with the recommended answer to every open question. Implemented: every row, and questions 1 to 4
- Date: 2026-12-31
- Amends: [ADR 0018](0018-move-checking.md) (one bit for each local), [ADR 0024](0024-cleanup-plan.md) ("a store to a part is always held"), [ADR 0036](0036-replace-through-exclusive-access.md) (the code for a nested move, question 1)
- Follows: [ADR 0021](0021-feature-audit-rulings.md) (ruling 13), [ADR 0042](0042-must-finish-types-and-the-drop-block.md), [ADR 0054](0054-call-site-edit.md)

## Context

A field move is always NX0210 (`compiler/analysis/ownership/places.cpp:57-59`). Moves and cleanup keep one state for each local and temporary (`compiler/analysis/ownership/events.cpp:83-112`), and a store to a field always drops the old value first (`compiler/lower/cleanup.cpp:113-127`). Ruling 13 lets one field leave an owned struct. ADR 0036 adds `replace` for places the function does not own.

## Decision

### What may be moved

| # | Form | Result |
|---|---|---|
| 1 | `x.f` at a transfer site. `x` is a `let`, a `var`, a `take` parameter or an owned pattern binding | Accepted |
| 2 | `self.f`, or `f` alone, in a `take fn` | Accepted |
| 3 | `x.f` as the receiver of a `take fn`, such as `self.file.close()?` | Accepted, as it is a transfer |
| 4 | `x.f` where the field is `Copy` | A copy, as today |
| 5 | `x.a.b` | NX0210 |
| 6 | A field of a temporary, such as `make().f` | NX0210 |
| 7 | A field of a `read` or `edit` parameter, or of a value reached through a loan | NX0210 |
| 8 | A field of an element, `items[0].f` | NX0210. The element itself stays NX0211 |
| 9 | A field of a struct with a `drop` block | NX0210. The message names the block |

The transfer sites are those of the reference, and also a `match` arm value and a `catch` fallback of any form, which the compiler already treats as transfers (`compiler/analysis/flow/lower_control.cpp:451-454`, `:615-618`). So `match c { .some(_) => pair.first, .none => other }` used as a value moves `pair.first`. The struct may be generic.

### State

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 10 | What is tracked | A pair (local, field), only for fields that the body moves. A body that moves none has the state it has today | Every field of every struct |
| 11 | Use of `x.f` or anything in it after the move | NX0203 at the use. The note names `x.f` | |
| 12 | Use of `x` as a whole while a field is moved | NX0203, naming the field. A whole use is a move, a borrow, a method call on `x`, or a `match` on it | |
| 13 | Another field | Stays usable, and may be moved too | |
| 14 | `x.f = v` | Fills the field again. It needs a mutable place, so a `let` is NX0207. A field of an `x` that was itself moved stays NX0203 | |
| 15 | `x = v` | Fills everything | |
| 16 | Branches and loops | As for a local. A field moved on one continuing branch is moved after the merge, and one moved in a loop and not refilled is NX0203 on the next pass. Arms that leave ([ADR 0039](0039-enum-methods-and-leaving-arms.md)) do not take part in the merge | |
| 17 | Loans | A field move counts as a move of the whole owner. With a live view of any part it is NX0201. While `x` is lent to an earlier argument, a direct `take` argument is NX0204 and a nested move NX0203 | Field-precise loans (ruling 19), which are not built |

Today the loan scan records a move only where the whole local moves (`compiler/analysis/ownership/loan_scan.cpp:259-266`). It must record a field move too, with its path.

### Cleanup

| # | Question | Ruling |
|---|---|---|
| 18 | End of `x`, all fields held | One drop of `x`, as today |
| 19 | End of `x`, a field moved or perhaps moved | Its fields one by one, in reverse declaration order. A moved field is skipped, and one that is perhaps moved has a flag. If `x` itself is perhaps moved, its own flag is tested first |
| 20 | `x = v` | Drops only what `x` still holds, in the same order, then stores |
| 21 | `x.f = v` | Drops the old field only if it is held. This replaces "a store to a part is always held" for tracked fields. Stores through a loan and to elements stay always held |
| 22 | Position | `x` keeps its place in the cleanup order |
| 23 | Exits | `return`, `throw`, `?` and leaving arms use the same plan at the scope end of `x`, with the state at that point. A trap cleans nothing |

IR: no new instruction. A move and a drop already take a place with a field step, and the verifier accepts both (`compiler/ir/verify.cpp:509-515`, `:944-949`). The interpreter already empties one field and faults on reading, dropping or returning a value that is not whole (`tests/ir/eval.cpp:748-771`, `:908-917`, `:1417-1429`). Native code gets the same moves, field drops and bool flags as now.

### `replace`

`fn replace<T>(edit place: T, take fresh: T) -> T`

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 24 | Name | A prelude function. A program's own `replace` hides it, as name lookup already does (`compiler/names/body_names.cpp:82-109`) | A keyword |
| 25 | `T` | Solved from the place first, so `replace(edit slot, .none)` works. Every rule on type arguments holds for `T`: a `T` that holds a view, and an `Allocator` or an `Option` or `Result` that holds one and is or may be `Copy` ([ADR 0049](0049-scoped-allocators-tied-owners.md), rule 3), is NX0602. A later type that may not be a type argument, such as `TextOut`, is refused the same way | |
| 26 | First argument | Written with `edit`, else NX0212. An immutable place or a temporary is NX0207. A moved place or field is NX0203 | |
| 27 | Places | Any mutable place, among them a `var`, a `take` or `edit` parameter, a `match edit` binding, and a field or an element reached through one or through a `ViewMut` | |
| 28 | Order | The place is evaluated once, with its index check. Then `fresh`. Then the exchange | |
| 29 | State | The place is held before and after. No flag changes | |
| 30 | Types with `drop`, and elements | Allowed. No block runs, as nothing is dropped | |
| 31 | The result | An ordinary owned temporary. If unused it is cleaned at the end of the statement. If `T` is a `Result`, dropping it is NX0501, and for the value left in the place see question 4 | |
| 32 | Early exit in `fresh` | The place is untouched | |
| 33 | IR | Two moves through the reference: the old value to the result, then `fresh` into the place. Nothing between them can trap or call | A new built-in, with an interpreter and a native version |
| 34 | Generic code | A call for a type parameter checks. Its generic function stays NX1001 in `nex build` | |

NX0210 and NX0211 for a field, a borrowed value or an element now suggest `replace` where the place is mutable.

## Where the records disagree

- **ADR 0036 against the reference.** ADR 0036 gives NX0204 when the second argument moves from or borrows the place. The [reference](../reference.md#edit-exclusivity) gives NX0203 for a move *nested* in a later argument, and the code does the same (`compiler/analysis/ownership/loan_reports.cpp:102-127`). See question 1.
- **The reference today.** Its Core rule in [partial moves](../reference.md#partial-moves) says "initially" forbidden. Ruling 13 replaces it.

## Consequences

- The event reader stays the one source for moves and cleanup, so what is accepted is what is cleaned.
- `modes.cpp:213-217` gives every built-in function `read` parameters, and `compiler/names/builtins.cpp:185-188` has no generic one. Both change.
- The corpus case `partial_move_out_of_struct` becomes accepted and moves to `pass`. `partial_move_through_element` stays NX0210. The coverage line of `rule.partial-moves` changes.
- A field named `replace`, used bare in a method, wins today. Once ruling 2 of ADR 0021 is built it is an error, fixed by `self.replace` or a rename.
- Known limit, not changed here: a `Result` that a callee stores through an `edit` parameter is not tracked today.
- `flow/graph.hpp` does not change. The edits in `flow/` are the modes and lowering of the call, on top of slice 7.
- Memory and time of the new state are measured against the slice 8 bounds. Nothing is claimed.

## Open questions

The owner accepted every recommendation on 31 December 2026.

1. **Which code for a move of the place nested in the second argument of `replace`?** Recommended: follow the reference, so `replace(edit x, wrap(x))` is NX0203, and a direct `replace(edit x, x)` or an edit is NX0204. This corrects one clause of ADR 0036 and needs no special case. *Accept?* A value that is `Copy` is copied before the call, so `replace(edit n, n)` is accepted: NX0204 is for a value that is not `Copy`.
2. **Do `x.f?`, `x.f catch` and `_ = x.f` move the field?** Recommended: no. They stay as they are, since those operands move only a bare name. Write `let r = x.f` first. *Accept?*
3. **May `self` be the place of `replace`?** ADR 0036 leaves it open. Recommended: yes in an `edit fn` or `take fn`, as `self` can already be lent to any `edit` parameter. Not inside a `drop` block (ADR 0042). *Accept?*
4. **Must the value that `replace` leaves in a `Result` place be handled?** Naming the place as an argument handles the old value, and the new one would go unnoticed. Recommended: yes where the place is a local, which then holds a new unhandled result (NX0501 if it is not handled). A field or an element is not tracked, as today. *Accept?*

## Acceptance tests

```nex
struct Pair { first: Vec<u8>, second: Vec<u8> }

fn split(take pair: Pair) -> Vec<u8> {
    return pair.first                      // second is cleaned here, once
}

fn rotate(edit current: Vec<u8>, take fresh: Vec<u8>) -> Vec<u8> {
    return replace(edit current, fresh)
}

fn take_slot(edit slot: Option<Vec<u8>>) -> Option<Vec<u8>> {
    return replace(edit slot, .none)
}
```

| Test | Shows |
|---|---|
| One corpus case for each of rows 1 to 17 | The accepted forms and each code |
| Interpreter and native, counting releases: field moved, refilled, both fields moved, moved on one branch, whole store after a move, `x.f = v` after a move | Each value is released once |
| The same, leaving by `return`, `throw`, `?` and a leaving arm between the move and the refill | The exits |
| `replace` on a local, an `edit` parameter, a field, an element and an `Option` slot, in check and build | Spec acceptance. No release during the call |
| `replace(edit v[i], ..)` with `i` out of range | Index trap before `fresh` is evaluated |
| `replace(edit slot, make()?)` where `make` fails | `slot` is unchanged and cleaned once |
| `replace(edit m, n)` with `T` = `Allocator` | NX0602 |
| `_ = replace(edit r, b.close())` on a local `r`, with `r` not handled after | NX0501 |
| A program with its own `replace` | Its meaning is kept, and it needs no marker |
