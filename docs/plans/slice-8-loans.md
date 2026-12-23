# Plan: slice 8, part 2 (mutable places and loans)

**Approved by the owner** on 22 December 2026. Mode: critical. Spec: [slice 8](../specs/2026-12-22-slice-8-ownership.md). Rulings: [ADR 0017](../decisions/0017-slice-8-rulings.md), [ADR 0019](../decisions/0019-loan-rulings.md). Nothing here has been built or run: the corpus assignments, fixture hits and bounds are predictions from reading the code.

**Later change.** The [view cuts](slice-8-cuts.md) remove the view holders, `take` view parameters and view field defaults that steps below describe. This plan is kept as it was carried out.

Two pull requests, in order:

- **2a** (change `slice-8-places`, steps S1 to S5): declarations and mutable places. No loan solver.
- **2b** (change `slice-8-loans`, steps S6 to S12): loans and conflicts in one function. Starts after 2a is merged.

## Corpus: 25 pending = 22 here + 3 for part 3

| PR | Code | Cases in `tests/conformance/fail/` | Step |
|---|---|---|---|
| 2a | NX0206 | `viewmut_from_read_origin`, `viewmut_result_no_eligible_parameter` | S2 |
| 2a | NX0208 | `edit_param_holds_view`, `result_error_holds_view`, `result_error_holds_view_local` | S2 |
| 2a | NX0207 | `assign_to_let_binding`, `viewmut_read_parameter_passed_on`, `viewmut_read_parameter_written` | S3 |
| 2b | NX0204 | `edit_argument_and_converted_mention`, `exchange_same_buffer_twice`, `indexed_write_edit_in_index`, `indexed_write_edit_in_value`, `nested_edit_in_call` | S7 |
| 2b | NX0203 | `indexed_write_move_in_value`, `nested_move_in_call` | S7 |
| 2b | NX0201 | `catch_fallback_owner_consumed_while_live`, `row3_clear_before_view_last_use` | S8 |
| 2b | NX0209 | `viewmut_blocks_read` | S8 |
| 2b | NX0202 | `catch_fallback_view_of_local`, `return_binding_with_local_origin`, `row1_return_view_of_local_array`, `view_of_temporary_bound` | S9 |

Left for part 3: `inspect_clear_while_view_live` (its only loan comes through the result of a call), `return_binding_with_other_origin` and `select_field_returns_scratch` (NX0205). The two `catch_fallback` cases are reportable because the fallback's loan is formed in the function. `fail/return_edit_viewmut` stays NX0211.

## Design

- Header rules run with the other signature checks in `declare_types`, so a rejected signature is reported alone and its body is skipped. Body rules run in `ownership::check`, one graph at a time.
- Mutable places are a rule on each edit and store and need no solver.
- Each binding or temporary that can hold a view has a set of **roots**: the storage of a local, the storage of a statement temporary, or the opaque data of a view parameter. Roots spread along value flow to a fixed point, 64 at a time. A dependency keeps: shared or exclusive, the field path (for the counter), the forming span, and whether a named view binding supplied it.
- Holders are split into versions at assignments (pruned SSA over view-holding locals only, reusing `flow/dominators`), so rebinding a view releases its old owner. Backward liveness runs only for a holder and root that also have a possibly conflicting access.
- What a read gives follows the type of the borrowed place: an owner gives the root's storage, a view gives what the binding holds, a struct with both gives both. A `ViewMut` binding used as an argument also lends the binding itself, so `write_both(w, w)` is NX0204.
- An access counts: edit at the call or store, take at the move, read at the borrow, copy or view. An `edit` argument, an index base and a spread source are **reserved** from evaluation to consumer. Under an edit reservation reads are allowed, a nested edit is NX0204 and a nested move NX0203.
- Precedence at one access: NX0207 when the place is not mutable; then NX0201 when a named view binding supplies a live conflicting loan; then NX0203 for a nested move, else NX0204. A read under a live named `ViewMut` is NX0209. Related spans: where the view starts, then its last use.
- NX0202: returns and field defaults are judged where `$ret` or the default is initialised. Block ends use `EndScope` and report at the next use.
- **One diagnostic for one access, across both checkers.** At one span the merge in `ownership.cpp` drops a finding only against one from a different checker, in this order; the findings of `check_moves` among themselves stay as they are (ADR 0018: a rejected move counts as a use). The diagnostic limit and its note count what is left after the merge, with a test at limit 1 where a duplicate is past the limit. Order: NX0210 or NX0211, then NX0208, NX0207, NX0201, NX0203, NX0204. A rejected move moves nothing, so it is no `take` for the loan rules. So an NX0201 replaces the NX0203 of the loop rule at the same move (spec clarification 2).
- No call result carries a loan until part 3. Treating a call as borrowing all its arguments would reject valid programs.
- Liveness does not depend on the root: it is computed once for each holder version, 64 versions at a time. Roots are computed 64 at a time, and a batch of versions is matched against a batch of roots only where one of those roots has a possibly conflicting access. Nothing is stored for each pair of holder and root.
- Bounds (B blocks, I instructions, E value-flow edges, V holder versions, R roots): memory O(B + I + E); time O(ceil(V/64) x ceil(R/64) x (B + E)) in the worst case, after V and R are cut to those with a conflicting access. No per-block set of locals. Start and last-use spans are found only for kept diagnostics.

