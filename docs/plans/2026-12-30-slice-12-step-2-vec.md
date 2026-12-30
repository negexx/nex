# Slice 12, step 2: `Allocator` and `Vec`

Spec: [slice 12](../specs/2026-12-30-slice-12-resources.md). Record: [ADR 0050](../decisions/0050-vec-and-allocator-lowering.md), proposed. Mode: critical. No task starts before the record is accepted. No edit in `compiler/analysis/flow` is planned: stop and report if one is needed.

Each task starts with its failing test, is its own commit, and runs `format-check`. `tidy` runs once, in the last.

| Task | After | What | Test first | Main files |
|---|---|---|---|---|
| 1 | record | `Allocator` type and `Allocator.heap()` | `names_builtins`, `pass/allocator_heap.nex` | `names/builtins.cpp`, `analysis.hpp`, `context.hpp`, `types.cpp` |
| 2 | 1 | NX0602 for `Allocator` | `fail/vec_of_allocator`, `pass/option_of_allocator`, an inferred case | `view_headers.cpp`, `constraints.cpp` |
| 3 | 2 | `from` on an owner result, NX0206 | two pass cases and `fail/two_allocator_parameters` | `view_headers.cpp` |
| 4 | 1 | Generic built-in statics, `Vec.new`, `new_in` | `analysis_generics`, `fail/bare_vec_new` | `signatures`, `calls.cpp`, `generics.cpp`, `member_tables.cpp`, `conformance.cpp` |
| 5 | 4 | `allocator`, `clone`, `insert`, `remove`, `extend`, `pop` in the checker | a corpus case each, live views, self-extend | `builtins.cpp`, `calls.cpp`, `arrays.cpp`, `member_tables.cpp` |
| 6 | record | IR type, layout, built-ins, verifier, printer | `ir_layout`, `ir_verify`, `ir_print` | `compiler/ir/` |
| 7 | 6 | Growth header and interpreter; the event format changes in a commit of its own | `vec_growth`, `ir_eval` | `runtime/vec_growth.hpp`, `tests/ir/` |
| 8 | 5, 7 | Lowering | `lower_builtins`, `lower_cleanup` | `compiler/lower/` |
| 9 | 7 | Runtime providers and growth | `native runtime_test` | `runtime/nex_rt.*` |
| 10 | 8, 9 | Native harness, then `len`, `get`, views, drop, then `reserve`, `push`, `clear` | the programs left out "before slice 12" | `compiler/llvm/`, `tests/native/` |
| 11 | 10 | Native `clone`, `insert`, `remove`, `extend`, `pop` | a program each: first, middle, last, out of range, size zero | `compiler/llvm/` |
| 12 | 11 | Fail each allocation in turn, two providers, both profiles | every block released once, by its provider, size and alignment | `lower_corpus`, `agree_test` |
| 13 | 10 | `payload` and `inspect` of `Nex.md`, built | `native build_test` | tests only |
| 14 | all | Documents and the final gate: both presets, `format-check`, `tidy`, review | | reference, contracts, architecture, site, records |

Checks: `ctest --preset clang-cl-release -j 3 -R <area>` for tasks 1 to 8, `clang-cl-native` for 9 to 13, and both in full for 14.

Risks: a double release (task 12 and the header check), schedules that differ (one header), an expected event string that hides a regression (the format change is alone), and a conflict with the flow refactor (no flow edit).
