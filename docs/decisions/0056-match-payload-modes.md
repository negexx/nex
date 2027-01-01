# 0056. `match`, `match edit` and `match take`

- Status: accepted by the owner on 31 December 2026 ("accept"), with the recommended answer to every open question. Implemented: every row, and questions 1 to 4; amended by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`match edit` becomes `match mut`). Ruling 4 of ADR 0021 is not built, so a plain `match` still takes a bare name as a whole arm (row 11)
- Date: 2026-12-31
- Amends: [ADR 0018](0018-move-checking.md) (pattern bindings), [ADR 0024](0024-cleanup-plan.md) (unbound payloads), [ADR 0025](0025-ir-form-and-interpreter.md) ("a move out of a payload empties the whole value")
- Follows: [ADR 0021](0021-feature-audit-rulings.md) (ruling 12), [ADR 0039](0039-enum-methods-and-leaving-arms.md), [ADR 0055](0055-field-moves-and-replace.md)

## Context

A pattern that binds a payload that is not `Copy` is always NX0210, also on a temporary (`compiler/analysis/ownership/places.cpp:63-66`). A scrutinee that is a place is already read once into a loan that every arm tests, and an owned temporary moves into a hidden local (`compiler/analysis/flow/lower_control.cpp:277-342`). A move of a payload empties the whole root (`compiler/analysis/ownership/events.cpp:99-100`), so an arm cannot take two payloads.

## Decision

### Syntax

`match_expr = "match" [ "edit" | "take" ] expr "{" ...`

The word is a mode only when a name or `self` follows, as in [ADR 0054](0054-call-site-edit.md). `match edit { .. }`, `match take(x) { .. }` and `match edit.f { .. }` keep it as a name. A mode is written once, for the whole `match`.

### Bindings

"Owned temporary" is a scrutinee that is no place, such as a call.

| # | Form | Binding of a payload that is not `Copy` | `Copy` payload |
|---|---|---|---|
| 1 | `match x`, `x` a place | Lent for reading, like a `read` parameter | Copied |
| 2 | `match edit x` | Lent for change, like an `edit` parameter: methods, assignment, `replace`, passing on. A binding whose payload holds a view cannot be assigned (NX0207) | Copied. Assigning to it is NX0207 |
| 3 | `match take x` | Owned by the arm, like a `let` | Copied |
| 4 | `match` on an owned temporary | Owned by the arm | Copied |

| # | Question | Ruling | Code |
|---|---|---|---|
| 5 | `match edit` on what is not a mutable place, a temporary included | Rejected at the scrutinee, even if nothing is bound | NX0207 |
| 6 | `match take` on a `read` or `edit` parameter, a lent binding or an element | Rejected | NX0211 |
| 7 | `match take x.f` | A move of the field, under all rules of ADR 0055. `x.a.b` and a borrowed struct are rejected | NX0210 |
| 8 | `match take` on a `Copy` value | Copies it. `x` stays usable | |
| 9 | Moving out of a lent binding | Rejected as for a lent parameter. The message suggests `match take`. A field of it is NX0210 | NX0211 |
| 10 | `x` after `match take x` | Moved, in every arm and after the `match` | NX0203 |
| 11 | An arm that is a bare name | Unchanged for plain `match`, until ruling 4 is built. Under `match edit` and `match take`, see question 4 | |

### Loans

