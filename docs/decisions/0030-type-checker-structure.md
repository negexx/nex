# 0030. The structure of the type checker

- Status: accepted by the owner on 29 December 2026
- Date: 2026-12-27

## Context

One class, `Walker`, holds the walk of the bodies and most rules of slices 5 and 6 ([spec](../specs/2026-12-26-slice-5-refactor.md)). The stages before the walk reached it through three `std::function` members of `Context`, which `analyze` set one by one after both objects existed. Two catch-all templates took any node kind without an overload, so a new kind would have compiled and been typed as an error, or skipped.

## Decision

- **One walk stays.** It is iterative, with one stack of work ([ADR 0010](0010-syntax-tree-and-recovery.md), [ADR 0012](0012-type-checking.md)).
- **`work.hpp` holds the items that stand for a node and what they share:** the work of an expression, a statement and a length, the sites of views, and the form and callee of a call. `walker.hpp` includes and exports it. It names `GenericSignature` without defining it.
- **One interface leads back to the walker.** `LengthsAndCopies`, in `context.hpp`, evaluates a length, types the lengths that wait, and says whether a type is `Copy`. `Walker` is `final`, implements it, and registers itself in `Context::walker` in its constructor. It is neither copied nor moved, and it lives for as long as the context is used.
- **A `Context` without a walker is valid.** Unit tests make one. A length that is not a literal is then an error, and no type is `Copy`.
- **Every node kind of an expression and a statement is named by an overload.** `ErrorExpr` gets the error type and `ErrorStmt` does nothing. A new kind does not compile until it has an overload.
- **Rules that need no walk own their memos.** Each is a class whose header does not include `walker.hpp`: `BlockEndings` (whether a block completes), `CopyTypes` (whether a type is `Copy`, and whether an enum has no payload) and `MemberTables` (the members that a built-in type and the constraints of a type parameter give). The walker owns one of each, and keeps functions of the old names where the generic files call them.
- **The declarations are three files:** `written_types.cpp`, `declarations.cpp` and `containment.cpp`. `declarations.hpp` still declares what others call, and `containment.hpp` the one check that `declarations.cpp` asks for.
- **`walker.hpp` keeps the generic, inference and requirement types** under their names until slice 6 moves them. Done: slice 6 moved them ([ADR 0032](0032-generic-inference-boundary.md)), and `walker.hpp` includes their headers.

## Alternatives

- **Keep the three hooks.** Each can be forgotten on its own, and nothing says that they come from one object.
- **Pass the walker to the declarations as a parameter.** Every function between `declare_types` and an array length, and every caller of `conforms` and `check_use`, would carry it.
- **A public virtual destructor in the interface.** Nobody owns the walker through the interface, so the destructor is protected and not virtual, and such a delete does not compile.

## Consequences

- The three calls are virtual calls in place of calls through a `std::function`.
- What only needs the work items or a callee can include `work.hpp`, which is much smaller than `walker.hpp`.
- An `analyze` that forgets to connect the walker is no longer possible: making it is enough.
