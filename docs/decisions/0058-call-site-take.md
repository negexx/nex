# 0058. `take` at a call argument

- Status: accepted by the owner on 1 January 2027 ("Accept option A"), with the recommended answer to every open question. Implemented
- Date: 2027-01-01
- Amends: [ADR 0021](0021-feature-audit-rulings.md), ruling 1, for `take` arguments only; [ADR 0003](0003-language-surface.md), row "Passing an owner", in the same point; ADR 0054 (on `claude/slice-12-steps-3-6`), its syntax and the meaning of NX0212
- Amended: on 2 January 2027 by the owner ("Report the move error"), ruling 7. See [Amendment](#amendment-2-january-2027-ruling-7)
- Leaves unchanged: [ADR 0009](0009-ownership-rulings.md). The marker changes no move, loan or evaluation order

## Context

Ruling 1 writes `edit` at the call for an argument the callee can change, and nothing for `take`. So the weaker effect is visible and the stronger one is not:

```nex
scan(packet, edit report)   // report may change
destroy(packet)             // packet is gone, and nothing here says so
```

`Nex.md` asks that a reader can see who owns the data, with "the operations at the call site" as one place to show it.

Safety does not depend on this. A later use of a moved binding is already a compile error (NX0203), and `Nex.md` asks for that diagnostic to show the consuming call. The marker serves two other things:

- A reader who is not looking at the signature, or has no compiler, as in a review.
- A signature change. When a parameter changes from `read` to `take`, a caller that never uses the binding again still compiles today, and the value is now cleaned up inside the callee, earlier than before.

## Options

| # | Option | Reader sees an argument leaving | Corpus files to change |
|---|---|---|---|
| A | `take` required before a named non-`Copy` argument of a `take` parameter | At arguments, not at receivers or other transfer sites | 24 of 209 |
| B | Keep ruling 1: `edit` marked, `take` not | No | 0 |
| C | Mark neither | No, and change is not seen either | 0 |

## Decision: option A

```nex
destroy(take packet)            // packet cannot be used after this
destroy(make_packet())          // a temporary: nothing to lose
pair(n, n)                      // n is Copy: it stays usable
files.push(take file)?          // a built-in take parameter
```

### Syntax

As in ADR 0054, with one more word:

```text
args = arg { "," arg } [ "," ]
arg  = [ "edit" | "take" ] expr
```

`take` is not a keyword. It is a marker at the start of an argument when a name or `self` follows. `take(x)`, `take[0]`, `take.f` and a lone `take` keep it as a name. So `f(take (x))` calls a function named `take`, and `f((x))` with a `take` parameter is rejected for the missing marker.

### Rules

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 1 | When is `take` required? | The parameter is `take`, and the argument is a *place* (a name or `self`, then any fields and indexes, in any parentheses) whose type at this call is not `Copy` | Every `take` argument, which marks temporaries and scalars that lose nothing |
| 2 | `take` on a `Copy` value | Rejected. `take x` then always means that `x` is dead | Accepted and ignored, which reads as a move that did not happen |
| 3 | `take` on a temporary | Rejected | Accepted, as ADR 0054 does for `edit`. A temporary has no name to lose |
| 4 | `take` where the parameter is `read` or `edit` | Rejected | |
| 5 | No parameter with a mode | Rejected: case constructors, conversions, `print`, `assert`, `expect.equal`, `expect.error`, as for `edit` | |
| 6 | Generic code | A `T` without `T: Copy` counts as not `Copy` in the body that passes it, whatever the instances are | Deciding per instance, which would make one body need and reject the marker |
| 7 | A place that can never be moved from, such as a `read` parameter | NX0211 (or NX0210) is reported, with or without the marker, and NX0212 is not. Amended on 2 January 2027 | The earlier ruling: write the marker, and only then get the move error |
| 8 | Stage and code | Type check, once the callee and the argument type are known, and silent if either is not. NX0212 widens to "a call marker is wrong or missing" | A new code for each marker |

The compile error says what to type:

```text
error[NX0212]: write `take packet`: `destroy` takes ownership of `data`, so `packet` cannot be used after this call
error[NX0212]: remove `take`: `n` is `u32`, which is copied, so `n` stays usable
```

A constant is not a place: it stays usable, so it is written bare and `take` on it is rejected. A range such as `w[1..]` is a new view, not a place.

The marker has no effect on the flow graph, IR, interpreter or native code.

## What stays unmarked

Option A marks arguments. It does not promise that every name that dies is marked, and the reference says so.

### Method receivers

A receiver is never marked, as in ruling 1 and ADR 0054, so these are silent:

```nex
file.close()?                   // file is consumed
bytes.push(1)?                  // bytes changes, though its receiver is `edit`
```

- A mark needs a new form, such as `(take file).close()`, and there is no uniform call syntax that would turn the receiver into an argument (ruling 31).
- The method name often says it (`close`, `push`). Nothing checks that it does: a `take fn len()` consumes just as quietly.
- So `packet.destroy()` is unmarked where `destroy(take packet)` is marked. An author can choose the quiet one. This is the largest hole in option A, and it is the same hole that `edit` already has.

The corpus calls a `take fn` 18 times, in 13 files, all `File.close`. A later ADR can mark receivers without changing what this one accepts.

### Other transfer sites

These [implicit transfer sites](../reference.md#implicit-transfer-sites) also move a binding with no word:

| Site | Example | Why no marker |
|---|---|---|
| `let`, `var`, assignment | `let moved = packet` | The line is the transfer: a bare name on the right |
| `return`, `throw` | `return packet` | The binding ends anyway |
| `?`, `_ =`, `catch` | `let file = r?` | `?` and `_ =` are visible. `catch` is weaker: `r catch other` can move both |
| `match` arm value | `.some(_) => a` | The arm gives its value |
| Field, element, payload | `Holder { buf: packet }`, `[packet]`, `.some(packet)` | Constructors take everything they are given |

Inside an argument they can hide a move: `destroy(r?)`, `destroy(Holder { buf: packet })` and `destroy(match flag { .some(_) => a, .none => b })` are temporaries, so they are written bare, yet `r`, `packet`, `a` or `b` is gone afterwards. Requiring the marker inside them would put it on constructors and arms too, which is "mark every transfer". ADR 0003 rejected that as noise, and this record does not reopen it.

## Why not B or C

**B, today's rule.** It costs nothing, keeps method chains and argument lists short, and the compiler already catches every misuse. Its weakness is the asymmetry: a reader learns that `report` may change and not that `packet` is gone, and a `read` to `take` change can alter cleanup time without one caller being told.

**C, mark neither.** Consistent, and the signature is the one place to look. It would undo ruling 1 and ADR 0054, which the owner accepted and which is being built, and it would have to say what the required marker on `replace` (ADR 0055, on the same branch) becomes. It does not answer "what can change" at the call.

Also rejected: an optional `take`, checked but never required. A missing marker would then tell a reader nothing.

## Corpus

Counted on `main` at `f138c2d` (193 programs, 209 files) by reading each call that a text search found for a `take` parameter, `push`, `push_reserved`, `insert` or `close`. No compiler checked the count.

| | `pass/` | `fail/` | Total |
|---|---|---|---|
| Arguments of a `take` parameter | 25 | 17 | 42 |
| Bare: `Copy` value | 4 | 0 | 4 |
| Bare: temporary | 7 | 1 | 8 |
| **Need `take`** | **14** | **16** | **30** |
| **Files that change** | **9** | **15** | **24** |

No expected diagnostic or line changes: the word is added in place. A `fail/` program must still be edited, because a missing marker is found at type check, before the ownership error that it expects.

- `pass/`: `call_arguments_accepted`, `from_static`, `match_binds_temporary`, `moves_in_loops`, `moves_in_unreachable_code`, `moves_restored_on_branch`, `push_takes_file`, `temporary_view_in_statement`, `vec_insert`.
- `fail/`: `catch_fallback_owner_consumed_while_live`, `generic_value_moved_twice`, `index_replaces_base`, `indexed_write_move_in_value`, `match_binds_borrowed_whole`, `move_in_loop`, `move_out_of_edit_parameter`, `move_out_of_element`, `nested_move_in_call`, `pattern_binds_owned_payload`, `row4_move_on_branch_then_read`, `take_and_read_same_binding`, `use_after_failed_push`, `use_after_push`, `view_of_temporary_bound`.

Slice 12 adds programs. The same search on its unfinished branch (`78b95d0`) finds 90 `take` arguments, not classified, so the number to change will be larger if this lands after it.

## Consequences

- Adding `Copy` to a type (`@derive(Copy)`, ruling 16) turns every `take x` of it into an error, and removing it turns every bare `x` into one. Both are fixed by the message, but `Copy` becomes part of the API in one more way.
- A change between `take` and another mode is reported at every caller.
- The front end shares the argument flag of ADR 0054, which becomes a choice of three. It should land after that work.
- The reference's rules and argument grammar, the NX0212 row, the corpus and the unit-test programs changed with the implementation. The corpus count above was taken before slice 12; see the change itself for what it touched.

## Open questions

The owner accepted every recommendation on 1 January 2027.

1. **Option?** Recommended: A.
2. **`take` on a `Copy` value or a temporary: error, or accepted and ignored?** Recommended: error (rulings 2 and 3), although ADR 0054 accepts `edit` before a temporary.
3. **Receivers?** Recommended: leave unmarked, and revisit with real programs.
4. **Require it at once, or first accept it as optional, as ADR 0054 does for `edit`?** Recommended: at once. The corpus change is small, and an optional marker protects nothing.

## Acceptance tests

```nex
fn destroy(take data: Vec<u8>) { }

fn run(take a: Vec<u8>, take b: Vec<u8>) {
    destroy(take a)             // accepted
    destroy((take b))           // NX0102: a marker starts an argument, not an expression
}
```

| Case | Result |
|---|---|
| `destroy(packet)` | NX0212 at the argument |
| `destroy(take make())`, `pair(take n, n)` with `u32` | NX0212 |
| `peek(take packet)` on a `read` parameter, `Option.some(take packet)`, `print(take n)` | NX0212 |
| `destroy(make())`, `destroy(r?)`, `pair(n, n)` | Accepted |
| `destroy(take pair.first)` where the move is allowed | Accepted |
| `destroy(packet)` and `destroy(take packet)` on a `read` parameter `packet` | NX0211, and nothing else |
| `keep(take value)` with `value: T` and no `T: Copy` | Accepted |
| `file.close()?` | Accepted, unmarked |
| A function, a local and a field named `take` in argument position | Accepted, unchanged |
| `--emit=cfg` and `--emit=ir` with and without markers | The same but for source positions |

## Amendment, 2 January 2027: ruling 7

This replaces the ruling 7 that was accepted on 1 January 2027: "Write the marker, and NX0211 (or NX0210) still applies". Under it, `destroy(packet)` on a `read` parameter said "write `take packet`", and following that gave NX0211. The advice could never work.

Now a missing `take` is not reported where no marker could make the move legal. The call gets the error of the move itself, the same one as with the marker:

| Argument | Code |
|---|---|
| A `read` or `edit` parameter, or `self` in a method that does not take it or in a `drop` block | NX0211 |
| A binding that a `match` or a `match edit` lends a payload to | NX0211 |
| An element, `a[0]` | NX0211 |
| A field of any of these | NX0210 |
| A field of a field, `o.i.v` | NX0210 |
| A field of a struct with a `drop` block | NX0210 |

- What the place is decides, not what happened to it: a local that was already moved can be moved from in general, so a missing marker on it is still NX0212.
- The move rules run only on a program with no type error. Beside one, such a call says nothing until that error is fixed, as a marked one does.
- The move rules report nothing in code that is never reached, so neither spelling is reported there.
- A marker that is written where it does not belong (rulings 2 to 5) is still NX0212.
