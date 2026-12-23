# Plan: slice 8, part 3 (returned origins and loans through calls)

**Approved by the owner** on 23 December 2026. Mode: critical. Spec: [slice 8, part 3](../specs/2026-12-23-slice-8-part-3.md). Nothing here has been built or run: fixture hits, corpus assignments, counts and bounds are predictions from reading the code.

Two pull requests, in order:

- **3a** (change `slice-8-origins`, steps O1 to O5): signature origins.
- **3b** (change `slice-8-call-loans`, steps C1 to C5): loans through calls. Starts after 3a is merged.

## Readings (the owner can veto)

1. "Or a bare `T`" in the stored-view rule means any type that holds a type parameter by value, such as `Box<T>` in a generic caller. Otherwise a loan is missed.
2. NX0205 and NX0202 for a view obtained through a call are reported in 3b only, since results hold nothing in 3a. This includes a bare `T` whose method gives a view. The 3a documents say so.
3. A bare `T: Copy` argument is copied and holds nothing.
4. A `Result` visibly holds data by its success type only.
5. NX0202 for a storing call is reported at the call.
6. `--emit=cfg` text does not change.

The work extends [ADR 0020](../decisions/0020-loan-checking.md) and [ADR 0022](../decisions/0022-view-cuts.md), both still Proposed.

## Design

### Origin, computed once

- `Origin{parameter, self}` moves from `view_headers.hpp` to `analysis.hpp`. `Analysis` gains `std::map<names::SymbolId, Origin> origins`; no entry means no origin.
- `ViewRules::check_signature` already visits every function, method, impl and interface signature. It fills the map for each sound header whose result holds a view, before conformance and bodies, afresh on each analysis try.
- Two sets replace the single eligible one: **inferable** (visibly holds data, plus the receiver) and **nameable by `from`** (contains borrowable storage, plus the receiver).
- NX0206: two or more inferable and no `from`; `from` naming something not nameable, `take` included; `from` on a result that holds no view; the existing `ViewMut` rules. With nothing inferable and no `from` the header is accepted, except for a `ViewMut` result.
- The storage facts move out of `ViewRules` into a memoized query that ownership can also ask, since it needs them for instantiated types.

### NX0205

- Checked only where a value initialises `$ret`. `Handover` must say so, because `into == nullopt` also means a store through a view today.
- One forward worklist pass over the holders' `from` edges carries two bits: reaches a lent root that is not the origin and is inferable or nameable; reaches one that is not. A lent root is caller-lent storage, a reborrowed binding, or what a `read` or `edit` parameter views. O(V + E).
- `stored` edges are not followed, so a callee may store a view in its `ViewMut` parameter and return it from that origin.
- With no `read` or `edit` parameter or receiver there is no such root, so NX0202 stays.
- Order: NX0210 or NX0211, NX0208, NX0207, NX0201, NX0203, NX0202, **NX0205**, NX0209, NX0204. NX0205 has the span and access of NX0202 at a return and is suppressed at any return with an NX0202 finding, before `keep_one_for_each_owner`.
- Counter: an NX0205 with only the first bit is conservative and counts in `several_origins`.

### Result of a call

- `CallModes` carries the callee's origin. `CallInstr` gains the position of the origin in its own `arguments`; `finish_call` computes it, since the receiver comes first and `void` arguments are dropped. A built-in method with a view-bearing result uses its receiver.
- `Roots::note` gains a `CallInstr` case:

| Origin argument | The result views |
|---|---|
| Owner (array, `Buffer`, `String`, struct) | what it lends |
| `View`, `str`, `Option` or `Result` of a view | what it views |
| `ViewMut` | what it views, plus its binding with `reborrowed = true` |
| No origin, or a named constant | nothing |

- A non-`Copy` array, `Buffer` or struct read argument is lowered as a borrow of the owner's place, so no false temporary arises. Only a real temporary, as in `head(make())`, gives temporary storage.
- Exclusivity comes from the result type with `Option` and `Result` removed; `Maker::add` uses the same unwrapped kind, or `Option<ViewMut>` misses NX0209 and `Option<View>` from a `ViewMut` gets a false one.
- Re-exclusive sets are memoized per (set, exclusive), so a chain of calls shares them.
- The edge is `Maker::make(result, point, holder of the origin argument)`.

