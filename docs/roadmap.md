# Nex implementation roadmap

**Project status · 29 December 2026.** Slices 0–7 are implemented and merged into `main`. Slice 4 merged in PR #9 (`5c7ad27`) and its refactor in PR #18. Slice 5, type checking, merged in PR #12. Slice 6, generics with constraints, merged in PRs #16 and #17 ([ADR 0014](decisions/0014-generics.md), accepted). Slice 7, control-flow graphs (`nex check --emit=cfg`), merged in PR #14 ([ADR 0015](decisions/0015-control-flow-form.md), accepted). Slice 8, ownership checking, merged in [negexx/nex#20](https://github.com/negexx/nex/pull/20), [#21](https://github.com/negexx/nex/pull/21), [#22](https://github.com/negexx/nex/pull/22), [#27](https://github.com/negexx/nex/pull/27) and [#28](https://github.com/negexx/nex/pull/28): moves, mutable places, view headers, loans and view lifetimes, returned origins and loans through calls, with the [view cuts](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-8-cuts.md). Slice 9, cleanup and lowering ([change record](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-9-lowering.md)), merged in [negexx/nex#30](https://github.com/negexx/nex/pull/30): `nex check --emit=ir` prints a typed IR of a subset, and a test interpreter runs it. Slice 10, the native backend ([change record](changes/slice-10-native-backend.md)), merged in [negexx/nex#31](https://github.com/negexx/nex/pull/31) to [negexx/nex#33](https://github.com/negexx/nex/pull/33), with `nex build` for Windows x86-64; its last part (release mode, emit forms, line tables and the corpus sweep) merged in [negexx/nex#35](https://github.com/negexx/nex/pull/35). Slice 11, C exports and the decoder demonstration ([change record](changes/slice-11-c-exports.md), [ADR 0035](decisions/0035-c-exports.md)), merged in [negexx/nex#37](https://github.com/negexx/nex/pull/37). `Buffer` and `String` are not compiled yet, and there is no benchmark result. These are project milestones. A checkout of an earlier branch may only parse files.

The [language overview](../Nex.md), [reference](reference.md) and [architecture](architecture.md) describe the design. The [master plan](specs/2026-12-12-nex-master-plan.md) and approved slice specifications define delivery. The [backlog](backlog.md) tracks the work and the separate evidence needed to claim that each migration problem has been addressed.

## Current work

- **Keep slice 4 closed.** Package loading, name resolution, `--emit=interface` and `--emit=deps` provide the starting point. Checking modes and `from` clauses and inferring origins belong to slice 8.
- **Slice 4 refactor.** Merged in PR #18 with the adaptive source loader ([ADR 0016](decisions/0016-adaptive-source-loading.md)). Its measurements are in the [results](https://github.com/negexx/nex/blob/765a180/docs/reviews/slice-4-refactor-results.md).
- **Slice 11.** Implemented and merged in PR #37: a C application calls a checked Nex decoder through `@export(C)` and a generated header. Export checks in `nex check`, wider views and `ViewMut` are left. The known gaps of slice 6 (the per-type result condition, the instance listing of impl methods and the dead open-length code) stay recorded in [ADR 0014](decisions/0014-generics.md). Keep the 19 original type, result and constant failures as a regression set.

- **Owner decisions.** The [47 decisions of 23 December 2026](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions) are recorded in [ADR 0021](decisions/0021-feature-audit-rulings.md) (accepted) and await reference changes and checker work. Of them, the view cuts named above, the cut of `impl` for one exact instance and decision 9 are implemented. Slice 12, steps 3 to 6, implements match binding modes (ruling 12), field moves (ruling 13), the `drop` block (rulings 17 and 40) and the `edit` marker of ruling 1, which only `replace` requires so far ([ADRs 0054](decisions/0054-call-site-edit.md) to [0057](decisions/0057-drop-block.md)). The rest are not yet assigned to slices. Decision 39 moves `nex fmt` and `nex lsp` earlier than the developer release, without yet naming a slice; decision 38 makes closures the first feature to design once borrowing works.

A throwaway probe on 12 December 2026 built and ran a checked addition through LLVM 23.1.7's C++ API (see the [verified toolchain](architecture.md#verified-local-toolchain)). Slice 10 reproduced it inside the repository.

The first end-to-end milestone is slice 11. A C application calls a checked Nex decoder. A separate rejected program explains why a live view prevents mutation. Measure copying and allocations independently.

## Slice sequence

| Slice | Nex stage | Depends on | Exit condition |
|---|---|---|---|
| 0 · Project documentation | Preparation | None | Architecture, roadmap, C++23 decision and project instructions agree |
| 1 · Language reference | 0 · Semantics | 0 | Grammar and pass/fail examples specify observable behavior and expected diagnostics |
| 2 · Compiler foundation | 1 · Checker | 1 | CMake and Ninja build a C++23 driver without LLVM. CTest validates source locations and structured diagnostics |
| 3 · Lexing and parsing | 1 | 2 | Valid examples parse deterministically. Independent syntax errors retain their ranges |
| 4 · Modules | 1 | 3 | Implemented in #9. Load a package, resolve declarations, imports and visibility, and print declared interfaces and dependencies |
| 5 · Type checking | 1 | 4 | Implemented in #12. Check the decoder, matches, numeric loop and constants. Reject type and result errors. Account for all deferred lookups |
| 6 · Generic constraints | 1 | 5 | Implemented in #16 and #17. Verify constrained bodies and enumerate concrete instances without generating code |
| 7 · Control flow | 1 | 5 | Implemented in #14. Print deterministic per-function graphs with moves, branches, exits and source spans |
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

## Evidence by milestone

