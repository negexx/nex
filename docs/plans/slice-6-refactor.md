# Slice 6 refactor plan

**Status** · Approved by the project owner, 26 December 2026. Steps run; the outcome of each is in the [execution record](../reviews/slice-6-refactor-results.md). Spec: [slice 6 refactor](../specs/2026-12-26-slice-6-refactor.md). ADRs 0032 and 0033 (accepted 28 December 2026). Line numbers are those of 765a180 and will move when slice 5 lands.

## Approach

Measure first, then remove cost inside slice 6's own files, then move the state out of `Walker` and change the memos where they then live. Local optimizations come before the moves, so each is measured and dropped on its own. Moves change no algorithm, so a difference in output points at the move.

Rejected:

| Alternative | Why |
|---|---|
| A new inference engine | Output depends on many small rules (tentative bounds, deferred uses, retyped catches). It could save at most 15 to 30% in ordinary generic programs |
| Move the call steps and `fill_*` out of `Walker` | They push work and write tables; it needs an interface as wide as `Walker` |
| Hash maps everywhere | Some maps are walked and their order is the output |
| `std::deque` for array nodes | The MSVC library puts one element of this size in a block: an allocation per node |
| Chunks that double in size | Up to half of the last chunk is unused, and a scaling test bounds committed memory |
| Nodes of variable length | Worst cases have full nodes; no profile shows a gain |
| A rewrite of `restrict_sparse` | 0.5 to 2.2% in the worst cases |
| One change set for all | A regression could not be found or backed out |

## Rules for every step

- Release only, always `-j 2`. Time only when nothing else builds; discard overlapping runs.
- The output reference is the frozen exe of 765a180. The speed base is a Release build of the merged slice 5; each optimization is compared with the last accepted build.
- Times: both exes interleaved, one CPU, 9 runs (3 for worst cases), two passes.
- **A gain counts** only where the median is lower by the threshold in both passes. The control moved 7.5% between the baseline's two passes, most others about 2%.
- **Time limit** of a program: the larger of 2% and its noise floor from step 1. **Guard G**: no baseline program slower by more than its time limit in both passes, peak working set (as `bench.py` reads it) not higher by more than 1%, allocation count (the counting build) not higher by more than 0.5%. Steps 10 to 13 are compared with the build accepted after step 9, so small losses cannot add up unseen.
- Every peak named in a threshold is peak working set, except where a step says live bytes.
- **Reject** means: remove the change, record the numbers, go on. No second try without a new measurement.
- After each step: check **C**. After steps 6, 10 and 13 also the compare tool on all inputs.
- `tools/measure_frontend.ps1` is blocked by PowerShell policy and is not used; the policy is not changed. `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails for that reason already.

Check **C**:

```sh
cmake --build --preset clang-cl-release -j 2
ctest --preset clang-cl-release -j 2 -LE slow
cmake --build --preset clang-cl-release -j 2 --target format-check
node bench/compiler/compare.mjs <reference exe> <candidate exe> small
```

## Order

```
1 harness -> 2 attribution, guard test ->[slice 5 merged]->
  3 requirements | 4 needs | 5 conformance | 6 chunks -> 7 stored hash -> 8 fixed paths | 9 lookup first