Rejected: flow-insensitive roots (false NX0201 after rebinding), a stored root set per holder (quadratic for a chain of views), dense block-by-local bits or a syntax walk (ruled out by the spec), and header checks inside `ownership::check` (they would cascade into bodies).

### Graph facts

A spread source is already borrowed until its `Aggregate`, and `EndScope` records block ends. An edit argument is not always a `Read`: a range of an owner converted to a `ViewMut` is passed as its `Subview` temporary. So reservations are found from the `CallInstr` arguments back through `Subview` and `Read`. To handle: a `ViewMut` temporary is known only by type, so the checker takes the type table; a range of a `ViewMut` borrows its base to edit even for `.len`, so strength comes from the consumer; `$ret` at `ReturnTerminator` is not a mention and must count as a use; `holds_view` ignores struct fields (S1); `from` is unresolved after name resolution (S2 resolves it for the header rule only).

## Readings (the owner can veto)

1. NX0207 is reported before any conflict at the same access.
2. `fresh().clear()` and `make().a = x` are NX0207. `fill(w[1..][1..])` is NX0207.
3. `.len` or an element read through a part of a `read` `ViewMut` parameter is accepted.
4. Pattern, `for` and `catch` bindings are not mutable, like `let`.
5. A `ViewMut` result with two eligible parameters and no `from` is NX0206 in 2a.
6. A holder receiver is reported at the method name.
7. A generic parameter with `Copy` never holds a view (NX0602 forbids the argument).
8. A write takes effect at the store, so `p[0] = v[0]` and `p[v.len - 1] = 1` are accepted when `v` is dead afterwards.
9. A nested conflict is reported at the later argument that contains it.
10. Two direct arguments of one root with an edit among them are NX0204 at the later one, a `take` included. NX0203 is for a move nested in an argument or index.
11. `packet.len` while a named `ViewMut` is live is NX0209.
12. `_ = parts` is a use of the views in `parts`.
13. A view of a named constant array is NX0202 when bound.
14. `str.bytes()` is a call result, so it carries no loan until part 3.
15. The counter is printed by a unit test over the corpus and adds no field to the JSON.
16. NX0210 and NX0211 win over every loan code at the same access, as for `consume(p)` where `p` is an `edit` parameter with a live view.
17. The elements of a `ViewMut` in a field of a holder are writable, as through a `ViewMut` binding: `h.w[0] = 1` with `let h` is accepted.

Where texts differ, the later ruling is followed and the step updates the older text: NX0201 wins whenever a named view binding supplies the loan (ADR 0017), not only when it is an argument; the reference's "not checked yet" note on index and spread rules goes in S7; its example `make().a = next()` is replaced, as `make()` is no mutable place.

## Steps

All steps run in order: they share headers, the pending corpus list and one build directory.

