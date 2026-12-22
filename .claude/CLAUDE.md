# Project memory

Workflow: ultraflow. Choose a mode before any change:
- fast: docs, typos, config, small isolated bug with an obvious cause
- standard: features, multi-file changes, ordinary refactors
- critical: auth, security, concurrency, unsafe code, payments, architecture, migrations

## Project

Nex is a proposed native systems language: ahead-of-time compiled, declared access modes and implicit ownership transfers, no mandatory runtime or GC. Source of truth: `Nex.md` (design overview, Draft 0.2). It is a design proposal only. There is no working compiler and no benchmark result; don't claim otherwise.

- Core questions the language must answer at a glance: who owns the data, what can change, what work a call might perform.
- Project intent: a long-term, production-grade, high-performance language. Schedule is not a constraint, so prefer verified, pinned and reproducible foundations over shortcuts.
- First prototype goal: a safe zero-copy record decoder, callable from C.
- Planned compiler: C++23 with CMake, Ninja and CTest. Keep the frontend independent of LLVM. Only the native backend uses LLVM's C++ API. First target is Windows x86-64, then Linux x86-64.
- See [architecture](../docs/architecture.md), [roadmap](../docs/roadmap.md) and [compiler decision](../docs/decisions/0002-cpp23-compiler.md).
- C++ coding standard: all compiler and tool C++ follows [cpp-style](../docs/contracts/cpp-style.md) and [ADR 0008](../docs/decisions/0008-cpp-coding-standard.md). Every C++ step passes strict warnings as errors and `clang-format` before it is done. `clang-tidy` runs once, at the end of a change (the final task of a plan), never in every step.
- Conformance corpus: 121 cases in 136 `.nex` files under `tests/conformance/` (`pass/`, `fail/`, `coverage.txt`). `corpus_lint` checks its layout, headers and coverage. `corpus_parse_test` parses every file. The 121 `nex_corpus_*` case tests run `nex check --json` on each case as a package (each revision on its own) and require, for an expected syntax, name, type, result, generic or constant code (NX0101 to NX0103, NX0301 to NX0306 and groups 04, 05, 06 and 07, except the limit NX0605), exactly one diagnostic with that code, severity `error`, in the named file on the named line, and a clean document everywhere else. There is no ownership checker, so a case that expects an ownership code is only shown to be clean of syntax, name, type, result, constraint and constant errors. Four gate tests (`nex_corpus_count`, `nex_corpus_registered`, `nex_corpus_setup`, `nex_corpus_executed`) check that every case is registered and ran, and the `nex_runner_*` and `nex_gate_*` tests are their negative controls. A filtered `nex_corpus_*` run (`ctest -R nex_corpus_pass_min_generic`) fails `nex_corpus_executed` by design; `ctest -R nex_corpus` runs the corpus alone. A path-only expectation for NX0306 does not exist yet (open decision E1 in [the corpus contract](../docs/contracts/conformance-corpus.md#known-gaps)). Format: [conformance-corpus](../docs/contracts/conformance-corpus.md). Codes: [diagnostic-codes](../docs/contracts/diagnostic-codes.md). Review notes: [corpus prediction](../docs/reviews/slice-1-corpus-prediction.md).
- Local toolchain verified 12 December 2026 (LLVM 23.1.7 C++ API, MSVC 19.51, `clang-cl`, vcpkg): see [verified local toolchain](../docs/architecture.md#verified-local-toolchain). Use the dynamic release CRT whenever linking LLVM.
- Planned driver: `nex check|build|run|test|fmt|bench`; only `nex check` exists. Roadmap stages 0 to 6 are in `Nex.md`, with no release dates.
- Companion docs referenced by `Nex.md`: `Systems Language Feature Cost Analysis.md` and `Language Design Review.md`. They are not in this folder yet.
- Edits to `Nex.md` keep its labels: "Core" is a commitment, "prototype" is a hypothesis, "later" is out of scope for the first implementation.

See the [language reference](../docs/language/reference.md), [feature status](../docs/language/features.md) and [ADR 0003](../docs/decisions/0003-language-surface.md).

## Commands

The root CMake project builds `nex_support` (source map, diagnostics, text and JSON rendering), `nex_frontend` (the lexer, the syntax tree and the parser), `nex_names` (the manifest and name resolution), `nex_analysis` (type checking, generic constraints and instances, required constants, result handling and control-flow graphs) and the `nex` driver, which so far runs only `nex check [--json] [--max-errors=<n>] [--emit=interface|deps|cfg|instances] <path>`. `<path>` is a file or a [package](../docs/contracts/package-manifest.md) directory. It reads and parses (NX0001 to NX0003, NX0101 to NX0104, NX0306), then resolves names (NX0301 to NX0305), then checks types, results, constraints, conformances, generic bodies and required constants (NX0401 to NX0408, NX0501 to NX0504, NX0601 to NX0605, NX0701 to NX0703). It keeps 1,000 diagnostics unless `--max-errors` says otherwise, then an NX0105 note. `--emit` prints only when there is no error and cannot be used with `--json`; the `cfg` and `instances` texts are for people and not a stable format. There is no ownership checker yet. NX0605 (more than 10,000 generic instances) is a limit of the compiler and shows only when no other error does. The conformance corpus is checked by `corpus_lint`, which CTest builds and runs as `corpus_lint_test` and `corpus_lint_corpus` (its hand build is in [the conformance README](../tests/conformance/README.md)), and by `corpus_parse_test` and the `nex_corpus_*` tests.

Requirements, all on Windows x86-64 for now (the presets have a Windows condition): CMake 3.28 or newer, Ninja, a vcpkg checkout with `VCPKG_ROOT` set to it, and a shell where the MSVC environment is set up (`vcvars64.bat`) for `clang-cl-*` and `msvc-*`. Presets: `clang-cl-debug` (the default), `clang-cl-release`, `msvc-debug`, `msvc-release`, `gcc-debug`, `gcc-release` (MinGW g++). Use the pinned LLVM 23.1.7 tools first on `PATH`; `format-check` and `tidy` stop with a message on any other `clang-format` or `clang-tidy` version.

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug
ctest --preset clang-cl-debug            # 8 parallel jobs
ctest --preset quick-clang-cl-debug      # same, without the `slow` label (inner loop)
cmake --build --preset clang-cl-debug --target format-check
cmake --build --preset clang-cl-debug --target tidy
```

`tidy` needs a `clang-cl-*` or `msvc-*` preset (it reads that compile database) and takes minutes on `msvc-*`. It has one target per file, so the build tool runs the files side by side; add `-- -k 0` after the target to see the findings of every file instead of stopping at the first failing one. A configure installs the test libraries through vcpkg (GoogleTest, nlohmann-json, json-schema-validator; versions pinned in `vcpkg.json`). Without vcpkg, `cmake -S . -B build/lib -G Ninja -DNEX_BUILD_TESTS=OFF` builds only the libraries (`nex_support`, `nex_frontend`, `nex_names` and `nex_analysis`) and the driver. The `native` vcpkg feature (zlib, zstd, libxml2) is for slice 10 and is not used by any target yet. `NEX_ENABLE_LLVM=ON` stops at configure until slice 10; see the architecture for that configuration. CTest tests the compiler. The planned `nex test` command tests Nex packages.

## Model routing

Set by the project owner on 17 December 2026; where it differs from the ultraflow plugin's config/models.json, this table wins.

| Role | Model | Effort |
|---|---|---|
| orchestrator | this session | high |
| implementer | claude-sonnet-5-5 | high |
| reviewer | claude-sonnet-5-5 | high |
| planner | claude-opus-5-5 | medium |
| researcher | claude-haiku-5-5 | xhigh |
| explorer | claude-haiku-5-5 | xhigh |
| branch-reviewer | claude-opus-5-5 | medium |

## Issue tracker

Tracker: local. GitHub Issues through gh when this is a GitHub repo, docs/backlog.md otherwise.

## Rules

- Destructive shell commands are blocked by the guard hook; ask the user to run them.
- Never commit or print .env files or secrets.
- Every behaviour change gets a test first where the code allows it.
- Record architecture decisions as ADRs in docs/decisions/. Keep the current architecture in docs/architecture.md and each stable interface in docs/contracts/.
- Only ADRs in docs/decisions/ with status accepted bind the project. The [feature catalogue](../docs/language/features.md) distinguishes core decisions from proposed experiments.
- Keep this file under 200 lines.
