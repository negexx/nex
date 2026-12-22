# Nex master plan (project-level spec)

The project plan was approved 12 December 2026. Slice 0 is done. The [Draft 0.2 overview](../../Nex.md), [Basic concepts](../language/reference.md) and [ADR 0003](../decisions/0003-language-surface.md) incorporate the 13 December design revision. Slice 1 has begun. The [feature catalogue](../language/features.md) distinguishes initial requirements from later options.

Build the [Nex compiler](../../Nex.md) in **C++23**. Use LLVM's native C++ API to produce libraries and executables from checked Nex programs. [ADR 0002](../decisions/0002-cpp23-compiler.md) records the implementation choice. The [architecture](../architecture.md) defines target boundaries and the [roadmap](../roadmap.md) maps milestones to these slices.

Why: `Nex.md` is a design proposal with no code. The stated first demonstration is a native library that processes existing buffers without copying, explains an invalid borrow, and returns a useful error to a C caller. The project needs an ordered path from the document to that demonstration and beyond. It is a long-term, production-grade effort. Schedule is not a constraint, so correctness, verified and pinned foundations and reproducibility take priority over speed of delivery.

## Non-goals

- No claim of speed or safety results before they are measured (`Nex.md`, Project status).
- No second native backend, self-hosting, custom linker, public package registry, GPU, browser runtime, application framework or hard real-time guarantees.
- Nex language features for concurrency, arenas, shared ownership, shared generic code and general compile-time execution remain deferred, as does `nex lsp`. The C++ compiler can use phase-local arenas internally.

## Constraints