For every step: preset `clang-cl-release` in a shell with `vcvars64` and LLVM 23.1.7 first on `PATH`, as in [the part 1 plan](slice-8-moves.md). **BUILD** is `cmake --build --preset clang-cl-release -j 6 --target all format-check`; `ctest` takes `-j 6`. Tests are written first, with an accept test beside each rejection. A step removes from `tests/e2e/corpus_pending.cmake` the cases it starts to report.

### 2a: declarations and mutable places

**S1. View facts (no behaviour change).** View holding looks through struct fields, enum payloads and type arguments; a second fixpoint, "contains borrowable storage", where a bare `T` does not. Add `kReturnedOrigin` (206), `kImmutablePlace` (207), `kHeldView` (208) and `DeclaredTypes::borrowable_holders`.
`Analysis` gains `view_holders`, moved in `finish()`, so that `Modes` can read it.
Files: modify `compiler/analysis/{codes.hpp,declarations.hpp,declarations.cpp,constraints.cpp,analysis.hpp,context.cpp}`, `compiler/analysis/flow/{modes.hpp,modes.cpp}`, `tests/unit/{flow_builder_test.cpp,analysis_declarations_test.cpp}`.
Reuse: the `view_holders` fixpoint, `HeldParameters`, `view_bearing`. Blocked by: none. Rating: medium, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^(Flow|Analysis)" -LE slow`. A changed flow golden stops the step and is explained.

**S2. Header NX0208 and NX0206, written local types.** For functions, methods, impls and interface signatures. NX0208: `edit` parameter holding a view (a plain `ViewMut` is allowed); holder as parameter, receiver or result; view in `throws` or any `Result` error, in an enum payload, array or `Buffer` element, or public field; a field containing a holder; `edit fn` in an `impl` on `View`, `str` or an `Option` or `Result` of one. NX0206: a result bearing a `ViewMut` whose origin, named by `from` or the single eligible one, is not an `edit` parameter or receiver. A written local type is NX0208 in unreachable code too, without stopping the body. A `const` whose type is an array of views is NX0208, written or inferred, at module and local level (ADR 0019). NX0602 wins: `fn b(x: Box<View<u8>>)` gives NX0602 alone. An interface receiver is eligible, so `interface I { edit fn all() -> ViewMut<u8> }` is accepted. An unannotated `const` gets its type later, in `check_constants` or `check_bodies`, so it is judged after them. Tests name each of these.
Interface: `check_view_headers(Context&, const HeldByValue&)`, `check_written_views(Context&)` for what is judged after the bodies; `effective_origin(..) -> std::optional<Origin>` with `Origin{std::uint32_t parameter; bool self}`.
Files: create `compiler/analysis/view_headers.{hpp,cpp}`, `tests/unit/analysis_view_headers_test.cpp`; modify `compiler/analysis/{CMakeLists.txt,declarations.cpp,analyze.cpp}`, `tests/unit/CMakeLists.txt`, `tests/e2e/corpus_pending.cmake` and the fixtures `tests/unit/{analysis_arrays,analysis_results,flow_builder,analysis_constraints,analysis_constants,analysis_declarations,analysis_match,analysis_aggregates}_test.cpp`.
Change a fixture only when it now breaks a rule, to a legal equivalent where one exists, else expect the new code. Blocked by: S1. Rating: hard, medium.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^(Analysis|Flow|Ownership|nex_corpus)" -LE slow`.