-> 10 Signatures -> 11 BindingEngine -> 12 memos -> 13 InferenceState -> 14 close
```

Steps 3, 4, 5, 6 and 9 touch different files and may be written in parallel, but are measured one at a time. 6 to 9 are verified together on the worst cases, since they act on the same allocations and peak. Steps 1 and 2 need nothing from slice 5. Steps 3 to 9 touch no shared file but land after slice 5 and use it as speed base. Steps 10 to 14 need slice 5 merged.

## Steps

### 1. Harness and frozen reference (cost M)

- **Motive:** the proof requirement. No speed claim.
- **Files:** `bench/compiler/generics.mjs` (generators; six of the baseline shapes exist only there), `compare.mjs`, `bench.py`, `count.cpp` (the allocation counter linked into a second `nex.exe`, with its link script), `dump.cpp` with a CMake target (the library comparison of the spec), `docs/reviews/slice-6-refactor-results.md`. Agree names with the slice 5 session first.
- **Noise floor:** run the reference against itself, interleaved, for every program, two passes; record the largest difference of medians for each. `constants_10000` is bimodal: record both modes, and decide step 3 on allocations if they cannot be separated.
- **Interface:** `node compare.mjs <reference> <candidate> small|full [--control]`; exit 0 only if every run is equal and the count is right.
- **Check:** reference against itself gives no difference; `--control` reports exactly one; the build with two diagnostics swapped is reported by `compare.mjs`; the build with reversed instances is reported by the dump comparison (the CLI output cannot show it).
- **Accept:** all controls detected. Otherwise nothing else starts.

### 2. Attribution and guard test (cost S)

- **Motive:** three costs are known by file, not by cause.
- **Files:** `tests/unit/analysis_generics_order_test.cpp` (new), `tests/unit/CMakeLists.txt`.
- **Work:** the guard test of the spec (after the slice 5 merge, since that may renumber types); split by caller the allocations of `substitute_part`, `substitute_list`, `state_of`, `tally`, `fragment`; split the peak of `PersistentArrays::stored` between nodes and the freed copy; run `ManyCallsThatUseInstancesWithManyArguments` alone and record seconds and MiB (ADR 0014: about 77 s and 1,261 of 1,536 MiB, under a 120 s limit).
- **Check:** C; the new test passes with no compiler change.
- **Accept:** each hypothesis of steps 6 to 9 has a number, or that step is dropped.

### 3. Requirements: a component of one node (cost S)

- **Motive:** `constants_10000`: `requirements.cpp` 19.5% and `components.cpp` 10.1% self.
- **Files:** `requirements.cpp`, `tests/unit/analysis_constants_test.cpp`.
- **Change:** `typing_order` answers a one-member component at once (broken where it has a hard arc to itself), with no map, graph or search. `process_component` calls `cycle_places` only where a group is broken. The map in `graph_of` becomes a `FlatMap` or sorted vector. `components.*` do not change (`lower.cpp` and `ownership/moves.cpp` use them).
- **Tests first:** a constant that needs itself; a default that reaches itself through a soft arc only; a length alone in a cycle.
- **Check:** C and `ctest -R "Analysis(Constants|Depth)"`.
- **Accept:** `constants_10000` or `array_lengths_8000` faster by 8% or more, and allocations of `constants_10000` lower by 10% or more.

### 4. Needs: look before building (cost S)

- **Motive:** `needs.cpp` 3 to 9% self in programs of constants.
- **Files:** `needs.cpp`.
- **Change:** `Needs::written_form` looks in `written_` before it makes its stack and set.
- **Accept:** allocations of `gneeds_3000` lower by 1% or more.

### 5. Conformance: compare without copies (cost M)

- **Motive:** `gconform_2500`: `conformance.cpp` makes 6.3% of allocation calls (`user_method` 2.1%, `differs` 1.8%).
- **Files:** `conformance.cpp`, `tests/unit/analysis_conformance_test.cpp`.
- **Change:** a compared method is a view (spans over the `FnTypes` and generics of the context); only a built-in method owns lists. `same_type` answers equal types before it allocates. The local walk for errors becomes `TypeTable::has_error`.
- **Risk:** a span into `Context` that moves. Take the view after the last call that adds declarations and say so in the type's comment.
- **Accept:** allocations of `gconform_2500` lower by 3% or more; the `has_error` change is design only, under G.

### 6. `PersistentArrays`: nodes in chunks (cost M, ADR 0033)

- **Motive:** `stored` holds 55.8% of the peak of `receivers`, 31.8% of `uses`; memmove is 5.6% of the time of `receivers`.
- **Files:** `chunks.hpp` (new), `persistent_arrays.{hpp,cpp}`, `tests/unit/chunks_test.cpp` (new), `persistent_arrays_test.cpp`.
- **Interface:** `template <class T, std::size_t PerChunk> class Chunks` with `push_back`, `operator[]`, `size`; `PerChunk` a power of two. `node()` keeps its signature and its reference now stays valid. Shape, numbering and public functions do not change.
- **Measure:** 256, 1,024 and 4,096 nodes per chunk; keep the smallest within 1% of the best.
- **Check:** C, then each of the two large instance scaling tests alone.
- **Accept:** peak committed memory (`PeakPagefileUsage`) of `receivers` lower by 10% or more and of `uses` by 3% or more. Guard G still applies to the working set. (Changed after step 2, accepted by the owner on 27 December 2026: a prototype gave -5.6% and 0% of working set.)

### 7. `PersistentArrays`: the hash in the slot (cost S)

- **Motive:** `receivers`: `stored` 23.8% and `grow_table` 5.7% of the time.
- **Files:** `persistent_arrays.{hpp,cpp}`.
- **Change:** a slot holds the node number and 32 bits of its hash; growth reads no node; a probe compares nodes only on equal hashes. It costs 8 to 16 bytes per node, and about 16 more for a moment while the old table lives beside the new one.
- **Depends on step 6:** its memory condition is measured against the peak before step 6.
- **Accept:** `receivers` faster by 5% or more **and** peak committed memory of `uses` not above the value before step 6. Otherwise reject. (Changed after step 2, accepted by the owner on 27 December 2026: a slot of 8 bytes leaves about 1% of the gain of step 6.)

### 8. `PersistentArrays`: paths of a fixed size (cost S)

- **Motive:** `set` 13.6% and `resized` 2.9% of allocation calls of `receivers`; `open_children` 1.7% and `set` 3.4% of `uses`.
- **Files:** `persistent_arrays.{hpp,cpp}`.
- **Change:** a path has at most 8 nodes (32-bit size, 4 bits a level), so `set`, `resized`, `restrict` keep it in a `std::array`. `merge` of a span takes at most `kFanout` arrays, asserts it (it has no limit today; the callers read pass no more), and keeps them in an array.
- **Accept:** allocations of `receivers` lower by 12% or more.

### 9. Substitution: look before building (cost S)

- **Motive:** a walk whose root is already known still makes a stack. Step 2 refuted the first motive: growth of `waiting` is 1.4 to 2.3% of allocation calls; the 42% of `receivers` is the frame stack of `restrict`, which step 8 removes.
- **Files:** `substitution.cpp`, `generics.cpp`.
- **Change:** `substitute_part`, `fragment`, `state_of`, `tally` look up the root before they make a stack; stacks reserve `2 * kFanout`.
- **Accept:** allocations of `uses` lower by 8% or more and of `gtypes_1600` by 2% or more, measured after step 8. (Changed after step 2, accepted by the owner on 27 December 2026.)

### 10. `Signatures` out of `Walker` (cost M, ADR 0032)

- **Motive:** `generics_.try_emplace` holds 5.1% of the peak of `gmix` and 7.6% of `gconform`; `generic_signature` is 3.9% and 6.2% of `gmix` and `gresults` inclusive.
- **Files:** `signatures.{hpp,cpp}` (new), `generics.cpp`, `instances.cpp`, `substitution.cpp`; shared edits E1, E2, E6.
- **Interface:** `Signatures(Context&)` with `of(declared, owner_fixed)`, `of_nominal(nominal)`, `constructor(structure, fields)`, `mentioned(type)`.
- **Change:** signatures lie in a store with stable references (`Chunks`, or `std::deque` if step 6 was rejected), holding only generic ones; a `FlatMap<2, std::uint32_t>` gives number plus 1, or 0 for "not generic". Every early return that caches "none" today (`generics.cpp:175-187`, `:228-241`) inserts 0; an entry for a signature is added after it is made. `constructors_` stays a `std::map` (its size numbers the variants). Types are interned in the same order.
- **Accept:** peak of `gconform_2500` lower by 4% or more and of `gmix_1000` by 3% or more. Otherwise keep the map; the move stays, under G.

### 11. `BindingEngine` and `Bindings` out of `Walker` (cost L, ADR 0032)

- **Motive:** design only. Guard G.
- **Files:** `bindings.hpp`, `instances.hpp` (new), `substitution.cpp`, `generics.cpp`, `instances.cpp`; shared edits E1, E3, E6.
- **Interface:** `BindingEngine(Context&, Signatures&)`. Public: `state_of`, `receiver_state`, `substitute` (type and list), `instantiated`, `unify`, `tally`, `mentions`, `empty_state`, `instance_state`, and two named operations for the state arithmetic that `close_unfixed` and `first_unfixed` (`generics.cpp:996-1088`) do today with bounds and merges. Bounds, `element_of` and `is_fixed` stay private. `matched_`, `asked_` and `closing_` move into the engine, since they are keyed by states.
- **Change, three commits:** (a) `Bindings` inside `Inference`, `of_instance` returns `optional<Bindings>`; (b) the state and functions move; (c) the instance step becomes `list_instances(Context&, Signatures&, BindingEngine&)`, so `analyze.cpp` does not change.
- **Accept:** G, an equal dump, and `bindings.hpp` does not include `walker.hpp`.

### 12. Memos of the engine (cost S)

- **Motive:** `generics.cpp` makes 9.8% of allocation calls of `gmix`, 11.5% of `gtypes`; `tally` holds 3.8% of the peak of `receivers`.
- **Files:** `bindings.hpp`, `substitution.cpp`, `generics.cpp`.
- **Care:** `unify` changes the state (`generics.cpp:739-741`); build each key once, before the computation.
- **Change, two parts measured apart:** (a) `mentions_`, `states_`, `matched_`, `asked_`, `bound_numbers_` become `FlatMap`, inserting after the value is computed; `item_positions_` and `solutions_` stay, since references into them are held. (b) A tally becomes one packed word.
- **Accept:** (a) allocations of `gtypes_1600` or `gresults_4000` lower by 3% or more; (b) peak of `receivers` lower by 1.5% or more.

### 13. `InferenceState` and requirement types out of `walker.hpp` (cost M, ADR 0032)

- **Motive:** design only, under G. One exception: `NeedSearch::numbers` and `typed_` become hashed if constant programs gain 3% or more (`type_component` is 7 to 8% there).
- **Files:** `inference.hpp`, `requirements.hpp` (new), `generics.cpp`, `requirements.cpp`; shared edits E1, E4, E5.
- **Change:** `InferenceState` is a plain struct of `solutions`, `suspended`, `concluded`, `unnamed`, `catches`, `inferences` (not `calls`, which would read like `Walker::calls_`), with `under_way()` for the tests of `inferences_.empty()` in shared files.
- **Accept:** G; no slice 6 type is declared in `walker.hpp`.

### 14. Close (cost M)

- **Files:** `docs/architecture.md`, the ADRs, the results file, the head comment of `walker.hpp`.
- **Check:**

```sh
cmake --build --preset clang-cl-release -j 2
ctest --preset clang-cl-release -j 2
cmake --build --preset clang-cl-release -j 2 --target format-check
cmake --build --preset clang-cl-release -j 2 --target tidy -- -k 0
node bench/compiler/compare.mjs <reference> <candidate> full
node bench/compiler/compare.mjs <reference> <candidate> full --control
```

Then the baseline table twice against the frozen slice 5 build, and the dump comparison. If the largest scaling test times out beside another test, run it alone once and report both; raise no limit.
- **Accept:** R1 to R7. The results file lists what was kept and rejected, with numbers.

## Edits in shared files

Slice 5 owns these files. Each edit is made after its merge.

| Edit | File | Change | Step |
|---|---|---|---|
| E1 | `walker.hpp` | Include `signatures.hpp`, `bindings.hpp`, `inference.hpp`, `requirements.hpp`. Move out: step 10 `GenericSignature`, `Constructor`, `parameters_of`, `is_own`, `position_of`; step 11 `Part`, `part_of`, `part_at`, `Mentions`, `Fragment`, `Bound`, `Tally`, `Unbound`, `Side`, `PartPair`, `BoundPart`, `Substitution`; step 13 `Matched`, `Asked`, `Solution`, `SolutionKey`, `Inference`, `Filling`, `Suspended`, `PendingCatch`, `NeedGroup`, `Misses`, `NeedSearch` | 10, 11, 13 |
| E1 | `walker.hpp` | `generics_`, `mentioned_`, `constructors_` become `Signatures generic_signatures_` (`signatures_` is taken: `walker.hpp:1400`, built-in signatures); `bindings_`, `bounds_`, `bound_numbers_`, `tallies_`, `states_`, `mentions_`, `item_positions_`, `fragments_`, `merged_`, `substitutions_`, `matched_`, `asked_`, `closing_` become `BindingEngine engine_`; `solutions_`, `suspended_`, `concluded_`, `unnamed_`, `catches_`, `inferences_` become `InferenceState inference_`. Remove the declarations of moved functions | 10, 11, 13 |
| E2 | `calls.cpp` (353, 752), `sources.cpp` (357, 380, 389, 407), `aggregates.cpp` (215, 521, 785), `walker.cpp` (141) | Calls go to `generic_signatures_.of`, `of_nominal`, `constructor` | 10 |
| E3 | `calls.cpp` (530), `aggregates.cpp` (278, 428) | `Inference{...}` becomes `Bindings{...}`; call `engine_` | 11 |
| E4 | `work.hpp` (new, asked of slice 5) | Holds `ViewSite`, `may_form`, `parameter_site`, `ExprWork`, `CallForm`, `Callee`, unchanged; `inference.hpp` needs them. If slice 5 has not made it, slice 6 does, in step 13; it includes or declares `GenericSignature` | 13 |
| E5 | `aggregates.cpp` (468, 493, 499, 500, 508, 561, 688, 793, 794), `results.cpp` (the `inferences_`, `catches_`, `suspended_`, `concluded_`, `unnamed_` sites) | Members of `inference_` | 13 |
| E6 | `compiler/analysis/CMakeLists.txt`, `walker.cpp` (constructor) | Add `signatures.cpp`; initialize new members | 10, 11, 13 |
| E7 | `tests/unit/CMakeLists.txt` | Add the two new tests | 2, 6 |
| E8 | `walker.cpp` (`result_type`, 564), `arrays.cpp` (`is_open`, 243), `walker.hpp` | Make both free functions that the new headers can call. `result_type` keeps its error short cut and interns the list before the type | 10, 11 |

`member_type`, `parameter_type`, `generic_shape`, `infer_case` and the call steps keep their names in `Walker`.

Asked of slice 5, not required by any step:

1. `TypeTable`: an open hash table of numbers in place of `std::map<TypeData, TypeRef>`, same numbers. `intern` holds 5.0% of the peak of `gtypes`; its session measures 5.3% of analyze.
2. One byte of flags per type and list in place of 7 and 6 vectors.
3. A way to visit arguments without a new vector; `arguments()` is 1.8% of the allocation calls of `gtypes`. Keep `arguments()` for `lower` and `ownership`.
4. `accepted_` and `copy_` as `FlatMap`.
5. `view_headers.cpp`: `ViewRules::judge` and `facts` make 2 to 4% of allocation calls in all slice 6 programs; looking up `facts_` before making the work vector is the candidate.

## Files, and who reads them

**Written by slice 6** in `compiler/analysis/`: `generics.cpp`, `substitution.cpp`, `instances.cpp`, `requirements.cpp`, `needs.cpp`, `conformance.cpp`, `persistent_arrays.{hpp,cpp}`; new `chunks.hpp`, `signatures.{hpp,cpp}`, `bindings.hpp`, `inference.hpp`, `instances.hpp`, `requirements.hpp`; the tests, bench files and documents named above.

**Not changed:** `conditions.*` (`conditions.hpp` included), `constraints.*`, `components.*`, `flat_map.hpp` (flow uses it), `sparse_runs.hpp`, `view_headers.*`, `analyze.cpp`, `context.*`, `types.cpp`, `analysis.hpp`, `constant_table.hpp`, and everything under `flow/`, `ownership/`, `lower/` and `ir/`. **Flag for lowering:** no header that lowering includes by name changes, but `analysis.hpp` includes `persistent_arrays.hpp`, which steps 6 to 8 change.

| Reader | Uses (by search at 765a180) | Effect |
|---|---|---|
| `compiler/lower` | `TypeTable::arguments`, `argument`, `arity`; `components.hpp`, `constant_table.hpp`, `flow/`, `ownership/cleanup.hpp`, `ownership/events.hpp` | No list nodes, `generic_uses` or `instances`. Recompiled after steps 6 to 8, since `analysis.hpp` includes `persistent_arrays.hpp` |
| `analysis/flow` | `argument`, `arity`, `FlatMap` | None changes |
| `analysis/ownership` | `arguments`, `argument`, `arity`, `strongly_connected` | None changes |
| `tests/unit` | `list_node`, `lists()`, `rebuilt`, `PersistentArrays::node`, `count`, `restrictions` | Same meaning; node counts are pinned |

## Follow-ups, not in this work

- `names::resolve` (14 to 22% of ordinary programs; 16 to 36% of peak).
- Ownership and flow lowering (31 to 37%).
- The dead `open_length` code.
- `Learned` retries type the whole package again; no measurement of their cost.
- Generic state left in `aggregates.cpp` (`constrained_`, `constraint_scans_`, `interface_sizes_`).

## Risks

| Risk | How it shows | Way back |
|---|---|---|
| Types or lists interned in another order | Guard test, dump comparison, `--emit=instances` | Revert the commit |
| A `FlatMap` gets a key twice because computing the value added it | Wrong results or growth. Rule: look up, compute, look up again where it can recurse, insert | Revert the part |
| A dangling reference after a container changes | Wrong output or a crash in scaling tests. ASan is not in the Release presets; ask before running it | Back to `std::map` |
| The one-node shortcut changes which cycle is reported | Cycle tests, `--json` comparison | Drop step 3 |
| The largest scaling test passes 1,536 MiB or 120 s | Its printed figures after steps 6, 7, 8, 12 | Drop the step; never raise a bound |
| Slice 5 changes code that E1 to E6 edit | Conflicts | Re-read and correct the table before step 10 |
| Noise passes for a gain | The passes disagree | Reject |
| Cross-file calls slow hot small functions | Guard G at steps 10, 11 | Define them in the header, or revert |

Steps 1 to 9 leave the design as it is and can ship alone. If 10 to 13 fail their guard, stop after 9 and leave ADR 0032 proposed.
