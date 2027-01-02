# 0057. The `drop` block in the compiler

- Status: accepted by the owner on 31 December 2026 ("accept"), with the recommended answer to every open question. Implemented: every row, row 17 as its amendment says. Row 12 was amended on 1 January 2027 with the owner's agreement
- Date: 2026-12-31
- Amends: [ADR 0024](0024-cleanup-plan.md) (which types have cleanup), [ADR 0025](0025-ir-form-and-interpreter.md) ("held" judged by the value), [ADR 0028](0028-native-code.md) (drop functions)
- Follows: [ADR 0021](0021-feature-audit-rulings.md) (rulings 17 and 40), [ADR 0042](0042-must-finish-types-and-the-drop-block.md), [ADR 0055](0055-field-moves-and-replace.md), [ADR 0056](0056-match-payload-modes.md)

## Context

A struct cannot run its own cleanup. ADR 0042 decides what the block means. This record says how it is written, checked and run. Today a type has cleanup only if it holds a `Vec`, `String` or `File` (`compiler/analysis/ownership/cleanup.cpp:46-48`, `:754-793`), and the interpreter looks for owners in the value and not in the type (`tests/ir/eval.cpp:130-146`).

## Decision

### Syntax

```text
struct_member = { attribute [ NL ] } ( field | method_decl ) | drop_block
drop_block    = "drop" block
```

| # | Question | Ruling | Code |
|---|---|---|---|
| 1 | The word | `drop` opens the block only at the start of a struct member and before `{`. A field `drop: bool`, a method `fn drop()` and any other name stay legal | |
| 2 | `pub` or an attribute before it | Rejected | NX0102 |
| 3 | In an enum, interface or `impl` | Rejected. ADR 0042 leaves an enum undecided | NX0102 |
| 4 | A second block in one struct | Rejected at the second, with a note at the first | NX0303 |
| 5 | Calling it | There is no name to call | |
| 6 | A generic struct | May have one. It checks, and its use in `nex build` stays NX1001 as for all generic code | |

### The body

It is checked as an `edit fn` with no parameters, no result and no `throws`. Bare field names work.

| # | Form | Result |
|---|---|---|
| 7 | `return` | Accepted. The fields are cleaned after it |
| 8 | `return v`, `throw`, `?` | NX0504, NX0503, NX0502, as in any such function. `match` and `catch` work |
| 9 | Reading, changing, assigning or replacing a field, `edit` methods of a field, `match edit` on one | Accepted |
| 10 | Moving a field, by any form of ADR 0055 or 0056 | NX0210. The message suggests an `Option` field and `replace` |
| 11 | Reading `self`, or calling a `fn` that reads it | Accepted |
| 12 | `self` as an `edit` argument (`replace` included), or an `edit fn` on it | NX0207: "`self` cannot be changed as a whole in its `drop` block". `self = v` is NX0102, as the syntax has no such assignment; if it gains one, it is NX0207 |
| 13 | Moving `self`, or a `take fn` on it | NX0211 |

Rows 12 and 13 hold for `self` only. Another value of the same type is an ordinary value.

### The type