### Calls that can store a view

- **Target:** an `edit` argument of type `ViewMut` whose element contains a view.
- **Source:** every other `read` or `edit` argument, receiver included, whose type contains storage or a type parameter held by value. A `ViewMut` source also gives its binding.
- Each source gets one "given" holder: its lent storage, plus an edge from its own holder. A second, exclusive variant only when the element contains a `ViewMut` and the source is `edit`.
- Prefix and suffix chains combine every source but the target, so a call with n arguments adds O(n) edges.
- Each target binding gets a new version whose `stored` is that combination, plus `leave_to_caller`, as a direct store does. `note_locals` must see these changes so that versions meet at joins. A target can name several bindings, as after a `match`, so `store_through` handles more than one.
- Each source is also a handover with no destination binding, so a local, `take` or temporary source is NX0202 through the existing path. The handover refers to the given holder, since an owner argument has none of its own.
- If the origin argument is itself a target, the result takes the state after the store.

### Bounds

Memory stays O(B + I + E), with a constant number of new edges per argument. Time keeps the worst case of ADR 0020. Spans and names are found only for kept reports.

### Rejected

| Alternative | Why |
|---|---|
| Infer origins from bodies; a result borrows every argument; forbid the stores | Rejected by the spec |
| Recompute the origin at each consumer | Held-by-value facts are local to `declare_types`; consumers could disagree |
| Put the origin in `FnTypes` | `finish()` drops it, and `ownership::check` runs later |
| Let `names` call analysis to print origins | Reverses the dependency |
| Hold set only, or edge only | The set alone misses rebinding and loops; the edge alone misses NX0204 inside an expression |
| A solver run per parameter for NX0205 | Two bits in one linear pass are enough |
| One edge per (target, source) pair | Quadratic in the arguments of one call |

## Steps

Run in order: they share headers, the pending list, the corpus counts and one build directory. C1, C2 and C3 are verified together for precedence.

- **BUILD** = `cmake --build --preset clang-cl-release -j 6 --target all format-check`
- **TEST(re)** = `ctest --preset clang-cl-release -j 6 -R "re" -LE slow`

In a `vcvars64` shell with LLVM 23.1.7 first on `PATH`. Tests are written first, with an accept case beside each rejection. MSVC, GCC and Debug presets need the owner's approval.

### 3a: signature origins

**O1. Origin query, inference and NX0206.**
Interfaces: `struct Origin { std::uint32_t parameter{}; bool self{}; };`, `Analysis::origins`; `storage.hpp` with `class StorageFacts { bool holds_storage(TypeRef); bool holds_parameter(TypeRef); bool visibly_holds(TypeRef); };`, memoized and iterative.
Reuse: `effective_origin`, `eligible_origins`, `facts_from_parts`, `borrowable_holders`, `HeldParameters`. Confirm which symbol site `Queries::declared` needs for methods of interfaces and structs.
Files: create `compiler/analysis/storage.{hpp,cpp}`; modify `compiler/analysis/{analysis.hpp,context.cpp,declarations.hpp,declarations.cpp,view_headers.hpp,view_headers.cpp,CMakeLists.txt}`, `tests/unit/{analysis_view_headers_test,analysis_results_test,analysis_declarations_test}.cpp`, and any other `analysis_*` or `flow_*` fixture that now breaks a rule.
Tests: two inferable with and without `from`; a view plus a struct (view inferred); a struct alone (accepted, no origin); `from` a struct; `from` a `take`, a `Copy` scalar, an unknown name, `self` in a free, static or `take` function; `from` on a non-view result; alias to a view; `Option<Buffer<u8>>`; bare `T`; interface receiver; concrete receiver with and without storage; `ViewMut` from a `read` origin; view in the error type; no parameters with a static literal. Expected fixture edits: `analysis_view_headers_test.cpp` near 358 and 362 need `from`, near 367 flips to accepted; `analysis_results_test.cpp` 392 needs `from a`, 455 needs `from` and its `catch o` return rewritten.
Blocked by: none. Rating: hard, high.
Check: BUILD, TEST(`^(Analysis|Flow|Ownership|nex_corpus)`).

