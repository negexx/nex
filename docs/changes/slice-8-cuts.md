# View cuts (rulings 32 and 36, ownership part)

Mode: critical. Decisions: [ADR 0022](../decisions/0022-view-cuts.md). Plan: [slice-8-cuts](../plans/slice-8-cuts.md). The exact-instance `impl` cut is a second change, in the same plan.

## Changed rules

### params · view parameters

Given a function, method, impl or interface signature, when a parameter or receiver is a view, or an `Option` or `Result` of one, then `take` is NX0208, and a `ViewMut` without `edit` is NX0208, one report per parameter.

- Example: `fn f(take v: View<u8>)` and `fn g(w: ViewMut<u8>)` are each rejected at the name.
- Stays: `take x: T`, `take` of an owner, `v: View<ViewMut<u8>>`, `ViewMut` results, `let x = w`.
- Error case: through `type W = ViewMut<u8>` in an interface and its impl, each written signature is reported once, with no NX0603 on top.

### fields · no struct holds a view

Given a struct field whose type contains a view, then the field is rejected, whether or not the struct is used: NX0208 at the field name, or the code it already gets for `[View<u8>; 2]` (NX0208 at the type) and `Box<View<u8>>` (NX0602).

- Example: `struct Parts { head: View<u8> }` is rejected; so is `name: str`.
- Stays: `Option<View>` and `Result<View, E>` as bindings and results.
- Error case: `enum E { a(Parts) }`, `Box<Parts>` and `-> Parts` add no second report.

### constants · named constants are static

Given storage of a named constant, a view of it may be returned or bound and outlives any local.

- Example: `const k: [u8; 2] = [1, 2]`, `return k[1..]` is accepted.
- Error case: `let a = k` then `return a[..]` stays NX0202; `fill(k[..])` stays NX0207.

## Removed

Holders of views in structs, and what only `take` view parameters needed, in the type checker, move checker, place checker and loan checker. No behaviour changes with the deletion.

## Consumers and invariants

`nex check` and its corpus are the only consumers. Every `pass/` case stays clean. A header error still stops body checks. The loan rules for plain views do not change: a test that loses its struct holder is rewritten with another source of several owners, not dropped.

## Exclusions

Returnable view structs, `edit` at the call site, order-independent inference, and any part 3 work.

## Rollback

Revert the deletion with the rule that made the code dead. The constants rule reverts alone.

## Results, pull request 1

Branch `claude/slice-8-cuts` over `bbf1917`. The three rules above are implemented.

Limits:

- A struct with a view field, which is rejected, still counts as borrowable storage. So a header can get a second report beside the field's NX0208: with `struct Parts { head: View<u8> }`, `fn f(edit p: Parts, edit b: Buffer<u8>) -> ViewMut<u8>` is also NX0206, as two parameters are eligible.
- A `match` on a named constant moves the scrutinee into a local. A view of a payload that is not `Copy` cannot be returned: beside the NX0210 of the binding, `return x[..]` is also NX0202 (conservative). A copied `str` payload, as of `const k: Option<str>`, is returned without a report.
- The unit rows on view field defaults (a default that views a named constant was NX0202; `str` and `Option<View<u8>>` defaults were clean) have no replacement, as such a field is now rejected.

Final gate on the uncommitted tree over `bbf1917`, `clang-cl-release` only: build and `format-check` passed; `ctest -j 6` with slow tests, 2628 tests, none failed, `NexFrontendMeasure.WrapperPassesAPathWithSpaces` left out and 8 tests that need links or non-regular files skipped; `clang-tidy` over the whole tree passed. `msvc-*`, `gcc-*` and Debug were not run. One fuzz assertion changed by the owner's choice: NX0103 has its own fixed input.

## Pull request 2: the exact-instance `impl` cut

### impl · no target with arguments or an array

Given an `impl`, when its target has type arguments or is an array, also through an alias, then it is NX0606 at the target, one report.

- Example: `impl I for Box<u8>` and `impl I for [u8; 2]` are each rejected.
- Stays: `impl I for File`, `str`, `String` and a plain struct or enum; `struct Box<T>: I`.
- Error case: with `struct S<T: I>`, a signature that uses `S<Box<u8>>` adds no NX0601 to the NX0606.

Removed: the lookup of methods of an impl for an exact type, and the `ViewMut` and wrapped-view cases of the receiver rule. Rollback: revert the deletion with the rule.

### Results, pull request 2

Branch `claude/quizzical-curie-ca3c29` over `9982e47`, `clang-cl-release` only. The rule above is implemented. The branch review asked for changes: stale corpus counts, a second report beside NX0606 for a target that is wrong in itself (`impl I for Box<View<u8>>`) and outdated document text. All are fixed.

Gate: build and `format-check` passed; `ctest -j 6` with slow tests, 2624 tests, none failed, `NexFrontendMeasure.WrapperPassesAPathWithSpaces` left out. `clang-tidy` over the whole tree found three missing includes in `constraints.cpp`; after adding them the build, `format-check`, `clang-tidy` on that file and the analysis and corpus tests (698) passed. `msvc-*`, `gcc-*` and Debug were not run.

Left in place: code that NX0606 makes unreachable and that the plan did not list ([ADR 0014](../decisions/0014-generics.md#consequences)). The branch review also noted, without running it, that a target with a length that has no type may still get a second report; that predates this change.