- Language semantics come from `Nex.md`. Where it is silent or ambiguous (for example the full grammar or the limits of origin inference), the slice that needs the answer records it as an ADR in `docs/decisions/` and updates the language reference.
- Build the C++23 compiler with CMake and Ninja. Run compiler tests through CTest. Only `nex_llvm` may depend directly on LLVM. The check-only configuration requires no LLVM development package. First target Windows x86-64 (Microsoft ABI), second Linux x86-64 (System V ABI).
- Toolchain baseline, verified 12 December 2026 with a throwaway probe (LLVM 23.1.7 development package, MSVC 19.51, `clang-cl` 23.1.7, vcpkg-provided zlib, zstd and libxml2): see [verified local toolchain](../architecture.md#verified-local-toolchain). Pin versions in a vcpkg manifest and CMake presets. Keep machine-specific paths out of tracked files.
- Docs locations: `docs/architecture.md` (current architecture), `docs/roadmap.md`, `docs/contracts/` (stable interfaces), `docs/decisions/` (ADRs), `docs/specs/` (specs). No `ARCHITECTURE.md` or `ROADMAP.md` at the project root.
- Every behaviour change gets a test first where the code allows it. Negative tests assert diagnostic code and location.
- Acceptance targets in `Nex.md` (allocation counts, 5% loop target, warm `nex check` under 1 s p95 on a 10,000-line fixture) are investigation triggers, measured in slice 15, not promises.
- Not yet a git repo before this session. Repo created with `git init -b main` on 2026-12-12. Each slice works on branch `ultraflow/<slug>`.

## Approach

The order follows the roadmap stages in `Nex.md` and its dependency note: define semantics, then check, then generate, then grow the library, then tool, then measure.

1. Pin the semantics with a conformance corpus before any compiler code, so the parser and checker have an executable target.
2. Organize the compiler as CMake targets. Keep source and diagnostics in `nex_support`, syntax and names in `nex_frontend`, type and ownership checks in `nex_analysis`, and the typed intermediate representation in `nex_ir`. Use a thin `nex` driver. Add targets only as their slices arrive.
3. Get `nex check` correct on the decoder and the rejection cases before generating any native code.
4. Add one LLVM target, C exports and a C test host to reach the first credible demonstration.
5. Build the library layers, tooling and incremental caching, then measure.

Rejected alternatives:
- Start with the full checker in one slice: too large, pulls the whole design into one step and hides the grammar decisions.
- Start with native code generation on a trivial language: delays the main risk (returned-view borrowing) and the thing the design is meant to prove.
- Emitting textual LLVM IR as the primary integration would add serialization and tool invocation. Use the C++ API in-process and keep text output for inspection.

## Risks

| Risk | Mitigation |
|---|---|
| Grammar and some semantics are under-specified in the draft | Slice 1 writes the reference and grammar and records ADRs. Slices stop on an unanswered semantic question and ask |
| Returned-view origin rules reject too much valid code (the largest technical risk) | Slice 8 keeps the conservative whole-owner rule, counts rejected programs in the corpus, and logs workaround frequency before any lifetime syntax is considered |
| Ownership checker scope creep | Slice 7 produces an inspectable control-flow form first. Slice 8 only adds the rules listed in `Nex.md`'s "first safe subset" |
| C++ views or pointers outlive their owners | Own immutable source snapshots, use typed indices across storage growth and test stale revisions. Run memory diagnostics on supported builds |
| LLVM headers, libraries or Windows runtime settings disagree | A throwaway probe passed on 12 December 2026 with `clang-cl` and MSVC. Slice 10 reproduces it in the repository against a pinned LLVM development package, emits an object and links an independent C host. Keep a separate LLVM-free build |
| Cached build disagrees with clean build | Slice 14 includes edit-sequence tests comparing cached and clean results |
| Docs drift from code | `docs/architecture.md` is updated by every slice that changes a stage boundary. The conformance corpus is run by the test suite |
| Windows-only assumptions leak into the compiler | Slice 15 adds Linux x86-64 specifically to expose them |

## Slices

Each slice is one tracker issue with its blockers. Each gets its own brainstorm, plan and execute cycle. The list is in dependency order. "Done" means every criterion is checkable by a test or command.

### 0. Project docs (architecture and roadmap)
Blocked by: none.
- [x] `docs/architecture.md` describes the compiler stages, CMake targets, data passed between stages and build modes.
- [x] `docs/roadmap.md` lists the slices with stage mapping, exit conditions and dependencies, with no release dates.
- [x] `.claude/CLAUDE.md` points to both files.
- [x] The architecture and roadmap live under `docs/` only.

### 1. Language reference and conformance corpus (Stage 0)
Blocked by: 0.
- [x] [Basic concepts](../language/reference.md#basic-concepts) covers all 18 index rows.
- [x] `docs/language/reference.md` covers the core syntax, ownership forms, views, errors and traps from `Nex.md`, with a formal grammar.
- [x] `tests/conformance/` holds `pass/` and `fail/` programs. Each `fail/` file declares the expected diagnostic code and line.
- [x] Every program example in `Nex.md` appears in the corpus. Every row of the "Correctness before speed" table has at least one program.
- [x] A reviewer can predict compile or reject for each program from the reference alone (checked by review, recorded in the slice's review notes).
- [x] Ambiguities found are recorded as ADRs.

### 2. C++23 build, source map and diagnostics
Blocked by: 1.
- [x] A root `CMakeLists.txt` builds `nex_support` and the `nex` driver with `cxx_std_23` and compiler extensions disabled. The [checker build](../architecture.md#checker-build) succeeds with `NEX_ENABLE_LLVM=OFF` on a machine without LLVM.
- [x] The chosen standard library compiles the required `std::expected`, `std::variant`, `std::span` and `std::pmr` operations. Test invalid or stale source IDs and storage growth.
- [x] Spans and a source map handle multiple files and UTF-8 input.
- [x] Diagnostics carry a code, primary range, related locations and help text, rendered as text and as JSON with a schema version.
- [x] `nex check --json` runs on a file and emits a valid, schema-versioned document (initially empty or with I/O errors).
- [x] CTest discovers and passes compiler unit tests. Verify the documented configure, build and test commands on a clean checkout and update the project instructions.
- [x] CMake applies the strict warning set and warnings-as-errors from [the C++ standard](../contracts/cpp-style.md) to every target in every configuration through one interface target, and provides format-check (`.clang-format`) and clang-tidy targets that pass.
- [x] A vcpkg manifest and CMake presets reproduce the verified toolchain without machine-specific paths in tracked files. The default manifest holds test libraries only. A separate native feature holds zlib, zstd and libxml2 for LLVM, so the LLVM-free configuration never needs them.

### 3. Lexer and parser
Blocked by: 2.
- [x] Distinguish member access `.`, ranges `..`, contextual variants, `?`, `_ =`, `const`, `throws`, implicit receivers and named `test` blocks. Check digit separators, binary literals and multiline declaration boundaries.
- [x] Implement a handwritten lexer, recursive descent for declarations and statements, and Pratt parsing for expressions (built as precedence climbing with an operator stack, the same tree: [ADR 0010](../decisions/0010-syntax-tree-and-recovery.md)). Test precedence, associativity and recovery.
- [x] Every `pass/` and `fail/` conformance program lexes and parses, except programs whose expected failure is a syntax error, which fail with the expected code and line.
- [x] Syntax errors recover and report more than one error per file where independent. The known limits are in ADR 0010, topic 8.
- [x] Source ranges are retained on every node.
- [x] All C++ in this slice follows [the C++ standard](../contracts/cpp-style.md): modern C++23 idioms, the strict warning set as errors, `.clang-format` clean and `.clang-tidy` clean. The reviewer checks the idiom checklist.
- [x] `nex check` reports syntax diagnostics. A second parse of the same input gives identical output.

### 4. Names and modules
Blocked by: 3.
- [x] Resolve file modules, selective and aliased imports, `pub` declarations and re-exports. Test collisions, cycles, implicit field lookup, `self` shadowing and dot lookup on types, values and modules (`File.open`, `file.close`, `records.payload`). Tests: `NamesImports.*`, `NamesCollect.*`, `NamesCycles.*`, `NamesSignatures.*` (member collisions across files and impls), `NamesBodies.BareFieldParameterAndExplicitSelf`, `NamesBodies.NestedLocalHidesTheFieldAndTheParameterButNotSelfCount`, `NamesBodies.TypeMembers` (`File.open`), `NamesBodies.ModuleMemberResolvesAndPrivateIsNx0302` (`records.version`), `NamesDeclaredTypes.FileCloseAfterOpenWithQuestionMark` (`file.close`), `nex_corpus_pass_multi_module_decoder` (`records.payload`; it proves only a clean run, not that the use resolved: that is shown by `NamesBodies.ModuleMemberResolvesAndPrivateIsNx0302` for `records.version`). Lookups that need a type are deferred (ADR 0011 decision 9), not resolved.
- [x] Unresolved names, duplicate declarations and private-item use produce diagnostics with codes and locations. Tests: `NamesBodies.UnresolvedNameIsNx0301`, `NamesCollect.SecondFunctionOfOneNameIsNx0303`, `NamesImports.PrivateDeclarationIsNx0302`, `PackageCommand.PrivateFunctionAcrossFilesIsNx0302`, the unit tests carry this box: they check the code and the line of each. Of the 69 `fail/` cases of the corpus, 14 expect a syntax or name code that `nex check` gives (NX0101: 3, NX0102: 3, NX0103: 1, NX0301: 2, NX0302: 2, NX0303: 2, NX0304: 1), and `nex_corpus_*` checks the code, severity, file and line of each; no case expects NX0305 or NX0306 (`NamesImports.PackageModuleStdMakesStdImportsNx0305` and `PackageCommand.FileNameThatIsNotAModulePathIsNx0306` cover them).
- [x] A module interface (public items with explicit parameter and return types) and a dependency graph can be printed. Tests: `NamesRender.*`, `PackageCommand.EmitInterfaceAndDepsPrintToStandardOutput`, `nex_emit_*` (golden output of two corpus programs). The interface prints what is written, as text for people and not a stable format; it does not check that the types are explicit (slice 5) and does not print attributes.
- [x] A minimal `nex.toml` identifies the package and its source files. Tests: `Manifest.*`, `PackageCommand.ManifestNamesTheSourceRoot`, `PackageCommand.BadManifestIsNx0003AtItsLineAndNothingIsParsed`, `PackageCommand.ManifestThatIsNotAFileIsNx0003AtItsPath`. The `name` is required and checked and nothing uses it yet, and the source root is the one setting (dependencies and `nex.lock` are slice 14).

### 5. Type checking
Blocked by: 4.
- [ ] Local inference, nominal struct types (`UserId` and `OrderId` not interchangeable), enums, `match` exhaustiveness, `Option`, `Result` and `?` check per `Nex.md`.
- [ ] Explicit integer widths and conversions, trap-on-overflow arithmetic typing, `View<T>`, `[T; n]`, bounds-checked indexing and `get` type-check.
- [ ] Require public parameter types and non-void result types. Omission means `void`. Validate `let`, `var`, required `const` evaluation and contextual array and enum literals.
- [ ] `throws(IoError)` without a payload produces `Result<void, IoError>`. Test value returns, void fall-through, `throw`, raw results, explicit error conversion and propagation. Require handling or intentional `_ = expr`.
- [ ] The `payload`, `display_code` and `add` programs type-check. Mismatches and non-exhaustive matches in `fail/` produce the expected codes.

### 6. Generics with constraints
Blocked by: 5.
- [x] Generic bodies are checked against declared constraints (`Ordered + Copy`). Confirm mode and error compatibility for declared interfaces. Reject accidental conformance.
- [x] `min<T: Ordered + Copy>` checks. A type without ordering is rejected at the call with a diagnostic. Float ordering requires an explicit policy.
- [x] Reachable instances are enumerated and listed. Code generation is not part of this slice.

### 7. Control-flow form
Blocked by: 5.
- [ ] Each function lowers to an explicit control-flow graph with branches, left-to-right initialization, implicit transfers, short-circuiting and early returns.
- [ ] The graph can be printed (`nex check --emit=cfg` or similar) and is deterministic.
- [ ] Source locations survive into every node.

### 8. Ownership and borrow checking
Blocked by: 7 (and 6 for generic bodies).
- [ ] Check default `read`, exclusive `edit` and consuming `take` on parameters and receivers. Reject use after implicit move, including after `file.close()` on either outcome. Test branch merges, temporary lifetimes and reinitialization.
- [ ] Returned-view origins are inferred for one eligible input, declared with `from input` otherwise, and checked on every return path, including through `Result` and `Option`, matching and subviews.
- [ ] Origins are exported in the module interface and checked across modules without reading implementations.
- [ ] Whole-owner conflicts are reported with `NX0201`-style diagnostics showing where the view starts, the conflicting access and the last use.
- [ ] Every ownership row in the "Correctness before speed" table has a conformance program that passes or fails as listed.
- [ ] A counter reports how many corpus programs were rejected only by the conservative rule.

### 9. Cleanup, lowering and reference interpreter
Blocked by: 8.
- [ ] Compare direct return construction and named-local relocation. Test partially evaluated argument lists, deliberate discard and failing close for exactly-once cleanup.
- [ ] Cleanup runs in reverse initialization order on normal exit, early return and propagated errors, exactly once, with moved values cancelled.
- [ ] Checked operations and traps are lowered. A typed Nex IR can be printed (`--emit=ir`).
- [ ] A small interpreter runs the IR so optimized output can later be compared against it.
- [ ] The decoder returns the expected result for every input in the `Nex.md` table, and for every one-byte length, in the interpreter.

### 10. Native backend for Windows x86-64 (Stage 2, part 1)
Blocked by: 9.
- [ ] Configure the [native build](../architecture.md#native-build) with `NEX_ENABLE_LLVM=ON`. Reproduce the 12 December 2026 probe inside the repository. Pin the verified LLVM release (23.1.7 was probed) and document discovery of its CMake package, SDK and linker, including the zlib, zstd and DIA SDK handling in the [verified toolchain](../architecture.md#verified-local-toolchain). Decide whether to add an assertion-enabled LLVM build for Debug. Confirm that the checker build still works without LLVM.
- [ ] Use the LLVM C++ API to generate a checked addition, verify its IR, emit an x86-64 COFF object and link it to a C test host. Exercise success and overflow in separate processes.
- [ ] `nex build` emits an object file and links a library and an executable for Windows x86-64.
- [ ] Test hosted `fn main() throws(E)` with success, failed open and failed close. Check statuses 0 and 1, error output and cleanup before reporting.
- [ ] Scalar arithmetic with overflow traps, slices, result layout and traps run natively and agree with the interpreter on the conformance programs.
- [ ] `--emit=ir` and `--emit=asm` work. Debug and release modes both build.

### 11. C exports and decoder demonstration (Stage 2, part 2)
Blocked by: 10.
- [ ] `nex_payload_size` is exported with the C signature and return codes in `Nex.md`, validating null with zero length.
- [ ] A generated C header and a C test host (built with a native C compiler) call the decoder, cover all outcomes, and check sizes, alignment and calling convention.
- [ ] Count allocations on every decoder path. Independently check the returned view address and length against the caller's storage and inspect the generated code for temporary payload copies. The C size wrapper alone cannot establish zero-copy behavior.
- [ ] This is the first credible demonstration. Results are reported as measured, with the environment.

### 12. Core and alloc libraries, resources and buffers (Stage 3)
Blocked by: 11.
- [ ] `core` provides scalar operations, slices, arrays, options, results and formatting into existing storage with no heap dependency.
- [ ] `alloc` provides `Buffer` with an allocator handle, `try_reserve`, `push_reserved`, `try_push` and `try_clone(alloc)`.
- [ ] Test user-defined cleanup, `File.open(path)?`, `file.close()?`, swap, replacement and fixed-capacity overflow. Validate `str` conversion and numeric formatting into bounded storage.
- [ ] Injected allocation failure at each allocation point leaves no leak and no double cleanup. `try_reserve` beyond addressable capacity returns an error before any wrap.
- [ ] `payload` and `inspect` programs from `Nex.md` work against `Buffer`.

### 13. Specialization and bounded constant evaluation
Blocked by: 12.
- [ ] Generic instances are generated for reachable concrete types, cached, and reported with code size.
- [ ] Constant evaluation covers literals, arithmetic, array lengths and a restricted set of pure functions, with step, recursion and memory limits and diagnostics pointing at the expensive expression.
- [ ] Debug and release builds use the same semantics.

### 14. Developer release (Stage 4)
Blocked by: 12.
- [ ] `nex new`, `nex fmt`, `nex test` (including expected compile failures) and `nex build --timings` work. A fresh checkout builds and tests the sample package with documented commands.
- [ ] `nex.toml` and `nex.lock` with local packages. Check standalone file operation and package-root visibility across packages.
- [ ] Run named test blocks with `expect.error(payload([]), .missing_length)` and `expect.equal`. Check failure locations, propagation and omission from production output.
- [ ] Incremental builds cache parse, interface, generic and object results separately. A cached build agrees with a clean build across generated edit sequences.
- [ ] `nex fmt` is deterministic, preserves comments, and a second pass changes nothing.
- [ ] `nex check` p95 on the 10,000-line fixture is measured and published, whatever the result.

### 15. Performance and portability (Stage 5)
Blocked by: 14, 13.
- [ ] Build the C++23 compiler on Linux x86-64 with Clang and a compatible standard library. Run both CTest configurations and verify ELF objects and the System V ABI.
- [ ] The benchmark suite from `Nex.md` exists with published inputs, flags, environment and raw samples. Regressions are shown with each workload.
- [ ] Release and debug execution agree on reference cases under randomized tests.
- [ ] C ABI tests pass on both targets.

### 16. Expansion evaluations (Stage 6)
Blocked by: 15.
- Each of thread transfer, richer view rules, code sharing and bounded metaprogramming gets its own brainstorm and issue. None starts without a measured problem. This slice is a placeholder, not a commitment.

## Dependency summary

0 → 1 → 2 → 3 → 4 → 5 → (6, 7) → 8 → 9 → 10 → 11 → 12 → (13, 14) → 15 → 16.

Slices 6 and 7 can proceed in either order after 5. Slices 13 and 14 can proceed in either order after 12.

## Prototype milestones after type checking

Track [safety proofs, checked guarantees and explanations](../plans/safety-and-effects.md) alongside the slices above. These checks govern the prototype claims. Slice 5 and the dependency graph stay unchanged.

- [ ] **7–11.** Compare guard-based bounds decisions with a fully checked interpreter and native decoder. Exercise missing guards, joins and mutation. Preserve typed errors and reachable traps.
- [ ] **12–13.** Check `@no_alloc` and `@no_trap` independently through calls, implicit cleanup and specialization. Diagnose the source of a possible effect or an unresolved dependency.
- [ ] **14–15.** Compare `nex explain` text and JSON with the checker's decisions. Verify that cached reports agree with clean runs after edits to guards and callees on both targets.

## First work

Slice 0 documents the proposed system. Slice 1 establishes the language reference and conformance corpus. Compiler implementation starts in slice 2.

## Test seams

- `ctest --test-dir build/check --output-on-failure --no-tests=error` for the LLVM-free compiler. Run the same command with `build/native` for LLVM and C integration coverage starting in slice 10.
- A conformance runner that executes every `tests/conformance` program through `nex check` and compares the result with the expected code and line.
- `nex check --json`, `nex build` and the C test host for end-to-end checks.

## Open questions

Deferred to the slice that needs the answer (not blocking this plan):
- Slice 1 completes grammar, statement continuation, origin-clause edge cases and the diagnostic code numbering scheme. Omitted results already mean `void`.
- Slice 10 confirms the pinned LLVM release (23.1.7 was probed), whether to add an assertion-enabled Debug LLVM, and LLD versus the platform linker.
- Slice 12: allocator handle representation.