**O2. NX0603 for origins.**
In `differs`, an implementation whose origin is not the interface's is reported; one with none conforms. `same_signature` (two constraints giving one method) compares both ways. A built-in view-returning method has origin `self`.
Files: modify `compiler/analysis/conformance.cpp`, `tests/unit/analysis_conformance_test.cpp`.
Tests: same position, other names (accept); other position; `self` against a parameter; implementation none (accept); interface none and implementation one; two modules; two constraints that differ.
Blocked by: O1. Rating: easy, medium.
Check: BUILD, TEST(`^(Analysis|nex_corpus)`).

**O3. `--emit=interface`.**
Interface (as built): `render_interface(map, package, resolution, const OriginOf& = {})`, `using OriginOf = std::function<std::optional<PrintedOrigin>(ModuleId, SymbolSite)>`; empty falls back to the written clause. `check.cpp` answers from `Analysis::origins`.
Files: modify `compiler/names/render.{hpp,cpp}`, `tools/nex/check.cpp`, `tests/unit/{names_render_test,package_command_test}.cpp`, `tests/e2e/fixtures/emit/multi_module_decoder.interface.txt` (line 6 gains ` from input`).
Tests: inferred parameter, inferred `self`, written, none, interface method, across two modules.
Blocked by: O1. Rating: easy, low.
Check: BUILD, TEST(`^(NamesRender|PackageCommand|CheckCommand|nex_emit)`).

**O4. NX0205, precedence and the counter.**
Interfaces: `kOtherOrigin = code<205>()`; `Handover` gains `bool returned{}`; a `Holders` query giving, for each return, the two bits and a witness parameter.
Reuse: `Scan::hand_over`, `outlived`, `rank_of`, `Violation::conservative`.
Files: modify `compiler/analysis/codes.hpp`, `compiler/analysis/ownership/{holders,loans,ownership}.{hpp,cpp}`, `tests/unit/{ownership_loans_test,ownership_corpus_test,ownership_scaling_test}.cpp`, `tests/e2e/corpus_pending.cmake`, `tests/e2e/fixtures/corpus_pending/fail/pending.nex` (it expects NX0205; change it to a program that stays clean until 3b).
Remove from pending: `return_binding_with_other_origin`, `select_field_returns_scratch`.
Tests: origin returned directly, through `let`, rebinding, `match`, `catch`, `Option`, a subview; early return and error path; another view, owner, struct not named (accept when named) and receiver; static data under every signature shape; `take` and local stay NX0202; local or other parameter gives NX0202 alone; store then return from a `ViewMut` origin (accept); a loop; many returns of another origin are linear. Counter: three conservative programs, one disjoint fields, two several origins.
Blocked by: O1. Rating: hard, high.
Check: BUILD, TEST(`^(Ownership|nex_corpus|nex_runner)`), then `ctest --preset clang-cl-release -j 6 -R "^OwnershipScaling"`.

**O5. 3a corpus, documents and gate.**
New cases: `fail/two_eligible_no_from.nex`, `fail/from_take_parameter.nex`, `fail/from_result_without_view.nex` (NX0206), `fail/struct_parameter_not_named.nex` (NX0205), `fail/conformance_origin_differs.nex` (NX0603), `pass/struct_parameter_from.nex`. Counts go from 145 cases and 160 files to 151 and 166.
Files: create the cases, `docs/decisions/0023-call-loans.md` (Proposed, origins part); modify `tests/e2e/{CMakeLists.txt,run_corpus_case.cmake}`, `tests/unit/{corpus_parse_test,recovery_fuzz_test}.cpp` (counts and digest), `tests/conformance/{coverage.txt,README.md}`, `docs/contracts/{conformance-corpus,diagnostic-codes,diagnostics-json}.md`, `docs/language/{reference,features,README}.md`, `docs/{architecture,roadmap,backlog}.md`, `docs/changes/slice-8-origins.md`.
The reference keeps saying callers are not checked until 3b.
Blocked by: O2, O3, O4. Rating: easy, low.
Check: BUILD, `ctest --preset clang-cl-release -j 6`, once `cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0`, then task and branch review.

### 3b: loans through calls

