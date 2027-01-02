# 0025. The typed IR, its traps, NX1001 and the test interpreter

- Status: accepted (by the owner on 26 December 2026)
- Date: 2026-12-26
- Amended by [ADR 0050](0050-vec-and-allocator-lowering.md): the interpreter grows a `Vec` by the shared schedule and takes stride and alignment from `ir::Layouts`.
- Amended by [ADR 0056](0056-match-payload-modes.md): a move out of a payload, and [ADR 0057](0057-drop-block.md): which values are held. Both are implemented.

## Context

A native backend (slice 10) needs a form of each body in which checks, moves and cleanup are explicit, and something to compare its results with. `nex_ir` depends on `nex_support` only, so the IR cannot reuse the checker's types.

## Decision

### Form

- A module has its own interned types, structs, enums (`Option`, `Result`, `IoError` and `AllocError` included), constants, read-only globals and functions. Every ID is a dense index.
- A function is typed slots and basic blocks. Each local and temporary of the graph is a slot; the IR is not in SSA form. A place is a slot or a global followed by dereference, field, element and payload steps.
- Instructions move, copy and compute values, lend them, check, build, call, set a case, drop and fail a test. A block ends with a jump, a branch, a case test, a return or unreachable.
- The checks of an index, a range, a bound from the end and an `assert` are instructions of their own, and stand before the element step or subview that needs them, which does not trap. Arithmetic has no check before it: `add`, `sub`, `mul`, `div`, `rem` and `neg` trap by themselves, as `ir.hpp` says for each. The built-in `buffer_push_reserved` traps `no_capacity` by itself, too. A backend must emit those traps. A conversion never traps, as its target holds every value of its source.
- A block that no path reaches is empty and ends with `unreachable`. The ownership check does not look at what such code does, so its instructions might not verify.
- `drop` names a place of a type with cleanup. A drop flag is an ordinary `bool` slot.
- `verify` checks IDs, the types of places and operands, one terminator for each block and that a drop has something to clean up. `print` writes no spans and no type, struct or enum IDs, and its text does not depend on the order in which the modules of a package are given. The text is for people and tests and is not a stable format.
- Constants are a table of their own, in which parts are shared and a spread is never expanded. A `str` constant, and any constant with parts, is a global that its uses copy or view, so its size counts once. A part that one constant holds twice is made once at each use and copied, so its defaults run once for both. Only what takes the default of a field is made at each use, by a call for each default, also of a field of `void`; the parts of it that take none are globals.
- `fail_test` takes the error that ends a test, or nothing for an error of `void`. The reference says that such an error fails the test after cleanup, so a backend finds what it reports of the error at the instruction, cleans the error up, runs the drops that follow, and records the failure where the test function returns. A trap before that ends the run with no such failure. A failed expectation is recorded at its call, and the test goes on.

### Traps

`TrapKind` is `overflow`, `zero_divisor`, `index`, `range`, `assertion` and `no_capacity`. A signed minimum divided by `-1` is `overflow` ([ADR 0026](0026-cleanup-and-division-rulings.md)). A from-end bound past the length is `index` for an index and `range` for a range, not `overflow`, although the reference lists no separate trap for it.

### NX1001

Group 10, "lowering", has `NX1001`, "not lowered yet": a limit of this compiler and not a rule of the language ([registry](../contracts.md#diagnostic-codes)). It is reported once for each function, at the first construct that has no IR, or at the name of a generic function. Among them are floating point, generic bodies and calls of them, instances of generic types of the package, built-ins outside the [scope](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-9-lowering.md#spec), a constant of a type with cleanup, a view of a constant that leaves out a field default, a constant whose omitted default leads back to it, and `expect.error` where the error type is `void`. Only `nex check --emit=ir` and `nex build` lower, so `nex check` alone never reports it.

### The test interpreter

`nex_ir_eval` in `tests/ir/` runs one function of a verified module. It is test code, not a product.

- Each value is held or empty, and so is each part of a value. A run ends with a value, a trap, a fault or a limit (steps and call depth).
- A fault reports what a native program could not: a read, copy, move or drop of an empty value, a held owner that is overwritten, a function that returns while a slot other than its result holds an owner, a write to a global, a call of a function without a body, and `unreachable`.
- A move out of a payload empties the whole value. An enum that is built in place counts as held only after its case is set. Drops take fields, payloads and elements from the last to the first, and a `Buffer` after its elements.
- A trap ends the run at once, with no further event. The call stack is explicit.
- The outcome has each failure of a test, with its call site and copies of its values, and an event marks where it was recorded among the cleanups.
- A `Buffer` holds at most `2^63 - 1` bytes, what an `isize` counts, because the distance between two elements must fit an `isize`. A reserve or a push past that gives `.err(AllocError)`, is found by a division before anything can wrap, and leaves the `Buffer` as it was. The size of an element is that of its parts without padding, so the layout of a backend may refuse a little earlier, never later. An element of no size is limited by its count alone.
- `File`, `Buffer` and `String` are fakes. A script says which open, close or allocation fails. The events are open, close, cleanup, allocation, entry to a function and the record of a failure.
- `expect_error` takes a reference to each of its arguments and takes neither: lowering emits a `ref` for each and drops them by the cleanup plan.

**What it cannot see.** It judges "held" by the value and not by the type, so a drop that is missing only where the active case owns nothing, as in `.err` of `Result<File, E>`, is not reported. A test of cleanup therefore needs an owning value on each path that must drop.

## Consequences

The native backend reads the same IR and can be compared with the interpreter on results, traps and cleanup events. A mistake that lowering and the interpreter share is not found by running them together, so expected values and event orders in tests are written by hand from the reference. The reference says that `str` slices start and end on character boundaries. The owner ruled on 26 December 2026 that a bound off a boundary traps `range`; the instruction that checks it, `check_boundary`, amends the list of checks above ([ADR 0028](0028-native-code.md)).
