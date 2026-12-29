# Slice 6 refactor: generics with constraints

**Status** · Approved by the project owner, 26 December 2026. ADRs 0032 and 0033 accepted 28 December 2026. Mode critical. Baseline: `main` at 765a180. Plan: [slice-6-refactor](../plans/slice-6-refactor.md). Decisions: [ADR 0032](../decisions/0032-generic-inference-boundary.md), [ADR 0033](../decisions/0033-persistent-array-storage.md).

## Goal

Give the generics part of the checker its own modules with a clear boundary, and make it use less time and memory. Every output stays the same byte for byte.

## Not in this work

- Any change to the language, a diagnostic, its text or its order.
- Name resolution, ownership, flow lowering, IR lowering.
- The dead `open_length` code (about 20 sites, [ADR 0014](../decisions/0014-generics.md)), mostly in shared files.
- `TypeTable`, `Context`, declarations, view rules (`view_headers`) and expression typing, which belong to the slice 5 refactor.

## Baseline

`nex check` only, clang-cl 23.1.7 Release, Ryzen 5 5600 pinned to one CPU, 9 runs (3 for the worst cases), two passes. Other sessions were sometimes building; two second-pass medians were discarded for that. Sizes are in generator units. The three worst cases are the programs of three `AnalysisScaling` tests.

| Program | Lines | ms, pass 1 / 2 | Peak MB | Allocations | Slice 6 share of samples |
|---|---:|---:|---:|---:|---:|
| mixed_800 (control) | 80,800 | 748 / 692 | 49.6 | 2.52M | 9% |
| gbodies_1200 | 85,200 | 490 / – | 49.2 | 1.15M | 15% |
| gconform_2500 | 57,500 | 878 / 879 | 79.5 | 3.88M | 15% |
| impls_4000 | 32,004 | 254 / 258 | 27.3 | 1.15M | 18% |
| gmix_1000 | 46,000 | 630 / 632 | 55.1 | 2.35M | 22% |
| instances_2500 | 15,004 | 253 / 250 | 26.3 | 0.91M | 23% |
| gresults_4000 | 48,008 | 604 / 612 | 54.9 | 2.79M | 24% |
| gtypes_1600 | 24,000 | 581 / – | 47.9 | 2.31M | 25% |
| generic_chain_9000 | 36,002 | 463 / 455 | 45.1 | 2.18M | 27% |
| gneeds_3000 | 27,002 | 468 / 473 | 37.7 | 2.52M | 30% |
| array_lengths_8000 | 16,001 | 420 / 416 | 33.1 | 2.47M | 45% |
| constants_10000 (bimodal) | 20,001 | 223 / 226 | 22.8 | 1.28M | 77% |
| worst: receivers | 25,005 | 6,010 | 320 | 8.4M | 71% |
| worst: instances_each | 100,002 | 5,466 | 591 | 10.4M | 27% |
| worst: uses | 200,008 | 10,916 | 793 | 19.2M | 31% |

"Slice 6 share" is the share of 1 ms samples with a slice 6 file anywhere on the stack. Growth from half size to full size is linear (exponent 0.8 to 1.05) in gbodies, gconform, array_lengths, mixed and gmix.

Facts that drive the plan:

- In `receivers`, `PersistentArrays::stored` is 23.8% of the time and holds 55.8% of the live bytes at the peak (31.8% in `uses`). `grow_table` is 5.7% of the time, memmove 5.6%.
- `Walker::substitute_list` makes 42.2% of the allocation calls of `receivers` and 14.9% of `uses`.
- `generics_.try_emplace` (`generics.cpp:211`) holds 5.1% of the peak of `gmix` and 7.6% of `gconform`. It makes a map node with room for a whole signature (160 bytes) for every called function, generic or not.
- In programs of constants, `requirements.cpp` is 7 to 20% of self time, `needs.cpp` 3 to 9%, `components.cpp` 3 to 10%.

## What gain to expect

The share above is the most that slice 6 could ever save, if all its code cost nothing. The gains are a hypothesis: about a quarter of the share, a third where one known cost dominates.

| Programs | Expected gain (hypothesis) |
|---|---|
| mixed | 0 to 2%, inside the noise |
| gbodies, gconform | 2 to 4% |
| impls, gmix, instances | 3 to 6% |
| gresults, gtypes, generic_chain | 4 to 7% |
| gneeds / array_lengths / constants | 5 to 8% / 10 to 15% / 15 to 25% |
| receivers | 15 to 25%, and less peak memory |
| instances_each, uses | 5 to 10% |

Outside slice 6, ownership with flow lowering is 31 to 37% and `names::resolve` 14 to 22% of ordinary programs. This work promises no gain there.

## The design today

- `Walker` (`walker.hpp`, 1,471 lines) types expressions and also holds all state of generic inference: signatures, binding states, eight memos of substitution and matching, suspended uses, and the search over requirements. 22 of its data members serve generics only.
- The binding and substitution code needs only the type table, the context and a signature, but is a set of `Walker` members, so it cannot be tested or read apart from the walk.
- `Inference` holds the whole state of a call. Code that only substitutes the arguments of a receiver makes a whole one (`of_instance`, `calls.cpp`, `aggregates.cpp`, `instances.cpp`, `record_use`).
- `PersistentArrays` holds 76-byte nodes in one vector, so growth copies all nodes while both copies are live. Its table holds only node numbers, so growth hashes every node again and a probe compares whole nodes.
- Requirements run a general search over every component, also over one constant that depends on no other, which is the usual case.

## The target design

