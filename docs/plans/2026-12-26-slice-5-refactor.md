# Slice 5 refactor: plan

**Status** · Approved by the owner, 26 December 2026, with every recommended answer under Questions for the owner, one local commit for each accepted step and no push. An independent design review asked for revisions, which are applied; the revised text has not been reviewed again. Steps 0 to 13 are done on the branch, except the review of the whole branch; it is not merged. See [Results](#results). Spec: [2026-12-26-slice-5-refactor](../specs/2026-12-26-slice-5-refactor.md).

## Approach

Freeze the baseline, prove that the comparison can fail, and add tests. Then make eight small performance changes, each with a measured cause and its own accept or reject. Then restructure, with neutral speed as the condition.

Rejected orders:

- **Restructure first.** It moves the code that the baseline profile names, and mixes moves with gains.
- **One large rewrite of the walker.** It cannot be rejected in parts, and it blocks slice 6 for longer.

## Constraints

- At most `-j 2` for builds and tests. Release presets only: `clang-cl-release`, and `msvc-release` at the close. Debug, GCC or every preset needs the owner's yes.
- `tools/measure_frontend.ps1` is not used.
- No commit, push or pull request without the owner's yes. Never a bare `git stash`.
- `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails on this machine at the baseline. Any other failure is ours.
- A NOLINT that moves or is added is listed in `docs/contracts/cpp-style.md` in the same step.

## Contracts

**B, same bytes.** The harness runs the baseline and candidate binaries on every input and compares stdout, stderr and the exit code.

- Inputs: the corpus, every shape of `bench/compiler/gen.mjs`, the programs of the unit fixtures, programs with errors, and limits (`--max-errors` 1 and 3, instance limit, match limit, depth limit).
- Modes: text, `--json` and each `--emit`.
- A second tool, built once against each tree, prints a numeric dump of `Analysis`: raw `TypeRef` and `ListRef` numbers, each `TypeData`, every list node and every table the spec names. It is written for the harness; `tests/unit/analysis_dump.hpp` leaves tables out and cannot take scaling inputs.
- No difference is allowed.

**G, gate.** After each step: a build with no warning, `format-check`, the tests named in the step, then `ctest --preset clang-cl-release -j 2 -LE slow`. The full suite and `tidy` run once, in step 13.

**M, measurement.** A tool outside the repo loads a package once and runs `analyze` many times in one process. It is built once for each tree, and the two executables run in turn.

- One pinned CPU, one warm-up, at least 15 pairs in alternating order. Each run takes many repeats and reports the lowest and a trimmed mean, in thread cycles as well as time. Report medians, ranges and paired differences.
- Step 0 runs the baseline against itself and records the smallest effect that M detects. No step's threshold is judged below it: such a step is judged by its exact counts, with no loss of time.
- A performance step passes on time when the 95% bootstrap interval of the paired difference excludes zero and the median meets the threshold. An unclear result is repeated once, then rejected.
- A restructuring step passes when the upper end of that interval shows a loss of at most 2%. An interval that only includes zero is not enough.
- Allocations, peak live bytes inside `analyze` and retained bytes after it are exact counts from a separate counting build.
- A confirmed loss over 5% on any shape rejects the step.
- Whole runs of `nex check` are measured in steps 0 and 13.

**R, reject.** A step that fails B, G or M is reverted to the last accepted state, and its number is recorded. Later steps do not depend on its gain.

## Steps

Costs are relative: S, M or L. Percentages are inclusive shares of checking time on `mixed`, so a step can gain less than its share, and shares overlap.

### 0. Freeze the baseline, build the harness, find the causes · M

- **Prerequisites:** approval of this plan.
- **Writes:** nothing in the repo. Tools, inputs and results go to the session's folder outside it.
- **Exclusive:** the machine, while it measures.
- **Change:** keep the 765a180 binaries, and build the tools of B and M. Then record:
  - expressions, statements, bindings, types and `list` calls for each shape
  - allocations by call site, with identical-code folding off, for steps 2 to 9
  - symbols for each function, for step 7
  - where the peak working set falls, for the shapes not yet measured
  - the smallest effect that M detects
- **Check:** two baseline runs are identical. These controls must each be caught:
  - one byte changed in each output mode
  - two diagnostics swapped
  - a changed exit code
  - one type number, one list number, one binding, one conversion, one generic use and one origin changed in the dump
  - a candidate made slower on purpose, which M must report
- **Reject:** if a control is missed, no later step starts.
- **Decides:** if the peak is not in checking, steps 7 and 8 are judged by live bytes alone, and the report says that the peak did not move. If a cause of a later step is not confirmed, that step is dropped.

### 1. Tests first · M

- **Prerequisites:** 0.
- **Writes:** `tests/unit/analysis_types_test.cpp` (new), `tests/unit/analysis_alloc_test.cpp` (new, links `alloc_counter.cpp`), `tests/unit/analysis_handling_test.cpp`, `tests/unit/analysis_declarations_test.cpp`, `tests/unit/CMakeLists.txt`.
- **Change:** tests that pass on the baseline:
  - numbers, flags and spelling of types, over enough types and list lengths (0, 1, 16, 17, 257) to grow any table
  - a reference from `get` that outlives later interning
  - bindings at each of the four kinds of site
  - results in two bodies in a row, with the same names, in both orders
  - a signature with a type that is named before and after its declaration, and one with an error used twice
  - the type numbers that `analyze` gives for `fn f(a: i32) {}` and for a body with paths and no written type
  - a signature whose array length holds a `match` or `catch` block with an annotated `let`
  - `const N: usize = 2` with `fn f(a: [u8; N + 1])`, and the parameter's binding
- The allocation test starts with the baseline counts as limits. Each step lowers its own.
- **Check:** G. A deliberate change of the interning order fails the first test.

### 2. The interner · M

- **Prerequisites:** 1.
- **Writes:** `compiler/analysis/analysis.hpp` (private part of `TypeTable`), `compiler/analysis/types.cpp`, `tests/unit/analysis_alloc_test.cpp`, `docs/contracts/cpp-style.md` if the NOLINT of `TypeTable` changes.
- **Cause:** `intern` 6.4%, of which its map is 5.3% and `of` 4.9%; `list` 2.2%.
- **Change:** an open table of type numbers. One flags byte for each type and list node, filled in one pass. The number of a plain kind, kept once it is first made and not before. A list of up to `kFanout` types goes straight to `PersistentArrays::stored` from an array on the stack, which gives the same node as `make`.
- **Accept:** checking time at least 3% lower on `mixed`, and `list` of up to 16 types makes no temporary allocation.
- **Check:** `analysis_types_test`, `persistent_arrays_test`, `analysis_generic*`, B, G, M.

### 3. Written types and declarations · M

- **Prerequisites:** 1.
- **Writes:** `compiler/analysis/declarations.cpp`, `compiler/analysis/context.hpp`, `compiler/analysis/context.cpp`, `tests/unit/analysis_alloc_test.cpp`.
- **Cause:** `declare_function` 7.6%, `type_of_written` 5.5%, `signature_types` 4.3%, and probably the 1.7% of pair-set inserts.
- **Change:** return at once for a type that is already typed. Type a leaf without the stack or `pending`. Reuse one stack and reserve the parameter lists. Take the visitor of `for_each_declaration` as a template parameter. Build the containment graph once for its two uses. The reads noted for early needs stay in the same order. Keep every `of(error)` call where it is evaluated today (`declarations.cpp:114,199,943,956`), or numbers change. `type_of_written` re-enters itself through a computed length, so a reused stack is run only down to its size on entry.
- **Accept:** at least 2.5% on `mixed` or 5% on `types`, and at least half of the allocations that step 0 counts here are gone.
- **Check:** `analysis_declarations_test`, `analysis_constraints_test`, `analysis_constants_test`, `analysis_view_headers_test`, B, G, M.

### 4. Paths and names · M

- **Prerequisites:** 1.
- **Writes:** `compiler/analysis/expressions.cpp`, `compiler/analysis/calls.cpp`, `compiler/analysis/statements.cpp`, `compiler/analysis/walker.hpp`, `compiler/analysis/walker.cpp`, `tests/unit/analysis_alloc_test.cpp`.
- **Cause:** `value_path` 10.3%; `use_at` 3.8% and `declared_symbol` 3.6% are partly repeated calls.
- **Change:** look a segment up once and pass on what was found. Write segments into their claimed run, and overwrite all of it, as `claim` keeps the old values of a run that exists. `value_path` keeps its `of(error)` calls (`expressions.cpp:278,290,323`). `bind` passes its symbol to `set_binding`. A path that fails leaves the same records as today.
- **Accept:** at least 3% on `mixed`, no allocation in `value_path` for a path of one segment, and fewer `use_at` calls by a count taken in the measuring build.
- **Check:** `analysis_expressions_test`, `analysis_aggregates_test`, `analysis_generics_test`, `analysis_closure_test`, B, G, M.

### 5. Sources of expressions · M

- **Prerequisites:** 4 (both write `walker.hpp`).
- **Writes:** `compiler/analysis/sources.cpp`, `compiler/analysis/walker.hpp`, `tests/unit/analysis_alloc_test.cpp`.
- **Cause:** `find_sources` 7.7%, `shape_of` 4.8%.
- **Change:** a leaf is decided with no shape. `generic_shape` of slice 6 keeps filling `Shape::parts` and `Shape::groups`. A node keeps its shape while its parts are found and is not shaped again, unless it waited or bound patterns, as those change the answer. Stacks are reused.
- **Accept:** at least 2.5% on `mixed`, and at least half of the allocations that step 0 counts here are gone.
- **Check:** `analysis_expressions_test`, `analysis_match_test`, `analysis_generics_test`, `AnalysisScaling.ASumOfManyMatchesWhoseBindingsAreReceivers`, `AnalysisScaling.GenericUsesAndCasesNestedDeepAroundManyValues`, B, G, M.

### 6. Result handling · M

- **Prerequisites:** 5 (both write `walker.hpp`).
- **Writes:** `compiler/analysis/handling.hpp`, `compiler/analysis/handling.cpp`, `compiler/analysis/walker.hpp`, `compiler/analysis/walker.cpp`, `tests/unit/analysis_alloc_test.cpp`.
- **Cause:** `check_handling` 8.4%, of which `Collector::check` is 7.1%.
- **Change:** a `HandlingChecker` that the walker owns, whose storage is emptied and kept between bodies; its `std::map` and `std::set` become sorted vectors, as clearing a node container frees its nodes. Every body is still read, since a dropped result and a member of a result are found without a variable. The free `check_handling` stays for the three calls in `requirements.cpp`, and builds a checker for one body.
- **Accept:** at least 2.5% on `mixed`, and no allocation for a second body that is no larger than the first.
- **Check:** `analysis_handling_test`, `analysis_results_test`, `analysis_generic_results_test`, and the scaling tests with `Result` in their names, B, G, M.

### 7. Bindings and signatures · M · ADR 0031

- **Prerequisites:** 3, 6, and the owner's answer on `analysis.hpp`.
- **Writes:** `compiler/analysis/binding_table.hpp` (new), `compiler/analysis/analysis.hpp`, `compiler/analysis/context.cpp`, `compiler/analysis/declarations.hpp`, `compiler/analysis/declarations.cpp`, `compiler/analysis/statements.cpp`, `compiler/analysis/patterns.cpp`, `compiler/analysis/results.cpp`, `compiler/analysis/handling.cpp`, `docs/decisions/0031-type-checking-tables.md` (new). Tests: `tests/unit/binding_table_test.cpp` (new), `tests/unit/CMakeLists.txt`, `tests/unit/analysis_dump.hpp`, `tests/unit/analysis_fixture.hpp`, and `tests/unit/analysis_{constraints,declarations,expressions,generics,match,operators,results}_test.cpp`.
- **Cause:** the bindings map 1.7% and more, the signature map about 1%, and a tree node for each binding for the whole run.
- **Change:** `BindingTable` as in the spec: dense by statement and by pattern, a run for the parameters of a function, a small map for catches. `at` still fails for a missing site. `set_parameters` overwrites the whole run, as it runs twice where a length is computed, and skips a function with no parameters. `functions` becomes `SparseRuns<FnTypes>` if step 0 shows few symbols for each function; `SparseRuns` costs 4 bytes for every symbol, so otherwise it is a vector sorted by `SymbolId` that does not move its elements.
- **Accept:** each table, judged by itself, holds fewer bytes at its peak than step 0 counted, the bindings table at least 50% fewer, and time is no worse.
- **Check:** `binding_table_test`, every `analysis_*`, `flow_*`, `ownership_*` and `lower_*` test, B, G, M. The dump must list bindings in the same order.
- **Flag:** public header. Slice 10 is told before the step starts and when it is accepted.

### 8. State of each expression · S

- **Prerequisites:** 6.
- **Writes:** `compiler/analysis/walker.hpp`, `compiler/analysis/walker.cpp`, `compiler/analysis/sources.cpp`.
- **Cause:** 9 bytes of marks for each expression of the package, and a log of 8 bytes for each typed expression that is never emptied in bodies.
- **Change:** pack `SourceMark` into 2 bytes. The names that slice 6 reads (`wide`, `literals`) stay fields. Empty the log at the start of each function, test and assertion, when no use is under way. A component of constants already empties it (`requirements.cpp:416`), and a use counts from its own start. `written.types` grows the same way and is read only by `forget`, so it is emptied at the same points.
- **Accept:** `sizeof(SourceMark)` is 2 or less, the log is no longer than the largest body, the peak live bytes inside `analyze` fall by at least 70% of what the two took there, and time is no worse.
- **Check:** `analysis_generics_test`, `analysis_generic_types_test`, `analysis_constants_test`, `analysis_closure_test`, B, G, M.

### 9. Facts on views · S

- **Prerequisites:** 1.
- **Writes:** `compiler/analysis/view_headers.cpp`, `tests/unit/analysis_alloc_test.cpp`.
- **Cause:** `ViewRules::judge` 4.0%, of which `facts` is 3.9%.
- **Change:** look in the memo first. Keep the facts in a vector by type number. Read arguments without a vector. The two uses keep building their own rules, as each takes its own copy of the reports.
- **Accept:** at least 1.5% on `mixed` or 3% on `types`, and no allocation for a type whose facts are known.
- **Check:** `analysis_view_headers_test`, `ownership_loans_test`, B, G, M.

### 10. Work items, the hook and node kinds · M · ADR 0030

- **Prerequisites:** 2 to 9, each accepted or rejected.
- **Writes:** `compiler/analysis/work.hpp` (new), `compiler/analysis/walker.hpp`, `compiler/analysis/walker.cpp`, `compiler/analysis/context.hpp`, `compiler/analysis/context.cpp`, `compiler/analysis/analyze.cpp`, `compiler/analysis/declarations.cpp`, one call each in `compiler/analysis/conformance.cpp` and `compiler/analysis/constraints.cpp`, `docs/decisions/0030-type-checker-structure.md` (new), `docs/contracts/cpp-style.md`.
- **Change:** move the types that the spec lists to `work.hpp`, unchanged. Replace the three hooks with `LengthsAndCopies`; `Walker` becomes `final` and non-copyable. Build `msvc-release` and run `tidy` on the changed files here, not only at the close. Name every node kind in place of the two catch-alls. The kinds they take today are found by removing them and reading the errors, and keep the same behaviour.
- **Accept:** pure restructuring, so exact counts are equal and time passes the restructuring rule of M.
- **Check:** `analysis_conformance_test`, `analysis_constraints_test`, `analysis_declarations_test` (they make a `Context` with no walker), B, G, M.

### 11. Classes for rules that need no walk · M · ADR 0030

- **Prerequisites:** 10.
- **Writes:** `compiler/analysis/block_endings.{hpp,cpp}`, `compiler/analysis/copy_types.{hpp,cpp}`, `compiler/analysis/member_tables.{hpp,cpp}` (all new), `compiler/analysis/walker.hpp`, `compiler/analysis/walker.cpp`, `compiler/analysis/results.cpp`, `compiler/analysis/arrays.cpp`, `compiler/analysis/calls.cpp`, `compiler/analysis/aggregates.cpp`, `compiler/analysis/CMakeLists.txt`.
- **Change:** move `completes_normally`, `is_copy` with `payload_free`, `builtin_signature` and `constraint_lookup` out with their memos. The walker loses `completes_`, `copy_`, `payload_free_`, `signatures_`, `constrained_`, `constraint_scans_` and `interface_sizes_`.
- **Accept:** as step 10. The new headers do not include `walker.hpp`.
- **Check:** `analysis_results_test`, `analysis_arrays_test`, `analysis_aggregates_test`, `analysis_generic_bodies_test`, `analysis_scaling_test`, B, G, M.

### 12. Split of the declarations · S · ADR 0030

- **Prerequisites:** 10.
- **Writes:** `compiler/analysis/written_types.cpp` (new), `compiler/analysis/containment.{hpp,cpp}` (new), `compiler/analysis/declarations.cpp`, `compiler/analysis/declarations.hpp`, `compiler/analysis/CMakeLists.txt`.
- **Change:** move code only. `declarations.hpp` still declares what others call.
- **Accept:** as step 10. The diff has moves and includes and nothing else.
- **Check:** `analysis_declarations_test`, `analysis_depth_test`, B, G, M.

### 13. Close · M

- **Prerequisites:** 0 to 12.
- **Writes:** `docs/architecture.md`, `docs/contracts/cpp-style.md`, `docs/reviews/nex-check-performance.md`, both ADRs, this plan.
- **Exclusive:** the machine.
- **Change:** record the results with every rejected step and missed goal. Tell slice 6 the list below, and slice 10 what changed in `analysis.hpp`.
- **Check:** the full suite once on `clang-cl-release` and once on `msvc-release`, `format-check`, `tidy -- -k 0`, B over everything, then M for checking and for whole runs on every shape, with scaling exponents. The goals are judged on this final measurement, not on the sum of the steps. A review of the whole branch in critical mode.

## Results

Measured on 27 and 28 December 2026: 765a180 against the compiler code of 8723c28, by contract M, 30 pairs for the four main programs and 15 for each other shape. No pair was taken on a busy machine. Changes are the less favourable of the two deciding metrics. MB is 2^20 bytes, as in the spec.

### Goals

| Measure | Baseline | Now | Goal | |
|---|---:|---:|---:|---|
| Checking time, `mixed:808` | 166.5 ms | 113.8 ms, -31.7% | -12% | met |
| Checking time, `functions:16000` | 294.0 ms | 155.0 ms, -47.2% | -8% | met |
| Checking time, `types:8000` | 258.8 ms | 142.0 ms, -45.1% | -8% | met |
| Checking time, `modules:800` | 182.4 ms | 129.2 ms, -29.5% | -8% | met |
| Checking allocations for each line, `mixed` | 10.45 | 5.70 | 7.5 | met |
| Peak live bytes that checking adds, `mixed` | 18.93 MB | 15.56 MB | 15.5 MB | **missed**, by 0.06 MB |
| Retained bytes after checking, `mixed` | 10.23 MB | 9.03 MB | 8.5 MB | **missed**, by 0.53 MB |
| Peak working set, `mixed` | 49.9 MB | 45.7 MB | lower | met |
| Peak working set, no shape higher | | 3 of 45 higher | none | **missed**, by at most 0.1 MB |
| Any other shape, checking time | | 41 shapes, -3% to -59% | at most 5% worse | met |

- The three shapes with a higher peak working set are `big_struct` (+0.66%), `err_move_branch` (+0.47%) and `view_rebound` (+0.17%). Checking adds less at its peak on every shape.
- Retained bytes are higher on three shapes: `hub` (+2.8%), `view_rebound` (+2.6%) and `big_struct` (+1.5%). A likely cause, not confirmed, is the arrays of `BindingTable`, which have a place for each statement of a module.
- The baseline times differ from the spec's (221, 335, 298 and 198 ms), which came from an instrumented build on a busy machine.

### Whole runs of `nex check`

| Program | Time | Change | Peak working set |
|---|---:|---:|---:|
| `mixed:808` | 576, 512 ms | -11.1% | 49.9, 45.7 MB |
| `functions:16000` | 1,066, 898 ms | -15.8% | 109.9, 98.9 MB |
| `types:8000` | 754, 629 ms | -16.6% | 80.8, 74.6 MB |
| `modules:800` | 726, 670 ms | -7.9% | 69.1, 64.8 MB |

Each of the 41 other shapes that are typed is faster too, by 1.8% (`big_match`) to 18.6% (`struct_chain`).

### Scaling

Exponents for doubled sizes, baseline and now:

| Program | Checking | Whole run |
|---|---:|---:|
| `mixed`, 404 to 1,616 | 1.05, 1.05 | 1.00, 1.00 |
| `functions`, 8,000 to 32,000 | 1.02, 1.01 | 1.00, 1.00 |
| `types`, 4,000 to 16,000 | 1.06, 1.03 | 1.03, 1.01 |
| `modules`, 400 to 1,600 | 1.04, 1.05 | 1.00, 0.99 |

No shape has a whole-run exponent over 1.02, so the 1.10 of the spec holds if it means whole runs. A first run over two sizes also had `big_struct` (1.126), `array_lit` (1.124), `generic_chain` (1.107) and `impls` (1.104) over 1.10 for checking alone; with more sizes all four are under it. For checking alone, two shapes stay over 1.10, as they were before: `struct_chain` (1.10, now 1.12 from 750 to 6,000) and `hub` (1.12, now 1.15 from 400 to 1,600).

### Steps

No step was rejected. Contract M rejects a result that stays unclear after one repeat; steps 4 and 10 were accepted while still unclear, and were confirmed only in step 13. Each time is against the state before the step. Allocations of `mixed` fell by 5.6% in step 4, 8.75% in step 5 and 11% to 30% over the shapes in step 9.

| Step | `mixed` | Threshold | Note |
|---|---:|---|---|
| 2, interner | -8.0% | 3% | |
| 3, written types | -4.5% | 2.5% | 63% to 89% of its allocations gone (half was asked) |
| 4, paths | -3.3% | 3% | Accepted provisionally on a busy machine. Confirmed in step 13: 30 quiet pairs, -3.17% at the least favourable end |
| 5, sources | -4.2% | 2.5% | The review found interning in another order, which was fixed |
| 6, handling | -5.4% | 2.5% | |
| 7, bindings and signatures | -5.4% | no worse | Bindings 58% to 74% smaller, signatures 25% |
| 8, marks and logs | -1.0% | no worse | 90% to 93% of their bytes gone (70% was asked) |
| 9, view facts | -4.8% | 1.5% | |
| 10, work items and hook | -0.8% | at most +2% | `types` and `modules` were undecided. Measured in step 13 with the fix that followed it (bcf4372): `types` -0.3%, `modules` +0.3%, upper end +0.68% |
| 11, classes with no walk | +0.3% | at most +2% | |
| 12, split of declarations | +0.1% | at most +2% | The other three +0.8% to +1.0%, within the rule but not zero |

`SparseRuns` for the signatures (step 7) was dropped after step 0, as it would have saved nothing.

### Checks at the close

- **B:** every group ran, 32,285 runs, 0 different. Every input is also run through the numeric dump.
- **`clang-cl-release`, full suite:** 3,119 of 3,120 pass. `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails, as at the baseline: CMake finds the 32-bit PowerShell, whose policy forbids scripts. The same command passes under the 64-bit one, whose policy allows local scripts.
- **`msvc-release` does not build, and did not before.** 21 objects fail at 765a180. The same 20 fail now, and `declarations.cpp` builds. They are six of `nex_analysis` (`persistent_arrays.cpp` and five in `ownership/`), two of `nex_lower`, two of `tests/ir` and ten unit tests. So neither `nex` nor any test of the type checker links there: of 1,670 registered tests, 1,405 pass and 265 have nothing to run or fail for that reason, among them the PowerShell test.
- **MSVC, with warnings that are not errors** (`/WX-`, a copy outside the repository): 2,884 of 2,891 tests pass, among them all of the type checker and the corpus. Six test programs cannot be built, because `tests/ir/eval.cpp` has an error that is no warning, also at 765a180. The seventh is the PowerShell test.
- **Format:** clean over the 380 files of `format-check`. The target itself cannot start in this worktree, as its command line is too long, so `clang-format` ran on its list.
- **`tidy`:** one finding in 236 files, in `binding_table_test.cpp`, which this refactor added. It is fixed, and the file is clean.
- **Not done here:** the review of the whole branch.

## Order and parallel work

```text
0 -> 1 -> { 2 | 3 | 4 -> 5 -> 6 -> 8 | 9 } -> 7 -> 10 -> { 11 | 12 } -> 13
```

- **Files that do not overlap:** 2, 3, 9 and the chain from 4 can be written at the same time in separate worktrees. `analysis_alloc_test.cpp` is shared: each step writes only its own limit, and the coordinator merges those lines.
- **Steps 11 and 12** share only `CMakeLists.txt`, which the coordinator merges.
- **Builds share two jobs in total, and measuring needs a quiet machine.** Writing can overlap. Builds and measurements cannot.
- **Verify together:** each step is measured on the last accepted state. After 2, 3, 4 and 9 are merged, B, G and M run once on the sum. Steps 7 and 8 are checked together for memory.

## What slice 6 waits for

Slice 6 starts from the merge of step 13 and gets:

- `work.hpp` with the types it asked for
- `walker.hpp` with every generic, inference and requirement type and member under its old name, still declared there, for it to move
- `Walker::is_copy`, `goes_with`, `type_table`, `result_type`, `constraint_member` and `mentioned` with the same signatures
- `generic_signature`, `accepted_`, `mentioned_` and the unused `open_length`, all untouched
- `flat_map.hpp` and `persistent_arrays.*`, unchanged

Two things to watch when slice 6 adds to the walk:

- A new expression kind fails to compile only in the overloads of the walker. `has_parts` and `shape_of` in `sources.cpp`, and `gives_nothing` and `read_expression` in `handling.cpp`, pass it over.
- `awaits_sources` searches at once and may continue, so nothing before the call may be unsafe to continue from.

## Risks

| Risk | How it shows | Way back |
|---|---|---|
| Interning in another order changes numbers | dump comparison, `analysis_types_test` | revert the step |
| Storage kept between bodies leaks state into the next one | the two-body tests, B over many bodies | build the checker for each body again |
| A span or reference into a table is left behind | `functions` stays in blocks that never move; tests with growth. An ASan run needs the owner's yes | keep the map |
| A shape that is kept is stale after a wait or a pattern | match and generic tests, B | shape again in those cases, or revert |
| The log is emptied while a use still counts in it | generic tests, dump comparison | revert step 8's log part |
| An early return skips a read that constants must note | constants and lengths tests, B | note the read before returning |
| Small gains drown in noise | M reports an unclear result | reject the step; do not lower the threshold |
| The peak falls outside checking | step 0 | report live bytes, claim no lower peak |
| Conflicts with slice 6 or 10 | only `analysis.hpp` and two calls are shared | drop step 7, or the copy part of step 10 |

Each accepted step is one commit if the owner allows commits, else one patch file. Steps up to 9 can be taken back one by one; 10 to 12 build on each other and are reverted in reverse order.

## ADRs

- **0030, structure of the type checker.** One walk stays. Rules that need no walk own their memos. One interface replaces the hooks. Every node kind is named. `walker.hpp` keeps the generic members until slice 6 moves them.
- **0031, tables of the type checker.** The open table and flags of the interner, `BindingTable`, signatures in blocks, and the rules that numbers follow first interning and that hash order never reaches output. If steps 2 and 7 are both rejected, 0031 is not written.

## Questions for the owner

1. **May slice 5 change `analysis.hpp` while slice 10 is being built?** Step 7 replaces `ModuleTypes::bindings`; step 2 changes only private members of `TypeTable`. Recommended: yes. `.at(site)` stays, so no `flow/` or `lower/` file changes. If no, step 7 is dropped.
2. **May step 10 change one call each in `conformance.cpp` and `constraints.cpp`,** which are slice 6's? Recommended: yes, as slice 6 starts after the merge. If no, `copyable` stays a `std::function`.
3. **Is a partial gain acceptable?** Type checking is 28.7% of a mixed run, so a 12% gain there is about 3.5% of the run.
4. **May each accepted step be committed on this branch?** Otherwise accepted states are kept as patch files.
5. **Leave the unused `open_length` for a follow-up after both refactors?** Recommended: yes.

## Measurement limits

The baseline has no count of bindings, expressions, types or symbols for each shape; step 0 takes them. The planner did not read all of `constants.cpp`, `operators.cpp`, `conformance.cpp` or `constraints.cpp`.
