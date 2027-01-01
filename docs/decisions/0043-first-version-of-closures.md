# 0043. The first version of closures

- Status: refused (parked and superseded by [ADR 0060](0060-language-surface-and-ownership-simplification.md) until after Slice 13 monomorphization). Previously accepted by the owner on 29 December 2026.
- Date: 2026-12-29
- Amends the [closures proposal](../proposals/language/closures.md), which is otherwise unchanged and not accepted
- Amends rule R of [ADR 0005](0005-statement-continuation.md) and [ADR 0010](0010-syntax-tree-and-recovery.md), and ruling 1 of [ADR 0021](0021-feature-audit-rulings.md) for closure literals

## Context

The [closures evaluation](../reviews/evaluations/closures.md) found that the proposal lets a closure store a view of a local into a captured variable, gives function types parameter modes that contradict accepted rules, and is wider than any accepted use needs. Ruling 38 of ADR 0021 makes closures the first delayed feature to design.

## Decision

**Where.** A function type is written only as the type of a parameter. A closure literal is written only as the argument for one. A top-level, non-generic function may be passed by name in the same place. The result of a function type contains no view (NX0208). The parameters of a function type have modes and follow the rules of function parameters.

**Using such a parameter.** It may only be called, or passed on to another function-typed parameter: not stored, returned, assigned, replaced, passed to a type parameter, or used inside a closure literal, by capture or by call. A call is a use in its mode: a read, an exclusive edit or a move. A `take op` may only be called or passed to a `take` parameter, once in total. An `edit op` may only be passed to an `edit` parameter. A read `op` may be passed to a read parameter.

**Captures are loans.** Each capture is a read or edit loan of the captured local or field, from where the closure is written until the call returns, and counts as an argument of that call (NX0204, NX0201). A `take` capture moves or copies the value, and what its views read stays lent until the call returns, as for any argument. The body is checked as though it may run any number of times, zero included; for a `take` parameter it runs at most once.

**Views.** A view of storage that the closure is lent or owns cannot be stored in or through a capture, or returned (NX0202). That storage is anything reached through a closure parameter, a local of the closure, or an owner or `ViewMut` captured by `edit` or `take`. Through a closure parameter, only static data or a view reached through a `read` or `edit` closure parameter may be stored. Any other view stored in or through an `edit` capture is added to what that captured local holds, with every source it has, a view value copied from another capture included. The call removes nothing that the local held before.

**Modes.** The function type is `fn(T) -> U`, with no `edit fn` or `take fn`. The parameter's mode says what the callee may do: `op: fn` only reads captures, `edit op: fn` may change them, and `take op: fn` may consume them and calls it once. A literal closure needs no `edit` at the call, since its capture list is the mark.

```nex
fn each(edit op: fn(u32)) { ... }

var total: u32 = 0
each([edit total] x => { total += x })
```

**Body.** `return` leaves the closure, and so does `?`. In a method, a capture names a field bare, as in `[edit count]`, and borrows that field only. `take` captures are released in reverse order of the capture list. A `Result` or a `@must_finish` value cannot be a `take` capture. A closure without `throws` fits a parameter `fn(..) throws(E)`.

**Cost.** A function-typed parameter is specialized: no allocation and no indirect call. There is no `dyn fn`.

**Threads.** A thread start accepts only a closure literal or a named function, never a function-typed parameter. The literal's captures are all `take` and hold no loan.

**Parsing.** Nex now has a function type, so rule R does not act on `fn` followed by `(`. The implementation adds a test with `fn(` at the start of a line inside a parameter list.

## Reasons

- A closure that cannot be kept cannot outlive what it borrows.
- The three access modes already say what a callee may do.

## Alternatives

- **The whole proposal at once:** local bindings and storage through generics, with their borrow rules.
- **Named functions only:** no lifetime questions, and no borrowed context.
- **No closures:** interfaces and structs work, at about ten lines for each use with its own context.

## Consequences

- `let add = x => x + 1` is rejected, and so are iterator pipelines, returned closures and key functions that return a view.
- `return` after `=>` leaves the closure, while in a `match` arm ([ADR 0039](0039-enum-methods-and-leaving-arms.md)) it leaves the function.
- Build it after call-site `edit`, field-precise loans and specialization.
- Not decided here: local bindings, function types whose result borrows, fallible versions of library functions, and `CFn`, which stays separate.
- **Revisit** if real callers of locks, sorting and filtering are as clear with a named function or a loop, or need a bound closure.