| # | Question | Ruling |
|---|---|---|
| 12 | How long `x` is lent | From entry to the arm to the last use of a lent binding, or of a view made from one. Not to the end of the arm |
| 13 | What a lent binding counts as | A named view of `x`. A change, move or `replace` of `x` in that time is NX0201. Under `match edit`, reading `x` is NX0209. The message names the binding |
| 14 | A view made from a lent binding | A view of the binding and of `x`. A change through the binding while the view is live is NX0201. Its origin is that of `x`, so it may be returned where a view of `x` may |
| 15 | Arms with no lent binding | Lend nothing after their tests |
| 16 | A nested pattern | Every binding has the mode of the `match` |
| 16a | Several bindings of one pattern | They name separate parts, so they never conflict with each other, only with the scrutinee. `exchange(edit a, edit b)` of two `match edit` bindings is accepted. A view made from one binding does not conflict with a change through another |
| 16b | A scrutinee reached through a `ViewMut`, another view or a lent binding | A lent binding holds that name and everything it views, as a loan through a call does. With `let w: ViewMut<..> = p` and `match edit w[0]`, a change of `p` while a binding is live is NX0201. The same holds for `match edit b` inside an arm that lends `b` |

### Cleanup

| # | Question | Ruling |
|---|---|---|
| 17 | Lent bindings | Never cleaned by the arm. A `match edit` binding has the cleanup role of an `edit` parameter: it is always held, and a store to it drops the old value first. A read binding has no cleanup role |
| 18 | When payloads leave a consumed value | After all tests of the arm have passed, on entry to its body |
| 19 | A payload with no binding: under `_`, or an unnamed part of a nested pattern | Cleaned at that point, from the last to the first. `_ =>` cleans the whole value there |
| 20 | Owned bindings | Cleaned at the end of the arm, last first, unless moved |
| 21 | Exits from the arm | `return`, `throw`, `?` and leaving arms clean the owned bindings that are held, in the order ADR 0024 gives. The scrutinee is empty by then |
| 22 | A trap | Cleans nothing |
| 23 | An arm that no value reaches | Checked, never run |

### Graph, IR and backends

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 24 | A lent binding | A new kind of local, with mode `read` or `edit`, that holds a loan of the payload place. It has a name for messages and is lent as a parameter is. Cleanup treats it as row 17 says. Its slot in the IR is a reference | Mapping the name to a place on the scrutinee's loan. The loan scan would then report NX0204 or NX0203 with no name (`compiler/analysis/ownership/loan_scan.cpp:156-165`, `loan_reports.cpp:102-127`) |
| 25 | An arm that takes payloads | One new graph instruction, `Unpack`. It consumes the hidden scrutinee local once, initializes each owned binding, and lists the payloads to clean | Several payload moves of one root, which the event model reads as uses after a move |
| 26 | IR | No new instruction. `Unpack` becomes one move for each bound payload, then one drop for each unbound payload with cleanup, last first. A payload is an ordinary part: a move out of it empties that payload only. The root counts as empty when no part is held | The present rule of ADR 0025 |
| 27 | Interpreter | `move_out` no longer empties the root or faults on what is left there (`tests/ir/eval.cpp:753-769`). The check at return still finds a payload that was forgotten | |
| 28 | Native | The existing moves, drops and references | |
| 29 | Flow verifier | Each place in `Unpack` needs the test of its case, as a payload move does now | |

## Where the records disagree

