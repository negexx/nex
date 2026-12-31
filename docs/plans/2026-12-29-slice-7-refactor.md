# Slice 7 refactor: plan

**Status** · Approved by the owner, 29 December 2026, with the recommended answers under Questions for the owner; no commit or push. An independent design review asked for revisions, which are applied; the revised text has not been reviewed again. Step 0 is built and its thresholds are set below. Spec: [2026-12-29-slice-7-refactor](../specs/2026-12-29-slice-7-refactor.md).

## Approach

Freeze the baseline, prove that the comparison can fail, add tests. Then three small performance changes, each with its own accept or reject. Then three restructuring changes with neutral speed as the condition. It is the order of the [slice 5 plan](2026-12-26-slice-5-refactor.md), for the same reasons.

## Constraints

- Builds and tests use `-j 2`, within the limit of 6 jobs for all sessions. `clang-cl-release`, and `msvc-release` at the close. Debug, GCC or every preset needs the owner's yes.
- No commit, push or pull request without the owner's yes. Never a bare `git stash`.
- `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails on this machine at the baseline. Any other failure is ours.
- A NOLINT that moves or is added is listed in `docs/cpp-style.md` in the same step.

## Contracts

**B, same bytes.** A harness runs the baseline and candidate binaries on the corpus, every shape of `bench/compiler/gen.mjs`, the programs of the unit fixtures, programs with errors and the limits (`--max-errors` 1 and 3, depth). Modes: text, `--json`, each `--emit`. No difference is allowed.

**D, same graphs.** A second tool, built once against each tree, writes every field of every `Graph` of a package as numbers and text, in order. It covers what `--emit=cfg` leaves out. No difference is allowed. B and D run on the same inputs.

**V, same problems.** B and D only see graphs of accepted programs, for which `verify` returns nothing. So the tool of D also takes each dumped graph and damages it in set ways, one at a time and in pairs: an ID out of range, a definition missing or made twice, a marker swapped or dropped, a terminator removed, an empty span, each open mark. It writes the ordered list of problems in both modes and the text of `fault_of`. No difference from the baseline is allowed.

**G, gate.** After each step: a build with no warning, `format-check`, the tests named in the step, then `ctest --preset clang-cl-release -j 2 -LE slow`, then `ctest --preset clang-cl-release -j 2 -R FlowScaling`.

**M, measurement.** A tool loads and types a package once, then lowers and verifies its graphs many times in one process. Built for each tree, run in turn: one pinned CPU, one warm-up, at least 15 pairs in alternating order, medians and paired differences. A performance step passes on time when the 95% bootstrap interval of the difference excludes zero, or, if the gain is under the smallest effect that M detects, on its exact allocation count. It and a restructuring step both need the upper end of that interval to show a loss of at most 2%. An unclear result is repeated once, then rejected. A confirmed loss over 5% on any shape rejects the step. Each step is measured on the mixed, many-functions, one-large-function and `match` shapes; step 8 measures all. Allocations and peak live bytes are exact counts from a counting build.

**R, reject.** A step that fails B, D, V, G or M is undone, and its number is recorded. A later step that lists it as a prerequisite starts once it is accepted or rejected.

The tools of B, D, V and M live outside the repository, in the shared notes folder, so that the slice 8 session can reuse them. If slice 6 has merged its `bench/compiler` tools by then, they are used where they fit.

## Steps

### 0. Freeze the baseline and build the harness · M

- **Prerequisites:** approval of this plan.
- **Writes:** nothing in the repository.
- **Change:** keep the a0de373 binaries. Build the tools of B, D, V and M. Record time, allocations by call site and peak live bytes of lowering and of verification, for each shape, and the smallest effect that M detects.
- **No behaviour changed:** two baseline runs are identical. These controls must each be caught: one byte changed in each output mode; in the graph dump, one argument mode, one `owned`, one `origin`, one `marked` and two swapped dependencies; two problems swapped and one left out; a candidate made slower on purpose.
- **Decides:** a cause of a later step that the counts do not confirm drops the step. The goals of the spec and the thresholds of steps 2 to 4 are confirmed or changed from these counts, and the owner is told.

### 1. Tests first · M

- **Prerequisites:** 0.
- **Writes:** `tests/unit/flow_fields_test.cpp` (new), `tests/unit/flow_alloc_test.cpp` (new, links `alloc_counter.cpp`), `tests/unit/flow_verify_test.cpp`, `tests/unit/flow_scaling_test.cpp`, `tests/unit/CMakeLists.txt`.
- **Change:** tests that pass on the baseline:
  - each field that the printer leaves out, on programs that set it both ways
  - two bodies in a row with the same names, a `match`, a `&&`, a `?` and a `for`, in both orders, so that storage kept between bodies cannot leak
  - a graph with faults of rule 1 alone, and one fault for each of rules 2 to 6 in shared blocks and instructions, with the exact order of the problems
  - allocations of lowering and of verification, with the baseline counts as limits, counting `std::pmr` heap memory too, which `alloc_counter.cpp` alone misses with the DLL runtime
  - scaling: one body that names many functions and constants, in ascending and in descending order
- **No behaviour changed:** no compiler file is written. Each test fails when the value it pins is changed by hand.

### 2. Storage of the lowering · M

- **Prerequisites:** 1.
- **Writes:** `flow/lowering.hpp`, `flow/lower.cpp`, `flow/lower_control.cpp`, `flow/lower_values.cpp`, `flow/builder.hpp`, `flow/builder.cpp`, `flow/lower_aggregates.cpp`, `flow/lower_index.cpp`, `compiler/analysis/flat_map.hpp` (`clear` only), `tests/unit/flat_map_test.cpp`, `tests/unit/flow_builder_test.cpp` (the test of `reset` only), `tests/unit/flow_alloc_test.cpp`.
- **Change:** `GraphBuilder::reset(Graph&)` keeps its vectors and its table, and makes the root node new, as it holds the chain block of the last body. `locals_`, `used_` and `converted_` become tables that keep their storage and insert in constant or amortised constant time, such as `FlatMap` with `clear`; a sorted vector with insertion in the middle is not used. A `MatchFrame` is moved to its next step, which changes the signatures of `run` and of its steps.
- **Accept:** allocations of lowering at least 20% lower on mixed code (step 0: the named sites hold 21.8%, and 26.5% with the list of `GraphBuilder::exit` and `scopes_`, which may be included), time no worse.
- **No behaviour changed:** B, D, `flow_*_test`, `ownership_*`, `lower_*`, G, M.

**Result (29 December 2026): accepted.** Lowering allocations on mixed code 426,685 to 312,791 (-26.7%), verification's unchanged. Timed three times, one more than contract M allows, at the owner's request: the first two were disturbed on the two largest shapes. Clean pairs: lowering 6% to 9% faster on the four main shapes, verification between no change and a loss whose interval ends at 1.51% or less.

### 3. Operand lists · S

- **Prerequisites:** 2.
- **Writes:** `flow/lowering.hpp`, `flow/lower_values.cpp`, `flow/lower_aggregates.cpp`, `tests/unit/flow_alloc_test.cpp`.
- **Change:** reserve arguments and parts from the count in the syntax. Pop operands into storage that is kept.
- **Accept:** fewer allocations on calls and literals by the count of step 0, and peak live bytes not higher.
- **No behaviour changed:** B, D, `flow_lower_test`, `flow_aggregate_test`, `flow_index_test`, G, M.

**Result (29 December 2026): accepted.** Lowering allocations on mixed code 312,791 to 295,015 (-5.7%) against step 2, peaks unchanged. Against the start, lowering is 10% faster on mixed code. The first timing run reached a possible verification loss of 2.19% on the mixed shape; the one repeat contract M allows ends at 1.13%. Timed on the mixed, functions, locals_short and results shapes, the last three once.

### 4. Storage of the verifier · M

- **Prerequisites:** 1.
- **Writes:** `flow/verify.cpp`, `flow/dominators.cpp`, `tests/unit/flow_alloc_test.cpp`.
- **Change:** the copy of the parameter list in the structure rule and the walk stack of `Dominators::number` take scratch memory, as do other private lists that step 0's counts by call site name. `Taken::temps_`, `pushed_` and the members of `Dominators` stay (see the spec). A large graph still takes from the heap, so that one rule frees for the next.
- **Accept:** allocations of verification fall by at least 80% of what step 0 counts at these sites, a number fixed after step 0, with time and peak no worse. Step 0 counts 32,320 of 121,200 on mixed code, so at least 25,856 go. If the sites hold under 5% of verification's allocations, the step is dropped.
- **No behaviour changed:** B, D, V, `flow_verify_test`, `flow_graph_test`, `flow_closure_test`, `ownership_*`, G, M, and whole runs of `nex check`, as ownership uses `Dominators`.

**Result (30 December 2026): accepted by the owner, although contract M did not pass.** Verification allocations on mixed code 121,200 to 88,880 (-26.7%, all 32,320 at the named sites), peaks no higher. Timed twice against the start on the mixed, functions, locals_short, results and try_owners shapes. The harness marked the repeat undecided, as other programs were running; no interval in it reaches a loss over 2% against the start (worst: locals_short verification, +1.00%, upper end 1.92%), and whole runs were faster.

### 5. Name every instruction kind · S

- **Prerequisites:** 4.
- **Writes:** `flow/facts.cpp`, `flow/verify.cpp`.
- **Change:** `consumed_into`, the structure check and `open_mark` become visits with one overload for each kind and no catch-all.
- **Accept:** time no worse. A kind added by hand to `InstructionData`, and not committed, fails to compile at all three.
- **No behaviour changed:** B, D, V, `flow_*`, `ownership_*`, G, M, and whole runs of `nex check`, as ownership calls `consumed_into`.

**Result (31 December 2026): kept by the owner, although contract M did not pass.** The one repeat, on the mixed shape with the machine idle: verification 1.93% slower than after step 4 (interval to 2.17%, limit 2%) and 2.02% faster than at the start; lowering and the whole run unchanged or faster than after step 4. An added instruction kind fails to compile at all three places.

### 6. State of one body · M

- **Prerequisites:** 2, 3.
- **Writes:** `flow/lowering.hpp`, `flow/lower.cpp`, `flow/lower_aggregates.cpp`, `flow/lower_control.cpp`, `flow/lower_index.cpp`, `flow/lower_values.cpp`.
- **Change:** the members of the graph in hand move into `BodyState` with one `clear`. `start` sets the module and the graph and calls it.
- **Accept:** exact allocation counts equal, time within the restructuring rule.
- **No behaviour changed:** B, D, the two-body tests of step 1, G, M.

**Result (31 December 2026): accepted.** Allocation counts equal to those after step 5. On the four main shapes no loss over 2% is possible within the intervals, against step 5 or the start. Against the start, lowering and verification together are 6.1% to 8.1% faster.

### 7. Split the verifier · S

- **Prerequisites:** 5.
- **Writes:** `flow/verify.cpp`, `flow/verify.hpp` (new, private), `flow/verify_structure.cpp`, `flow/verify_scopes.cpp`, `flow/verify_values.cpp` (all new), `compiler/analysis/CMakeLists.txt`.
- **Change:** move code only. The rules run in the order they run today.
- **Accept:** the diff holds moves, includes and namespace changes and nothing else.
- **No behaviour changed:** B, D, V, `flow_verify_test`, G, M.

**Result (31 December 2026): accepted.** `verify.cpp` is 74 lines, with the rules in three files and their shared types in `verify.hpp`; the rules about spans and resolved types went to `verify_structure.cpp`. Beyond the moves: two wrapper functions, `check_structure` and `check_scopes`, and the includes. No loss over 2% on the four main shapes. Against the start, verification is now 2% to 8% faster and lowering and verification together 7% to 9%.

### 8. Close · M

- **Prerequisites:** 0 to 7.
- **Writes:** `docs/architecture.md`, `docs/reviews/nex-check-performance.md`, `docs/cpp-style.md`, this plan.
- **Change:** record results, rejected steps and missed goals.
- **No behaviour changed:** the full suite once on `clang-cl-release` and once on `msvc-release` (it did not build at 765a180, so every `flow/` object must compile and the failing objects are compared with those of a0de373; a `/WX-` copy outside the repository runs the tests), `format-check`, `tidy -- -k 0`, B, D and V over everything, M on every shape with scaling exponents, whole runs with peak working set, and a review of the whole branch.

**Result (31 December 2026): accepted by the owner, although contract M did not pass on three small lowering timings (`big_struct`, `else_if`, `views_loop`) and the mixed-code time goal was missed (9.0% against 10%).** Full `clang-cl-release` suite (2,903 tests and 287 slow ones) and `format-check` clean on the final tree (d458fc51c057d167). `tidy` was clean over the whole project before the last three edits, a test and two comments; only the test file was run again. `msvc-release` fails on the same 19 objects as at a0de373, none of them a source of `flow/`; with `/WX-` the only tests not built are the 7 programs that need `tests/ir/eval.cpp`. B, D and V: no difference in 31,344 runs. M on 43 shapes: figures, exponents and the missed goals are in the [performance review](../reviews/nex-check-performance.md#the-slice-7-refactor). Lint fixes changed `id_of` and `slot_of` of `verify_scopes.cpp`, which lost `noexcept`, and the tests. The branch review found no code defect; its points led to one test (`TheEndOfABodyStaysInItsModule`), three comment fixes and a peak-memory probe of a large body followed by another, which shows no increase. Recorded, not changed: a missing local in `lower_values.cpp` now throws `bad_optional_access` where it threw `out_of_range`, which only a compiler bug can reach.

## Order

```text
0 -> 1 -> { 2 -> 3 -> 6 | 4 -> 5 -> 7 } -> 8
```

The two chains share only `flow_alloc_test.cpp`, where each writes its own limits. They could run side by side. Builds and measurements cannot.

## Shared with the slice 8 refactor

| Shared | Risk | Rule |
|---|---|---|
| `graph.hpp`, `flow.hpp`, `mentions.hpp`, `dominators.hpp`, `modes.hpp` | A change of a declaration by either side breaks the other | Slice 7 changes none. Slice 8 is asked to change none, or to say so first |
| The order of instructions, temporaries and blocks | Slice 8's comparisons read diagnostics that depend on it | Contract D keeps it |
| `ownership/ownership.cpp:151` | Only the extension of the spec needs it | Not done without both |
| `tests/unit/ownership_*` | They build graphs by hand and lower real ones | Slice 7 runs them and edits none |
| `tests/unit/flow_fixture.hpp` | Three `ownership_*` tests and `constant_table_test` include it | Additions only, by either side |
| Cost of `Dominators`, `consumed` and `consumed_into` | Steps 4 and 5 move slice 8's time and allocation baselines | Slice 8 measures again after that merge |
| `flat_map.hpp` | Used by slices 5 and 6 too | Only `clear` is added |
| `tests/unit/CMakeLists.txt`, `compiler/analysis/CMakeLists.txt`, `docs/architecture.md`, `docs/cpp-style.md`, the performance review | Merge conflicts | Each adds its own lines; the second to merge resolves |
| The baseline | Once one merges, the other's baseline is old | Rebase, then run B, D and V again before merging |
| Jobs and measurements | More than 6 jobs, or timing on a busy machine | `-j 2` each; M only with the others idle |

Slice 6's branch (`claude/refactor-slice-6-generics-880729`, read on 29 December 2026) writes no file of `flow/`. It shares only `tests/unit/CMakeLists.txt`. It takes ADR numbers 0032 and 0033. This plan writes no ADR.

## Risks

| Risk | How it shows | Way back |
|---|---|---|
| Storage kept between bodies leaks state into the next | two-body tests, D over many bodies | build it for each body again |
| A new table moves an element that a reference holds (`defaulted_fields` returns one) | tests with growth; `defaulted_` stays a map | keep the map |
| A new table makes lowering quadratic | the scaling test of step 1 | keep the map |
| A moved frame is read after the move | B, D, `tidy` use-after-move | copy again |
| Verifier storage from one resource grows the peak of a large graph | peak live bytes on `big` shapes | heap above the block limit, as today |
| Lowering is too small a share for the time goal to show | step 0 | judge by allocations, claim no time gain |

## Questions for the owner

1. **Should storage of the verifier be kept from graph to graph?** It needs one changed line in slice 8's `ownership.cpp`. Recommended: no for now; reconsider at step 8, after both refactors.
2. **Remove the open marks of slice 7?** It changes the graph and `ownership/`. Recommended: a follow-up after both refactors.
3. **May each accepted step be committed on this branch?** Otherwise accepted states are kept as patch files.
4. **Is a partial gain acceptable?** Lowering and verification are perhaps a quarter to a third of a run, so 10% there is about 3% of `nex check`. This share is from older measurements.
