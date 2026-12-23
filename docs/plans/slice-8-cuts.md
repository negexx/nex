# View cuts: implementation plan

**Planned 23 December 2026, not yet approved.** Base `e429683`. Behaviour: [change record](../changes/slice-8-cuts.md). Rulings: [ADR 0022](../decisions/0022-view-cuts.md). Written from reading the code; nothing was run. What the steps of pull request 1 gave when built is in the [change record](../changes/slice-8-cuts.md#results-pull-request-1).

## Design

The new rules go in the existing header pass (`compiler/analysis/view_headers.cpp`). Once no struct field can hold a view, no accepted body contains a view holder, so the holder code is dead. Each cut has a step that changes behaviour and rewrites tests, then a deletion step that may change no test.

Rejected: rejecting holders only at their use (keeps the machinery); keeping the code dormant for returnable view structs (they need origins per field, which it lacks); a new static temporary kind in the lowering (changes CFG goldens and ADR 0015); one pull request with the generics cut.

**Keep:** the `Holder` graph (any temporary or binding with a view), `Change::through`, `Holder::stored` and `leave_to_caller` (`w[0] = v` through `edit w: ViewMut<View<u8>>` stays legal), the multi-source `Aggregate` loop (`.some(p[..])`), field paths and the conservative counter, and the field branches of `kind_at` and `type_of`.

## Gates

- **Before C1:** ADR 0021 and the audit documents are on `main`, and this branch is rebased on them.
- BUILD: `cmake --build --preset clang-cl-release -j 6 --target all format-check`
- TEST: `ctest --preset clang-cl-release -j 6 -R "^(Analysis|Flow|Ownership|nex_corpus)" -LE slow`
- WIDE, in C3 and C4: `ctest --preset clang-cl-release -j 6 -R "^(OwnershipScaling|Corpus)"`, since TEST skips both.
- A step that changes a corpus file also re-records the fuzz digest in `tests/unit/recovery_fuzz_test.cpp`.
- Every step writes its tests first. `clang-tidy` runs once, in C6. Steps run in order, one writer: they share headers, corpus counts and the build directory.

## Pull request 1: `slice-8-cuts`

**C1. Parameter modes of views.** medium / medium.
- First probe that `fn again(edit w: ViewMut<View<u8>>) -> ViewMut<View<u8>> { return again(w) }` is accepted; `var a = again(w)` then gives the local `ViewMut<View<u8>>` that the scope, loop, move and rebinding rows need.
- Unwrap `Option` and `Result` as `check_origin` does: `Option<ViewMut<u8>>` is rejected, `Option<View<ViewMut<u8>>>` accepted; test both. The fix text for a wrapped `ViewMut` does not suggest `edit`.
- `ViewRules::check_param` and `check_receiver` gain the two rules (NX0208), reusing `ViewFacts::view`, `known_type` and `report`. `take w: ViewMut` breaks both and gets one report. Fix text: "write `edit w`, or take a `View`"; for `take`: "a view is not owned, so read it".
- Modify: `compiler/analysis/view_headers.cpp`, `codes.hpp` (comment); unit tests `analysis_view_headers`, `analysis_arrays`, `analysis_aggregates`, `analysis_match`, `analysis_results`, `analysis_declarations`, `flow_builder`, `ownership_loans`, `ownership_mutability`; `tests/conformance/coverage.txt`.
- Corpus: create `fail/take_parameter_of_view.nex` and `fail/viewmut_parameter_without_edit.nex`; delete `fail/viewmut_read_parameter_passed_on.nex` and `fail/viewmut_read_parameter_written.nex` (143 cases, 158 files).
- Test care: change the shared helpers first (`seize`, `sink`, `take_view`, `own` in `ownership_loans_test.cpp`, `look` in `ownership_mutability_test.cpp`). Rows with `take w: ViewMut<View<u8>>` mostly become `edit w`. A row that needs a local `ViewMut<View<u8>>` takes it from `again(w)`.
- Check: BUILD, TEST.

**C2. Delete what only `take` views needed.** easy / low. No test changes.
- `ownership/roots.{hpp,cpp}` (`given_`, `given()`), `holders.cpp`, `loans.cpp`.
- Check: BUILD, `ctest ... -R "^Ownership" -LE slow`. A failure means the code was not dead: stop.

**C3. No struct field holds a view.** medium / high (test rewrite).
- `check_struct` reports any field with a view; `facts_from_parts` gives `view = false` for a struct, as for an enum; `view_parts` no longer asks `view_holders`, so `Box<Parts>` is not reported again as NX0602.
- Modify: `view_headers.cpp`, `constraints.cpp`; unit tests `analysis_view_headers`, `analysis_constraints`, `analysis_declarations`, `analysis_arrays`, `analysis_aggregates`, `analysis_constants`, `analysis_match`, `analysis_results`, `flow_builder`, `ownership_loans`, `ownership_places`, `ownership_mutability`, `ownership_scaling`; `coverage.txt`; count sites `tests/e2e/{CMakeLists.txt,run_corpus_case.cmake}`, `tests/unit/corpus_parse_test.cpp`, `tests/conformance/README.md`, `docs/contracts/conformance-corpus.md`.
- Create `fail/struct_holds_view.nex` (144 cases, 159 files).
- Test care: several owners behind one view stay covered, by a `var` view assigned on branches or a `match` join instead of `Two { a, b }`, also in both holder families of `ownership_scaling_test.cpp`. The reviewer maps each deleted row to its replacement.
- Also `docs/language/README.md` (case count). Check: BUILD, TEST, WIDE.

**C4. Delete the view-holder code.** medium / medium. No behaviour change, no CFG golden changes.

| File | What goes |
|---|---|
| `declarations.{hpp,cpp}`, `analysis.hpp`, `context.cpp` | `view_holders`, `Sought::view`, `Sought::sound_view`; `borrowable_holders` stays |
| `constraints.cpp`, `flow/modes.{hpp,cpp}` | Lookups in `view_holders` |
| `view_headers.{hpp,cpp}` | `ViewFacts::holder`, the `view_holders` parameter, holder branches for parameters, results, receivers |
| `ownership/places.{hpp,cpp}`, `moves.{hpp,cpp}` | `ViewTypes::holder`, `EventLog::stays`, the holder half of `HeldViews`; `array_of_views` stays |
| `ownership/roots.{hpp,cpp}` | `is_view_holder` |
| `ownership/loans.cpp` | The struct literal branch of `lent_to` (spreads stay), the holder test in `note_read` |
| `ownership/holders.cpp` | Field stores into a holder (`Change::whole` becomes `!through`), the `formed` of parameters, `carried` reduces to "not opaque" |
| `ownership/mutability.cpp` | The holder branch in `held` |
| `ownership/loans.{hpp,cpp}` | The field default message for a holder, and `analysis_` if nothing else reads it |

- Tests change only where they name a deleted member: `analysis_declarations`, `ownership_places`, `flow_builder`. `AViewHolderIsNotAnArgument` is deleted.
- Check: BUILD, TEST, WIDE.

**C5. Named constants are static.** easy / medium.
- `Roots` notes the temporaries that `flow::Const` with a `SymbolId` makes; `storage_at` returns the empty `HoldSet` for them, as for `static_view`.
- Modify: `ownership/roots.{hpp,cpp}`, `ownership_loans` and `ownership_mutability` tests, `tests/conformance/pass/static_data_views.nex`. Tests include a local const, a nested array, a struct field of a const and a const as a `catch` fallback.
- Check: BUILD, TEST.

**C6. Documents and gate.** easy / low.
- `docs/language/{reference.md,features.md}` ("Views stored in structs", "View holders stay local" and the struct literal loan rules shrink to one rule), `docs/contracts/diagnostic-codes.md` (NX0202, NX0207, NX0208, NX0602), `docs/{architecture.md,backlog.md,roadmap.md}`, `docs/decisions/0020-loan-checking.md`, pointers in ADR 0006, 0009, 0015, 0017 and 0019, `docs/decisions/0022-view-cuts.md`, `docs/plans/slice-8-loans.md`, the change record, the fuzz digest in `tests/unit/recovery_fuzz_test.cpp`.
- Check: BUILD, `ctest --preset clang-cl-release -j 6`, then once `cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0`, then branch review.

## Pull request 2: `exact-impl-cut` (its own change, after pull request 1)

**G1. NX0606.** medium / medium. `kExactImpl = code<606>()`, reported in `declare_impl` on the last pass only, at the target type, `Placement::signature`, by `is_exact_target`; the impl still counts in `conformance.cpp` (owner, 23 December 2026: skipping it would add NX0601 to the NX0606). Modify `codes.hpp`, `declarations.cpp`, `conformance.cpp`, `diagnostic-codes.md`, the analysis unit tests that use exact impls, `tests/unit/accepted_programs.hpp`, `fail/edit_method_on_view.nex` (target becomes `str`), count sites; create `fail/impl_for_exact_instance.nex`. The parser and name resolution keep the form.

**G2. Delete exact-method lookup.** medium / medium, no behaviour change: `exact_methods`, `declare_exact_method`, `exact_member`, `exact_may_supply`, `exact_static`, `begin_exact_call`, `written_methods` (`Conformances::exact` stays, for the counting), and the `ViewMut` receiver rule of C1 that G1 makes unreachable, in `declarations`, `conformance`, `context.hpp`, `aggregates.cpp`, `calls.cpp`, `expressions.cpp`, `walker.hpp`.

**G3. Documents and gate.** easy / low, as C6.

## Not planned: order-independent inference

ADR 0014 records several gaps with one cause in `generics.cpp` (`solve`, `asked_of`, `suspend`, `close_unfixed`): a hole that is closed cannot be reopened. It needs a spec (every argument permutation of each known gap has one outcome) and a measurement first; the worst scaling test already uses 77 s of 120 and 1,261 of 1,536 MiB.

## Review focus

1. `type W = ViewMut<u8>` in an interface and its impl: one report each, no NX0603.
2. `struct Parts { head: View<u8> }` used by an enum payload, `Box<Parts>`, a result and a method: one NX0208, at `head`.
3. An unused `struct Slice<T> { v: View<T> }`; `struct S { v: View<u8>, s: S }` gives NX0401 and NX0208 at two fields.
4. `const k`: `return k[1..]` clean, a `let` copy NX0202, `fill(k[..])` NX0207.
5. Exact impls declared over two passes, one with a computed array length: one NX0606 each.

## Back-out

C2 with C1, C4 with C3 and G2 with G1 revert in reverse order. C5 reverts alone.