**S3. NX0207, mutable places.** Check every edit borrow, edit view and store. Mutable roots: `var`, `edit` or `take` parameter, `self` of an `edit` or `take` method; the elements of a `ViewMut` are mutable through a `let`, `var`, `edit` or `take` binding. Not mutable: `let`, pattern, `for` and `catch` bindings, `read` parameters, temporaries and call results, any path through `View` or `str`, and assignment to an `edit` `ViewMut` parameter or its `self`. A part of a `ViewMut` is allowed only as an `edit` argument or the base of an immediate element read, write or `len`. A store to the hidden loop counter is exempt.
Interface: `check_mutability(const flow::Graph&, const Analysis&) -> std::vector<Violation>` in `ownership::detail`. `ownership.cpp` merges the findings of all checkers per graph by source position under one shared limit and one "not reported" note.
Files: create `compiler/analysis/ownership/mutability.{hpp,cpp}`, `tests/unit/ownership_mutability_test.cpp`; modify `compiler/analysis/ownership/ownership.cpp`, `compiler/analysis/CMakeLists.txt`, `tests/unit/{CMakeLists.txt,ownership_moves_test.cpp,ownership_places_test.cpp}`, `tests/e2e/corpus_pending.cmake`.
Tests: each root kind both ways; `fill(s[1..])` with `s: str`; a chain crossing a `View`; `return w[1..]`; `fill(whole_mut(p)[1..])` clean; `pass/for_ranges.nex` clean; limit 1 with a move error and an NX0207. Blocked by: S2. Rating: medium, medium.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^(Ownership|nex_corpus)" -LE slow`.

**S4. NX0208 in bodies.** Judged at `Aggregate`, `Init`, `Store`, call arguments and `Read`, since a temporary is passed on with no `Read`. Every array aggregate with view elements that is not static data is NX0208, one used in place (`see([v])`) included. A holder that is moved, passed, returned, assigned, stored in another value or bound other than from its literal is NX0208. `_ = parts` is a use, not a move to report. A rejected move moves nothing. Reached code only. A temporary holder read in place stays clean.
Tests, one each: `let names = ["a", "b"]` with no annotation, `let list = [input]`, `see([v])`, `[v][0]`, `.some(Parts { .. })`, `[Parts { .. }]`, `p = Parts { .. }` on a `var`, `let q = p`; clean: `_ = parts`, `Parts { .. }.head.len`, `let names: View<str> = ["a", "b"]`.
Files: modify `compiler/analysis/ownership/{places.hpp,places.cpp,moves.hpp,moves.cpp,ownership.cpp}`, `compiler/analysis/{analysis.hpp,declarations.cpp}` (a query for which types hold a view), `tests/unit/{ownership_places_test.cpp,ownership_moves_test.cpp}`. Blocked by: S3. Rating: medium, medium.
Check: as S3.

**S5. 2a corpus, documents and gate.** New cases `fail/fill_part_of_str.nex` (NX0207), `fail/viewmut_part_bound.nex`, `fail/edit_method_on_view.nex` and `pass/viewmut_part_as_edit_argument.nex`. Update counts, fuzz digest, coverage, registry, reference, features, architecture and the change record; each says what is still unchecked.
Files: create the four cases; modify `tests/e2e/CMakeLists.txt`, `tests/unit/{corpus_parse_test.cpp,recovery_fuzz_test.cpp}`, `tests/conformance/{coverage.txt,README.md}`, `docs/contracts/{conformance-corpus.md,diagnostic-codes.md}`, `docs/language/{reference.md,features.md,README.md}`, `docs/{architecture.md,backlog.md}`, `docs/changes/slice-8-ownership.md`.
Blocked by: S4. Rating: easy, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6`, then once `cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0`, then task and branch review.

### 2b: loans

**S6. Prefactor: shared solver parts (no behaviour change).** Move `Point`, `Edges` and `edges_of`, and `source_order` out of `moves.cpp`.
Files: create `compiler/analysis/ownership/walk.{hpp,cpp}`; modify `compiler/analysis/ownership/moves.cpp`, `compiler/analysis/CMakeLists.txt`. Blocked by: 2a merged. Rating: easy, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^Ownership"`.