**C1. Results of calls hold loans.**
Added after approval (owner, 23 December 2026, see the spec, "Type parameters"): one predicate, `may_lend(type)` = `holds_storage || holds_parameter`, in `storage.{hpp,cpp}`, used by `nameable`, by the `CallInstr` loan (with `handed_off` treated as lending) and by the counter. `inferable` still requires `holds_storage` for a concrete `self`. A copied argument must not become a temporary root. C2 uses the same predicate for its sources. C5 adds `pass/type_parameter_from.nex` and `fail/type_parameter_not_named.nex`, so the counts end at 158 cases and 174 files.
Interfaces: `CallModes` gains `std::optional<Origin> origin`; `CallInstr` gains `std::optional<std::uint32_t> origin`, an index into `arguments`, range-checked by the verifier.
Reuse: `storage_at`, `views_at`, `unite`, `Maker::make`, `Scan`, `Cover`.
Files: modify `compiler/analysis/flow/{graph.hpp,modes.hpp,modes.cpp,lower_values.cpp,verify.cpp}`, `compiler/analysis/ownership/{roots,holders}.{hpp,cpp}`, `compiler/analysis/ownership/loans.cpp`, `tests/unit/{flow_lower_test,flow_verify_test,ownership_loans_test}.cpp`, `tests/e2e/corpus_pending.cmake`.
Remove the last pending case, `inspect_clear_while_view_live`.
Tests: NX0201 through a named result, released after last use and rebinding; NX0209 for `ViewMut` and `Option<ViewMut>` results; `Option<View>` from a `ViewMut` stays readable; NX0204 for `two(head(p), empty_out(p))`, `append_view(p, head(p))`, two overlapping `whole_mut(p)[..]`; NX0203 for a nested move; `row(w)` both ways; array, `Buffer` and `String` arguments as named owner (accept) and temporary (NX0202); `str.bytes`, `get`; a named constant; no origin; flow through `?`, `match`, `catch`, subviews; a chain of calls; a loop; a dropped `void` argument before the origin. Existing loan tests that use `payload`, `again`, `part` or `mk` may change (near 476, 604 to 729, 1128); each changed expectation is explained in review.
Blocked by: 3a merged. Rating: hard, high.
Check: BUILD, TEST(`^(Flow|Ownership|nex_corpus|nex_runner)`).

**C2. Calls that can store a view.**
Interfaces: the storage query of O1 asked with `Analysis`; `store_through` for several bindings; `Handover` able to name a given holder.
Files: modify `compiler/analysis/ownership/{holders,roots,loans}.{hpp,cpp}`, `tests/unit/ownership_loans_test.cpp`.
Tests: `put(w, p[..])` then `p.clear()` with `w` used later and caller-owned (NX0201), clear before the call (accept); `put(w, local[..])`, a `take` parameter, a temporary (NX0202); static data (accept); owner, struct, `T` and `Box<T>` sources; scalar source (accept); `ViewMut<Option<View<u8>>>` target; `ViewMut<u8>` no target (accept); `edit` `ViewMut` stored in a `ViewMut` of `ViewMut`s then the owner read (NX0209); `put(w, x)` then `x[0].clear()` with `x: ViewMut<Buffer<u8>>` (NX0201); two targets; a target chosen by `match`; one branch and one loop pass storing; a result whose origin is the target; receiver as source.
Blocked by: C1. Rating: hard, high.
Check: BUILD, TEST(`^(Ownership|nex_corpus)`).

**C3. Across modules, interfaces and precedence.** Mostly tests; code only where one fails.
Tests: NX0201 through a view from another module; the same through an interface constraint, using the interface's origin where the implementation has none; NX0205 through a call result and for a bare `T` method view; NX0202 through a call result wins over NX0205; two bodies of one callee give identical caller diagnostics; one report per access where C1 and C2 overlap, also at limit 1; every ADR 0006 verification case without a test, listed in the change record; the counter is unchanged by rejections only C2 causes.
Files: modify `tests/unit/{ownership_loans_test,ownership_corpus_test,package_command_test,analysis_view_headers_test}.cpp`, `compiler/analysis/ownership/{loans,ownership}.cpp` if needed.
Blocked by: C2. Rating: medium, high.
Check: BUILD, TEST(`^(Ownership|Analysis|PackageCommand|CheckCommand|nex_corpus)`).

