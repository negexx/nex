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
- C++ coding standard: all compiler and tool C++ follows [cpp-style](../docs/contracts/cpp-style.md) and [ADR 0008](../docs/decisions/0008-cpp-coding-standard.md). Every C++ step passes strict warnings as errors, `clang-format` and `clang-tidy` before it is done.
- Conformance corpus: 106 programs under `tests/conformance/` (`pass/`, `fail/`, `coverage.txt`), checked only by `corpus_lint`; no Nex compiler has checked any of them. Format: [conformance-corpus](../docs/contracts/conformance-corpus.md). Codes: [diagnostic-codes](../docs/contracts/diagnostic-codes.md). Review notes: [corpus prediction](../docs/reviews/slice-1-corpus-prediction.md).
- Local toolchain verified 12 December 2026 (LLVM 23.1.7 C++ API, MSVC 19.51, `clang-cl`, vcpkg): see [verified local toolchain](../docs/architecture.md#verified-local-toolchain). Use the dynamic release CRT whenever linking LLVM.
- Planned driver: `nex check|build|run|test|fmt|bench`. Roadmap stages 0 to 6 are in `Nex.md`, with no release dates.
- Companion docs referenced by `Nex.md`: `Systems Language Feature Cost Analysis.md` and `Language Design Review.md`. They are not in this folder yet.
- Edits to `Nex.md` keep its labels: "Core" is a commitment, "prototype" is a hypothesis, "later" is out of scope for the first implementation.

See the [language reference](../docs/language/reference.md), [feature status](../docs/language/features.md) and [ADR 0003](../docs/decisions/0003-language-surface.md).

## Commands

The repository has no compiler yet. The only code is the corpus checker `corpus_lint` under `tests/conformance/tools/`; its strict build, test and run commands are in [the conformance README](../tests/conformance/README.md), and it must pass on the corpus before a corpus change is done. Once slice 2 adds the root CMake project, use these planned commands in a configured C++23 developer shell.

```sh
cmake -S . -B build/check -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNEX_ENABLE_LLVM=OFF
cmake --build build/check
ctest --test-dir build/check --output-on-failure --no-tests=error
```

See the architecture for the separate native configuration in slice 10. CTest tests the compiler. The planned `nex test` command tests Nex packages.

## Model routing

Source: the ultraflow plugin's config/models.json.

| Role | Model | Effort |
|---|---|---|
| orchestrator | this session | high |
| implementer | claude-haiku-5-5 | xhigh |
| reviewer | claude-sonnet-5-5 | high |
| planner | claude-opus-5-5 | medium |
| researcher | opencode: commandcode/deepseek/deepseek-v4.1-flash | max |
| explorer | opencode: commandcode/deepseek/deepseek-v4.1-flash | max |
| branch-reviewer | codex: gpt-6.2-sol | high |

## Issue tracker

Tracker: local. GitHub Issues through gh when this is a GitHub repo, docs/backlog.md otherwise.

## Rules

- Destructive shell commands are blocked by the guard hook; ask the user to run them.
- Never commit or print .env files or secrets.
- Every behaviour change gets a test first where the code allows it.
- Record architecture decisions as ADRs in docs/decisions/. Keep the current architecture in docs/architecture.md and each stable interface in docs/contracts/.
- Only ADRs in docs/decisions/ with status accepted bind the project. The [feature catalogue](../docs/language/features.md) distinguishes core decisions from proposed experiments.
- Keep this file under 200 lines.