**S7. Roots and conflicts inside a statement (NX0204, NX0203).** Roots, value-flow edges of temporaries, reservations and conflicts at calls, stores, index operands and spreads. A reservation covers every instruction on a path from its `Read` or `Subview` to the instruction that consumes it, across blocks, found by walking back from the consumer; an event on a path that never reaches the consumer is outside it. The walks are batched, 64 reservations at a time. Named bindings are recorded as suppliers but not judged: until S8 a conflict that one supplies is left unreported, not given the wrong code.
Interface (`ownership/loans.hpp`): `enum class RootKind : std::uint8_t { local, temporary, opaque };`, `struct Hold { RootId root; bool exclusive; bool named; Span formed; };`, `Findings check_loans(const flow::Graph&, const Analysis&, const names::Resolution&, std::size_t limit);` (the `Analysis` answers which struct types hold a view), and `Violation` gains `bool conservative{}`.
Files: create `compiler/analysis/ownership/{roots,loans}.{hpp,cpp}`, `tests/unit/ownership_loans_test.cpp`; modify `compiler/analysis/ownership/{ownership.cpp,moves.hpp}`, `compiler/analysis/{codes.hpp,CMakeLists.txt}`, `tests/unit/CMakeLists.txt`, `tests/e2e/corpus_pending.cmake`.
Tests: `data[replace(data, other)]`, `[..a, change(a)]`, `exchange(p, p)`, `write_both(w, w)`, a nested move in a call, index and value; `write_both(p[1..], p[..1])`, `resize(p, g() catch empty_out(p))` and `put(p[0], match o { .some(_) => empty_out(p), .none => 0 })`; clean: `p[0] = p[1]`, `p[p.len - 1] = x`, `resize(p, p.len)`, `fill_n(p[1..], p.len)`, and an edit of `p` in an arm that returns before the call. `fn g(edit first: Buffer<u8>) { resize(first, consume_len(first)) }` gives NX0211 alone. Blocked by: S6. Rating: hard, high.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^(Ownership|nex_corpus)" -LE slow`.

**S8. Live views (NX0201, NX0209).** Holder versions, the root fixed point through loops and joins, backward liveness, precedence, related spans, one NX0201 for each conflicting access. A field store into a holder adds roots and removes none.
Files: create `compiler/analysis/ownership/holders.{hpp,cpp}`; modify `compiler/analysis/ownership/{loans.hpp,loans.cpp,ownership.cpp}`, `compiler/analysis/{codes.hpp,CMakeLists.txt}`, `tests/unit/ownership_loans_test.cpp`, `tests/e2e/corpus_pending.cmake`.
Reuse: `flow::detail::Dominators`, `successors`, `mentions_of`, the walk of S6.
Tests: rebinding releases; a join of two owners; a loop with one report; `v[empty_out(packet)]`; `append_view(packet, v)`; `_ = r`; a holder with two fields; all three spans; the same caller against two bodies of one callee. Exactly one diagnostic each: a named view live across `consume(p)` with `edit p` (NX0211), and across `consume(p)` in a loop with `take p` (NX0201). Blocked by: S7. Rating: hard, high.
Check: as S7.

**S9. NX0202 in one function.** Returns, `take` view parameters, field defaults, temporaries bound by `let` or assignment (only where a named binding began before the temporary; join locals do not count), block ends. `$ret` is judged once, so one `return v` gives one report.
Files: modify `compiler/analysis/ownership/{loans.cpp,holders.hpp,holders.cpp}`, `compiler/analysis/codes.hpp`, `tests/unit/ownership_loans_test.cpp`, `tests/e2e/corpus_pending.cmake`.
Tests: also static data, `const unit: str` and a returned view of a `read` parameter stay clean; `let body = input[1..]` then `return payload(body)?` is clean, and so is `let n = (match flag { .some(_) => pass(b)[..1], .none => input }).len`. The pending list then holds exactly the three part 3 cases. Blocked by: S8. Rating: medium, high.
Check: as S7.

**S10. Counter of conservative rejections.** A conflict is conservative when the loan's path and the access's path split at different fields. A program counts when all its errors are conservative. A unit test over `tests/conformance/fail` prints and asserts the count by cause: disjoint fields, and more than one origin (0 until part 3). The test name must not start with `nex_corpus`. New case `fail/exchange_disjoint_fields.nex`, with its counts.
Files: create `tests/unit/ownership_corpus_test.cpp`, the case; modify `compiler/analysis/ownership/{ownership.hpp,ownership.cpp,loans.cpp}`, `tests/unit/{CMakeLists.txt,corpus_parse_test.cpp,recovery_fuzz_test.cpp}`, `tests/e2e/{CMakeLists.txt,run_corpus_case.cmake}`, `tests/conformance/{coverage.txt,README.md}`, `docs/contracts/conformance-corpus.md`. Blocked by: S9. Rating: easy, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^(OwnershipCorpus|Corpus\.|CorpusChecker|RecoveryFuzzInputs|nex_corpus)"`.