Keep the existing slice dependencies. A check below governs the claim in its row. A failed experiment leaves that claim open, even when the underlying slice has shipped. Record results with the [backlog evidence rules](backlog.md#evidence-rules).

| When | What to demonstrate | Evidence to publish |
|---|---|---|
| 4 baseline, 5–8 | Every active semantic rule accepts and rejects the right programs. Deferred checks stay visible | [Phase coverage](backlog.md#semantic-checks), clean timings, per-function work where available and a reproducible edit history |
| 8 and 14 | Developers can predict moves, repair errors and reuse buffers without unnecessary copying | [Ownership exercises](backlog.md#ownership-usability), conservative rejection counts and observed repairs |
| 9–12 | A host can replace one decoder and preserve its behavior and resource guarantees | [Native tests](backlog.md#native-execution-and-libraries) for malformed input, cleanup, allocation, view identity and temporary copies |
| 13–15 | An edit gives the same answer as a clean check. Specialization and linking costs are visible | [Edit matrix](backlog.md#incremental-checking), cache use, binary size and separate check and executable timings |
| 14, then before external dependencies | A fresh checkout builds and tests locally with predictable dependencies | [Package tests](backlog.md#packages-and-tools) for local packages first, then tampering, frozen offline builds and isolation before supporting remote packages or generators |
| 15 | Comparable native performance and portability on both x86-64 targets | [Matched measurements](backlog.md#native-execution-and-libraries) for the decoder, numeric loops and Motorwatch, including regressions and host overhead |
| 16 and later | Additional borrowing rules, concurrency or bindings solve a measured problem | [Expansion trials](backlog.md#expansion-trials) with a baseline, benefit, safety checks and a decision to adopt, revise or stop |
| Before stability | Compatibility, releases, maintenance and security response can survive a handover | [Release checks](backlog.md#release-and-maintenance) and a recorded rehearsal |

## Migration priorities

The [35 individual gaps](backlog.md#migration-gap-register) share tests. The ten opportunities in the six-language report have different scopes. Use a single host integration to test migration cost before widening the platform list.

| Report opportunity | Nex decision | Backlog evidence |
|---|---|---|
| 1. Isolated dependency installation | Start with declarative local packages. Prove isolation before enabling generators | PKG1–3 |
| 2. Fast native iteration | Baseline now. Measure warm checking and edit-to-executable separately | INC1–4 |
| 3. Simple backend language with typed failures | Test everyday code first. Require concurrency and service evidence before claiming backend readiness | SEM1–3, UX1–3, EXP2 |
| 4. In-process native bridges | Prove the C boundary, then evaluate C++ and Rust clients | NAT2, EXP3 |
| 5. Automated C translation | Limit the claim to incremental replacement and differential testing. Automatic translation remains outside scope | NAT2 |
| 6. Protect unchanged C | Document caller obligations and retained risks. Existing C still needs its own hardening | NAT2, PKG3 |
| 7. TypeScript-compatible tooling | Test a native utility on a real repository. Full TypeScript semantics and a web framework remain outside scope | EXP4 |
| 8. Compiler feedback for agents | Report completed checks and verify repairs against behavioral tests | TOOL1 |
| 9. Dynamic runtime and JIT | Evaluate a Python bulk binding. Leave interpreter and JIT design to the host | EXP4 |
| 10. C/C++ package integration | Export a tested host build target. Universal C/C++ package resolution remains outside scope | NAT2, PKG1 |

## Feature placement

The [C# and C++ catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) tracks options, alternatives and cost checks. Keep experimental targets separate from required correctness tests.

- **1–5.** Specify the call syntax, file modules, test blocks, default read access with `edit` marked at call sites, contextual inference, constant bindings, typed errors and explicit discard. Keep source locations.
- **6–11.** Check interface constraints and implicit transfers, preserve evaluation order, construct fresh results into destination storage, and test the hosted error adapter alongside the C demonstration.
- **12–15.** Validate resource helpers, bounded containers, allocator failures, borrowed UTF-8, numeric conversion, compile-time evaluation, standalone files and expectation diagnostics. Benchmark direct construction, borrowed views and the cost of checks.
- **16 and beyond.** Evaluate closures and lazy pipelines, borrowed dynamic calls, enhanced allocator lifetimes, SIMD, reflection, contracts and concurrency independently. Keep the compiler baseline at C++23.

## Safety proofs, checked guarantees and `nex explain`

**Slice 5 stays on its current plan.** Use its existing expression types, conversions and resolved names when building control flow in slice 7. These prototypes add no syntax, diagnostics, instrumentation or exit criteria to slice 5. The [implementation plan](plans/safety-and-effects.md) gives the algorithms, limits and tests.

| Prototype | When | First demonstration |
|---|---|---|
| Automatic safety proofs | 7–8 track branch facts and invalidate them on mutation. 9–11 use them in lowering and compare with native code | The two guards in [`payload`](../tests/conformance/pass/payload_decoder.nex) justify all three accesses. Remove a guard and the corresponding runtime protection stays |
| Checked `@no_alloc` and `@no_trap` | 9–11 collect possible effects. 12 check declarations across calls and cleanup. 13 cover concrete generic instances | Accept the guarded decoder. Reject a hidden allocation during cleanup or a reachable overflow. An unknown callee cannot satisfy a guarantee |
| `nex explain` | 14 expose the same analysis in text and versioned JSON. 15 compare clean and cached reports on both targets | Show the guard behind each eliminated check, the reason for each retained check and the call path behind a possible effect |

Keep slices 13 and 14 independent. A report can mark an unresolved generic instance as unknown until specialization is available. These milestones track evidence for each feature separately from the existing slice exit conditions.