Arrows mean "uses". Nothing below points back to `Walker`.

```
Walker (generics.cpp: the steps of a call, fill)
  -> InferenceState (inference.hpp)      calls under way, suspended uses, solutions
  -> BindingEngine (bindings.hpp)        states, bounds and every memo keyed by a state
       -> Signatures (signatures.hpp)    what a declaration says of its parameters
       -> PersistentArrays
  -> list_instances (instances.hpp)      a free function over Signatures and BindingEngine
  -> NeedSearch, NeedGroup (requirements.hpp)
```

- `Signatures` owns `GenericSignature`, `Constructor` and the parameters that a type mentions. It is built from a `Context`.
- `BindingEngine` owns the binding states and every memo keyed by one. It works on a small value, `Bindings { signature, state, unbound }`. `Inference` holds one. A caller that only substitutes makes no `Inference`.
- The steps of a call (`begin_`, `continue_`, `finish_generic_call`, `conclude`, `resume_use`, `fill_*`) stay `Walker` members: they push work and write tables. Only their state gets its own type.
- `match_start` needs `ViewSite`, which `work.hpp` gives to `bindings.cpp`, where it is.
- `conditions.cpp` and the algorithm of `Learned` retries do not change: no measurement asks for it, and the order in both can be observed.

## What must stay the same

**Output.** Exit code, stdout and stderr, byte for byte, for text, `--json` and `--emit=interface|deps|cfg|instances|ir`.

**Library results.**

| Result | Why it can be observed |
|---|---|
| The number of every `TypeRef` | `analysis_dump.hpp` lists types by number; `GenericSignature::own` is sorted by it; `conditions.cpp` walks a map keyed by it |
| The number of every `ListRef` | `conditions.cpp` walks a map keyed by it and keeps found order for ties |
| The order of `Analysis::instances` | It is the library result, and it decides which use reports NX0605. `--emit=instances` sorts by text, so it does not show the order among instances |
| The order of `GenericSignature::groups` | It orders the parts of a source |
| `generic_uses`, `generic_types`, expression types and targets | Ownership, flow and lowering read them |
| The order of arcs from `arcs_of` and of `Learned` | It decides the order of typing, so which report comes first |
| The order of reports | They are the output |

`ArrayRef` numbers of binding states and numbers of `Bound` appear only in memo keys and may change.

**Containers.** A hash container may replace an ordered one only where nothing iterates over it. Checked by reading: `generics_`, `mentioned_`, `mentions_`, `states_`, `matched_`, `asked_`, `bound_numbers_`, `NeedSearch::numbers`, `typed_`, the map in `graph_of`. These stay ordered: `Learned`; `own_` and `owner_` in `conditions.cpp`; `groups` and `positions` in `Signatures`; `cycle` in `process_component`; `suspended_`, `unnamed_`, `catches_`.

## The proof of the same result

1. **Reference.** A Release `nex.exe` built from 765a180, with its SHA-256 recorded. The slice 5 merge must itself have been proved against 765a180.
2. **Inputs.** Every file and package of `tests/conformance`; every shape of `bench/compiler/gen.mjs` at a small size, `err_*`, `modules` and `hub` included; the generic shapes at a small and at the baseline size; the three worst cases; new programs with errors in generic code (NX0401, NX0403 to NX0405, NX0501, NX0605, NX0701); one program in which two instances print the same line (this checks the numbering, not the order).
3. **Runs.** Seven for each input: text, `--json` and the five `--emit` forms. The worst cases run text and `--json` only.
4. **Compared.** Exit code, stdout and stderr as bytes. The tool prints the number of runs and fails below the number expected.
5. **Negative controls, all required.** A flipped byte in one candidate output is reported by the compare tool for exactly that run. A local build that reports two diagnostics in the other order is reported by the compare tool. A local build that reverses `Analysis::instances` is reported by the library comparison of item 6. These builds are never committed.
6. **Library level.** A small program links `nex_analysis` and prints `analysis_fixture::dump`, then each module's `generic_uses` and `generic_types` with raw numbers, then `instances` in order and `types.size()` and `types.lists()`. Built with reference and candidate sources, outputs compared for all inputs but the worst cases. Its reference is the merged slice 5, which may number types differently from 765a180; the CLI reference stays 765a180.
7. **A committed guard.** A unit test pins type numbers, list numbers and instance order of a small generic program. It is written after the slice 5 merge and passes before the first change of slice 6.

Earlier rounds compared 3,521 runs and 592 over ownership programs ([performance review](../reviews/nex-check-performance.md)). This proof has no fewer.

## Requirements

- R1. Output and library results as above.
- R2. No slice 6 type or data member is declared in `walker.hpp`, except one member each for `Signatures`, `BindingEngine` and `InferenceState`, the requirement set `typed_`, the type parameters in scope (`scope_function_`, `scope_names_`, `conditional_`), the search over requirements (`needs_`, `learned_`, `missed_`), `case_payloads_`, and what values say of a type that is not solved (`Agreement`, `assigned_`, `said_`). Amended by the project owner on 29 December 2026, after the branch review: the first wording did not list these members.
- R3. `signatures.hpp` and `bindings.hpp` do not include `walker.hpp`.
- R4. At the end, in both timing passes, no baseline program is slower by more than its time limit (the larger of 2% and its measured noise floor) or uses more than 1% more peak working set.
- R5. Each optimization meets its own threshold or is removed.
- R6. Every scaling test passes with its time and memory bounds unchanged.
- R7. C++ follows the [C++ standard](../contracts/cpp-style.md). No C++26.