- [Match binding modes](../reference.md#match-binding-modes) says that a temporary gives "the values themselves". [Cleanup order](../reference.md#cleanup-order) cleans a temporary at the end of its statement. They conflict for a payload with no binding. See question 1.
- The contracts row of NX0210 covers "a pattern that binds a non-`Copy` payload". That clause goes away. `pattern_binds_owned_payload` moves its parameter's payload under a plain `match`, so its code becomes NX0211.

## Consequences

- A popped element that is not `Copy` can be taken out: `match v.pop() { .some(e) => keep(e), .none => {} }`.
- `flow/graph.hpp` gains a kind of local and an instruction. After slice 7 the visits in `verify_structure.cpp`, `verify_values.cpp` and `facts.cpp` have no catch-all, so they fail to compile until `Unpack` is handled. Other readers skip it silently and must be changed by hand: `DropOrder::note_items` (`compiler/analysis/ownership/cleanup.cpp:202-216`), which takes the creation order of the bindings, and the readers in `events.cpp` and `loan_scan.cpp`.
- A scrutinee that is the value of an inner `match` or `catch` stays in its join local and has no hidden local (`compiler/analysis/flow/lower_control.cpp:287-290`). It is owned too, so `Unpack` also takes a join local.
- The design keeps the slice 7 table from a name to a local, and extends its `MatchFrame` and `bound_`. It must start after slice 7 merges, and after slice 7 takes in ADRs 0039 and 0044.
- The message "moved here, by `?` or `catch`" must not be used for a pattern.

## Open questions

The owner accepted every recommendation on 31 December 2026.

1. **When is an unbound payload of a temporary cleaned?** Recommended: on entry to the arm, as for `match take`. One rule, and `f()` and a named value behave the same. It changes a draft sentence of the reference: today the payload lasts to the end of the statement. *Accept?*
2. **Is `match take` on a temporary accepted?** Recommended: yes, with the meaning of plain `match`. *Accept?*
3. **Does a `Result` payload that an arm owns have to be handled?** Today handling follows `let`, `var` and `take` parameters, and no pattern binding (`compiler/analysis/handling.cpp:728-737`, `:1288-1301`). Recommended: yes for owned bindings, as for a `let` (NX0501). A lent binding and `_` report nothing. *Accept?* A `Result` that an arm owns is handled as for a `let`, even when its payload is `Copy`.
4. **Is a bare-name arm rejected under `match edit` and `match take` from the start?** Ruling 4 makes it an error, and no existing program uses the new forms. Recommended: yes, with a new NX0409, "a bare name cannot be a whole arm", which plain `match` takes over when ruling 4 is built. *Accept?* If not, such an arm is NX0210 or NX0211 under `match edit`, as under `match`, and owns the whole value under `match take`.

## Acceptance tests

```nex
fn reset(edit slot: Option<Vec<u8>>) {
    match edit slot {
        .some(buffer) => buffer.clear(),
        .none => {},
    }
}

fn size(slot: Option<Vec<u8>>) -> usize {
    return match slot {
        .some(buffer) => buffer.len,       // lent, not moved
        .none => 0,
    }
}

enum Job { both(Vec<u8>, Vec<u8>), idle }

fn first(take job: Job) -> Option<Vec<u8>> {
    return match take job {
        .both(a, _) => .some(a),           // the second vector is cleaned on entry
        .idle => .none,
    }
}
```

| Test | Shows |
|---|---|
| Corpus: one case for each of rows 1 to 16, and programs that use `edit` and `take` as names after `match` | Syntax and codes |
| `match x { .some(b) => { x = .none  peek(b) } }` | NX0201 at the assignment, naming `b` |
| The same with the two statements in the other order, `x` a `var` | Accepted: the loan ends at the last use |
| `match edit x`, `x` read while the binding is live | NX0209 |
| `match edit slot { .some(b) => { b = fresh }, .. }`, also with a payload that has a `drop` block and only `Copy` fields | The old value is released once, then `fresh` is stored. Interpreter and native |
| Two bindings of one pattern, both changed, and `exchange(edit a, edit b)` | Accepted |
| `let v: View<u8> = a`, then `a.clear()`, then a use of `v`, with `a` a `match edit` binding | NX0201 |
| A view of `a` live across `b.clear()`, two bindings of one pattern | Accepted |
| `match edit w[0]` through a `ViewMut`, and a nested `match edit b`, with the owner changed while a binding is live | NX0201 |
| An arm that leaves after it made a temporary later than its binding | Cleanup in the order of ADR 0024 |
| `match edit` changes a payload, seen after the `match` | Spec acceptance, interpreter and native |
| Two payloads: both bound, first only, last only, none, nested, `_ =>` | Each released once, with the order of row 19 |
| Each of those, leaving the arm by `return`, `throw` and `?`, and an arm that traps | Rows 21 and 22 |
| `match take` in a loop on a `var` that is filled again | No state kept between passes |
| `match take pair.slot` | Field state of ADR 0055 |