| # | Question | Ruling |
|---|---|---|
| 14 | Cleanup | A struct with a block has cleanup, even if its fields need none and even if it has none. So has every type that holds one |
| 15 | `Copy` | Never. No struct is `Copy` today |
| 16 | Field moves | NX0210 anywhere, also in its own `take fn`. No word gives up the block |
| 17 | Constants | Superseded by the [amendment of 1 January 2027](#amendment-constants-1-january-2027): nothing that is evaluated at compile time builds a struct with a block. It was: `nex check` accepts one as today, and `nex build` says NX1001, as for every constant of a type with cleanup |
| 18 | Checked interface | "Has a `drop` block" is a fact of the struct, private structs included, since it decides what a caller may move and what is cleaned |

### When it runs

| # | Event | Ruling |
|---|---|---|
| 19 | A value is cleaned | The block, then the fields in reverse declaration order |
| 20 | Where | Wherever a value is cleaned today: scope end, end of a `take fn`, overwriting, `_ =`, a temporary, an unbound payload, `clear`, `truncate` once it is built, a failed `push` or `insert`, and each element of an array or `Vec`, last first |
| 21 | Not run | On a move, on `replace`, and for a struct whose literal was left early. Its parts are separate temporaries until then, and are cleaned as such |
| 22 | Exits | `return`, `throw`, `?` and leaving arms, through the plan of ADR 0024. A value perhaps moved is guarded by its flag |
| 23 | Count | Once for each fully built value on every path that does not trap |
| 24 | A trap, also inside a block | The process ends. No more blocks run and no more fields are cleaned |
| 25 | A block that makes a value of its own type | Accepted. It recurses, and may overflow the stack, as deep nesting already can. Without an end, a release build may also hang, where the optimizer makes a loop of the recursion (suspected, not seen) |

### Graph, IR and backends

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 26 | Graph | One for each block, of a new kind, with `self` as an `edit` parameter. The whole-`self` rules read that kind | A hidden `edit fn`, which name lookup could find |
| 27 | IR | A struct may name a function: one parameter, a reference to the struct, and no result. The printer shows it and the verifier checks its signature | A new instruction at each drop, which the cleanup inside a `Vec` or an enum could miss |
| 28 | `Drop` | Its meaning becomes "block, then fields", for every value inside the dropped one | |
| 29 | Both cleanup answers | `CleanupTypes::needs` and `ir::CleanupMemo::needs` say yes for such a struct. They must agree | |
| 30 | Interpreter | Cleanup follows value and type together. Each block runs in its own frame, on the value in place, and its fields wait until it returns. Work that a built-in starts, such as `clear`, does the same. The checks for a value overwritten or left at return count such a struct as an owner | Looking for resources only, which does not see a lost block |
| 31 | Native | The internal drop function of the struct calls the block first, then does what it does now (`compiler/llvm/cleanup.cpp:86-96`). Elements of size zero still get one call each | |

### Amendment: constants, 1 January 2027

Ruled by the owner, in place of row 17. A constant has no end at which a block could run, and `const n: u8 = Guard { n: 1 }.n` builds a struct that no value of the program holds, so its block would never run and nothing would say so.

| # | Question | Ruling | Code |
|---|---|---|---|
| 32 | A constant, a const of a body, an array length or a `comptime assert` that builds a struct with a block | Rejected by `nex check`, at the struct literal. The form is no constant expression, as a call of a function is none | NX0701 |
| 33 | One that builds it as a part: a field, an element, a payload, an instance of a generic struct, or the side of `&&` or `\|\|` that is not evaluated | Rejected likewise | NX0701 |
| 34 | One whose literal leaves out a field with a default that builds it, read or not | Rejected, at the literal that leaves it out. A default that is no constant expression, such as a call, is not followed: it is judged by its result type, and rejected where that may hold such a struct. A value with a block that the called function builds and cleans itself is not seen | NX0701 |
| 35 | A constant whose type may hold one and whose value does not, such as `.none` of an `Option<Guard>` | Accepted. `nex build` says NX1001, as for every constant of a type with cleanup | |

The default of a field may still build one. It runs where a function builds the value, which then has an owner.

## Reasons

- One place in the interpreter and one in native code run the block, so every way to clean a value reaches it.
- Forbidding whole changes of `self` keeps "exactly once" true without a check at run time.

## Consequences

- Types that wrap a resource can be written in Nex. Closing early is a field that says so ([ownership proposal](../proposals/language/ownership.md)).
- Adding a block to a published struct can break callers that move its fields.
- `Drop` in the IR may run user code. No reader of the IR may treat it as free of effects.
- `MemberData` and `GraphKind` each get one more alternative, and `visit_graphs` reads every member as a method or a field (`compiler/analysis/flow/lower.cpp:395-402`). After slice 7, the new graph uses its `BodyState`.
- The tie rule of [ADR 0049](0049-scoped-allocators-tied-owners.md) later checks the block as an `edit fn` that gains nothing.
- The contracts list of what the checked interface does not hold loses "`drop` blocks".

## Open questions

The owner accepted every recommendation on 31 December 2026.

1. **Are NX0207 and NX0211 right for `self` as a whole?** The spec rejects these forms and names no code. Recommended: yes. They are the codes for a place that cannot change and for a value that is not owned. *Accept?*
2. **Is a second block NX0303?** Recommended: yes, as for two members of one name. *Accept?*
3. **Does `--emit=interface` show the block?** Recommended: yes, as a line `drop` in a `pub` struct, without its body, since callers depend on it. *Accept?*

## Acceptance tests

```nex
struct Guard {
    log: Vec<u8>,
    active: bool,

    drop {
        if active {
            log.push(1) catch { }
            active = false
        }
    }

    take fn close() {
        active = false          // the block still runs, and does nothing
    }
}
```

Tests watch an effect of the block itself, such as its printed output or its call event, not only the release of a field.

| Test | Shows |
|---|---|
| Corpus: one case for each of rows 1 to 13 and 16 | Syntax and codes |
| A struct with a block and only `Copy` fields, and one with no fields | The block runs once. No resource is needed to see it |
| Each place of row 20, in the interpreter and in native code | One run each, before the fields |
| A literal whose second field fails with `?` | No block. The first field is cleaned |
| A value moved on one branch, one returned, one passed to a `take` parameter, one `replace`d | One run, at the last owner |
| Exits by `return`, `throw`, `?` and a leaving arm | Row 22 |
| Nested structs with blocks, an array, a `Vec` and an enum payload of them | Order of rows 19 and 20 |
| A trap in a block | The status of the trap, and nothing cleaned after it |
| Adding a block | The checked interface of the module changes |
