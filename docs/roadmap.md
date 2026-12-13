# Nex implementation roadmap

The [language overview](../Nex.md) defines the goals. The [architecture](architecture.md) describes the C++23 implementation, and the [master plan](specs/2026-12-12-nex-master-plan.md) holds the detailed acceptance checklist. Slice 0 is documented. Slice 1 has started with the [Basic concepts reference](language/reference.md). It also holds the [full grammar](language/reference.md#grammar). Its semantic sections, conformance corpus and blind review are in place. What remains open is a compiler, from slice 2 onward, and a human review. [ADR 0003](decisions/0003-language-surface.md) records the current language choices.

A throwaway probe on 12 December 2026 built and ran a checked addition through LLVM 23.1.7's C++ API (see the [verified toolchain](architecture.md#verified-local-toolchain)). Slice 10 reproduces it inside the repository.

The first end-to-end milestone is slice 11. A C application calls a checked Nex decoder. A separate rejected program explains why a live view prevents mutation. Measure copying and allocations independently.

| Slice | Nex stage | Depends on | Exit condition |
|---|---|---|---|
| 0 · Project documentation | Preparation | None | Architecture, roadmap, C++23 decision and project instructions agree |
| 1 · Language reference | 0 · Semantics | 0 | Grammar and pass/fail examples specify observable behavior and expected diagnostics |
| 2 · Compiler foundation | 1 · Checker | 1 | CMake and Ninja build a C++23 driver without LLVM. CTest validates source locations and structured diagnostics |
| 3 · Lexing and parsing | 1 | 2 | Valid examples parse deterministically. Independent syntax errors retain their ranges |
| 4 · Modules | 1 | 3 | Resolve declarations, visibility and imports across files and print the dependency graph |
| 5 · Type checking | 1 | 4 | Type-check the decoder, matches and numeric loop. Reject incorrect types and unhandled results |
| 6 · Generic constraints | 1 | 5 | Verify constrained bodies and enumerate concrete instances without generating code |
| 7 · Control flow | 1 | 5 | Print deterministic per-function graphs with moves, branches, exits and source spans |
| 8 · Ownership | 1 | 7, plus 6 for generics | Validate returned origins across modules and diagnose invalidation at the borrow, conflict and last use |
| 9 · Lowering | 2 · Native library | 8 | Explicit cleanup and trap paths run in a limited test interpreter. Decoder outputs match independent cases |
| 10 · Native backend | 2 | 9 | Verify direct LLVM C++ integration, emit Windows x86-64 objects and test linked output. The LLVM-free configuration still passes |
| 11 · C demonstration | 2 | 10 | A C host calls the exported decoder. Independent tests check allocation counts, input-view identity and temporary copies |
| 12 · Resources and collections | 3 · Usable core | 11 | Test cleanup, buffer growth and allocation failure without leaks or double destruction |
| 13 · Specialization | 3 | 12 | Generate and report reachable instances and enforce constant evaluation limits |
| 14 · Developer release | 4 · Tooling | 12 | A fresh checkout builds a sample package. Validate formatting, tests, cache correctness and warm check times |
| 15 · Portability and measurement | 5 · Performance | 13 and 14 | Windows and Linux pass C ABI and conformance tests. Publish comparable benchmark inputs, outputs and timings |
| 16 · Extension experiments | 6 · Expansion | 15 | Evaluate transfer, precise borrowing, code sharing and metaprogramming separately against measured problems |

Slices 6 and 7 can proceed independently after type checking. Finish both before signing off generic ownership tests. Slices 13 and 14 can also proceed independently. Validate their combined cache behavior in slice 15.

The first implementation work follows the conformance corpus. A host-toolchain smoke test alone does not complete slice 2. Passing compiler tests does not establish Nex performance.

## Feature placement

The [C# and C++ catalogue](language/features.md) tracks options, alternatives and cost checks. Only the master plan's exit conditions gate a slice.

- **1–5.** Specify the call syntax, file modules, test blocks, default read access, contextual inference, constant bindings, typed errors and explicit discard. Keep source locations.
- **6–11.** Check interface constraints and implicit transfers, preserve evaluation order, construct fresh results into destination storage, and test the hosted error adapter alongside the C demonstration.
- **12–15.** Validate resource helpers, bounded containers, allocator failures, borrowed UTF-8, numeric conversion, compile-time evaluation, standalone files and expectation diagnostics. Benchmark direct construction, borrowed views and the cost of checks.
- **16 and beyond.** Evaluate closures and lazy pipelines, borrowed dynamic calls, enhanced allocator lifetimes, SIMD, reflection, contracts and concurrency independently. Keep the compiler baseline at C++23.