**S11. Corpus, documents, ADR 0020.** Cases for the two memory-safety probes still missing (`fail/index_replaces_base.nex`), `fail/spread_source_edited.nex`, `fail/index_edits_viewed_owner.nex`, `pass/index_reads_own_length.nex`, `pass/view_rebound_before_edit.nex`. Counts, digest, coverage, registry, reference and status texts. ADR 0020 records the solver design as Proposed.
Files: create `docs/decisions/0020-loan-checking.md` and the five cases; modify the list of S5, plus `docs/plans/memory-safety.md` and `docs/roadmap.md`. Blocked by: S10. Rating: easy, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -LE slow`, then `ctest --preset clang-cl-release -j 6 -R "^RecoveryFuzzInputs"`.

**S12. Scaling tests and 2b gate.** Generated programs at N and 2N, in the style of `ownership_scaling_test.cpp`: many views of one owner; many owners joined into one view; many arguments of one root; many arguments of many roots, each family with a branch in its last argument; deep loops; a chain where each view adds an owner; one binding given a view of each of N owners on N branches, used, then each owner cleared.
Files: modify `tests/unit/ownership_scaling_test.cpp`, `docs/changes/slice-8-ownership.md`. Blocked by: S11. Rating: medium, medium.
Check: BUILD, `ctest --preset clang-cl-release -j 6`, then once `cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0`, then task and branch review.

MSVC, GCC and Debug presets run only with the owner's approval.

## Acceptance criteria

| Spec criterion | Step |
|---|---|
| `let body = input[1..]`, `return payload(body)?` clean | S9 |
| The 22 cases report at their line; every `pass/` case is clean | S2, S3, S7 to S9 |
| The two memory-safety probes are corpus cases and are rejected | S5 (`fill(s[1..])`), S11 (`replace`) |
| Each ADR 0017 ruling has a rejecting and, where one exists, an accepting test | S2 to S4, S7 to S9 |
| A callee's body does not change the caller's diagnostics | S8 |
| NX0201 names the view start, the access and the last use | S8 |
| Conservative counter | S10 |
| Scaling bounds | S12 |
| Documents change with the rule | S5, S11 |
| ADR 0006 and 0009 cases, `Nex.md` rows | One-function rows: S2, S7 to S9, S11. The rest: part 3 |
| Cross-module checks and `--emit=interface` origins | Part 3 |

## Review focus

1. `data[replace(data, other)]` is NX0204, not NX0201.
2. `var v = p[..]; v = q[..]; p.clear(); print(v.len)` is clean.
3. A view used in a loop that also clears its owner gives one NX0201 at the `clear`, with the last use on the next pass.
4. `append_view(packet, v)` with `v` a view of `packet` is NX0201; `append_view(packet, packet)` is NX0204.
5. `p[0] = p[1]`, `p[p.len - 1] = x` and `resize(p, p.len)` are clean.

## Risks

| Risk | How it shows | Response |
|---|---|---|
| A valid program is rejected | `pass/` cases, accept tests, the counter | Fix the rule. Last resort: remove `check_loans` and restore its pending entries |
| The solver is slow on large functions | S12 | Merge identical root sets, tighten the prefilter |
| Header rules break analysis fixtures and hide what they tested | S2 diff | Rewrite the fixture legally; the reviewer checks each |
| The wrong code where rules overlap | Precedence tests; S7 to S9 checked together | One function decides precedence |
| Two reports for one move | S7 test | De-duplicate in the merge in `ownership.cpp` |
| Errors missed until part 3 are taken for soundness | Status texts | S5 and S11 say what is unchecked |

**Back-out:** body checks are the calls in `ownership.cpp` and the pending list; the corpus cases added by S5, S10 and S11 go back to pending or are removed with their counts. Header rules are the `check_view_headers` and `check_written_views` calls, reverted on their own; fixture edits can stay.