**C4. Scaling.** At N and 2N with `expect_growth`:

| Family | Allowed growth |
|---|---|
| Many call results of one owner | quadratic |
| A chain of calls | quadratic |
| Many storing calls on branches | quadratic |
| One call with many targets and sources | linear |

A failing family means the solver is fixed, not the limit raised. Peak memory is checked by holder and edge counts, not timing alone.
Files: modify `tests/unit/ownership_scaling_test.cpp`; `compiler/analysis/ownership/{holders,roots}.cpp` only if a family fails.
Blocked by: C2. Rating: medium, medium.
Check: BUILD, `ctest --preset clang-cl-release -j 6 -R "^OwnershipScaling"`.

**C5. 3b corpus, documents and gate.**
New cases: `fail/call_stores_view_then_clear.nex` (NX0201), `fail/call_stores_view_of_local.nex` (NX0202), `fail/unnamed_call_view_conflict.nex` (NX0204), `fail/returned_view_across_modules/` (NX0201), `pass/scratch_reused_under_select_field.nex`. Counts go to 156 cases and 172 files.
Delete `tests/e2e/corpus_pending.cmake`, `tests/e2e/fixtures/corpus_pending/` and the pending handling in `tests/e2e/{CMakeLists.txt,run_corpus_case.cmake}`.
Files: create the cases; modify the list of O5, `docs/changes/slice-8-call-loans.md`, ADR 0023 (loans part), `docs/plans/memory-safety.md`, a note in ADR 0020 that call results now hold loans. Remove every "not checked yet" text about part 3.
Blocked by: C3, C4. Rating: easy, low.
Check: as O5, then task and branch review with probe programs.

## Acceptance criteria

| Spec criterion | Step |
|---|---|
| Three pending cases report; list gone; `pass/` clean | O4, C1, C5 |
| Each rule has a rejecting and an accepting test | O1 to O4, C1 to C3 |
| Two modules: NX0201, printed origin, NX0603 | C3, O3, O2 |
| `put(w, p[..])` and `put(w, local[..])` | C2 |
| `row(w)` then `w[0].clear()` | C1 |
| Stored `edit` `ViewMut` gives NX0209 | C2 |
| The three NX0204 programs | C1 |
| A callee body changes no caller diagnostic | C3 |
| ADR 0006 cases | O1, O4, C1, C3 |
| Documents change with the rule | O5, C5 |
| `format-check`, full tests, `clang-tidy` | O5, C5 |

## Review focus

1. `put(w, x); x[0].clear()` with `x: ViewMut<Buffer<u8>>` is NX0201.
2. `head(arr)` with a named array is clean; `head(make())` bound by `let` is NX0202.
3. An `Option<View<u8>>` made from a `ViewMut` does not block reads; `Option<ViewMut<u8>>` does.
4. One return that may give a local or another parameter gives NX0202 only.
5. The origin index stays right with a receiver and a dropped `void` argument.
6. A target chosen by `match` marks both bindings.

## Risks and back-out

| Risk | How it shows | Response |
|---|---|---|
| A missed loan accepts a dangling view | Reject test per flow; probe programs in branch review | Fix before merge |
| False NX0202 from a temporary argument | C1 owner and temporary pairs | Correct the source of `lends` |
| Valid programs rejected by the stored-view rule | `pass/` cases and accept tests | Beyond the cost the spec accepts, ask the owner |
| Consumers disagree on the origin | One map; tests in O1 to O4 and C1 | Remove any second computation |
| Changed loan expectations hide a regression | Test diff in C1 | Each change explained and reviewed |
| Wrong code where rules overlap | C1 to C3 checked together, limit 1 | One rank function decides |
| Slow on large functions | O4 and C4 | Share sets, tighten the prefilter |
| 3a read as full soundness | Status texts | O5 says callers are unchecked |

**Back-out:** revert 3b first, which restores the pending list, its machinery, the counts and the digest. 3a then reverts alone with its two pending entries, fixture and emit golden. C2 can be reverted without C1, but then calls that store go unchecked and the documents must say so.
