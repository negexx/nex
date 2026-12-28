# Project memory

Workflow: ultraflow. Choose a mode before any change:
- fast: docs, typos, config, small isolated bug with an obvious cause
- standard: features, multi-file changes, ordinary refactors
- critical: auth, security, concurrency, unsafe code, payments, architecture, migrations

## Project

Nex is a proposed native systems language: ahead-of-time compiled, declared access modes and implicit ownership transfers, no mandatory runtime or GC. Source of truth: `Nex.md` (design overview, Draft 0.2), a design proposal. Of the planned `nex check|build|run|test|fmt|bench` only `check` and `build` work. `build` needs a `nex` with the native backend, targets Windows x86-64 and compiles only a subset: no `Buffer`, `String`, floating point, generics or test built-ins yet. There is no benchmark result, so don't claim one.

- The language must answer at a glance: who owns the data, what can change, what work a call might perform.
- Long-term, production-grade, high-performance intent. Schedule is not a constraint, so prefer verified, pinned and reproducible foundations over shortcuts.
- First prototype goal: a safe zero-copy record decoder, callable from C.
- Keep the frontend independent of LLVM. Only the native backend uses LLVM's C++ API. The pinned LLVM package uses the static release CRT, so the native build tree does too ([ADR 0027](../docs/decisions/0027-native-toolchain.md)). First target is Windows x86-64, then Linux x86-64.
- Edits to `Nex.md` keep its labels: "Core" is a commitment, "prototype" is a hypothesis, "later" is out of scope for the first implementation.
- Only ADRs in `docs/decisions/` with status accepted bind the project.

See [architecture](../docs/architecture.md), [roadmap](../docs/roadmap.md), [language reference](../docs/language/reference.md), [feature status](../docs/language/features.md), [conformance corpus](../docs/contracts/conformance-corpus.md) and [diagnostic codes](../docs/contracts/diagnostic-codes.md).

## Commands

Windows x86-64 only for now. `clang-cl-*` and `msvc-*` presets need a `vcvars64.bat` shell, `VCPKG_ROOT` set, and the pinned LLVM 23.1.7 tools first on `PATH` (`format-check` and `tidy` stop on any other version).

```sh
cmake --preset clang-cl-release
cmake --build --preset clang-cl-release -j 6
ctest --preset clang-cl-release -j 6 -LE slow    # inner loop
ctest --preset clang-cl-release -j 6             # everything
cmake --build --preset clang-cl-release -j 6 --target format-check
cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0
```

- Use the Release presets: a Debug preset takes far longer. Ask before Debug, GCC or a run across every preset (about an hour).
- Builds, tidy and tests use at most half the CPU, counting every session and subagent together: 6 jobs on this 12-thread machine. The presets and Ninja default to more, so always pass `-j`.
- `ctest -R nex_corpus` runs the corpus alone. A narrower `nex_corpus_*` filter fails `nex_corpus_executed` on purpose.
- Without vcpkg, `-DNEX_BUILD_TESTS=OFF` builds the libraries and driver only. The native backend has its own preset, `clang-cl-native` (`NEX_ENABLE_LLVM=ON`, pinned LLVM from the `LLVMConfig.cmake` folder in `NEX_LLVM_DIR`, or beside `clang-cl`).

## Testing and scope

- Run the tests for what you changed, once, and the full suite once at the end. Don't benchmark or re-run passing tests unless asked. For a risky change or a hard-to-reproduce bug, check as much as you need.
- Every behaviour change gets a test first where the code allows it.
- Do what was asked. List other work worth doing at the end and leave it alone.

## Rules

- C++ follows [cpp-style](../docs/contracts/cpp-style.md): strict warnings as errors and `clang-format` pass before a step is done. `clang-tidy` runs once, at the end of a change, because it takes minutes.
- Record architecture decisions as ADRs in `docs/decisions/`. Keep the current architecture in `docs/architecture.md` and each stable interface in `docs/contracts/`.
- Never commit or print `.env` files or secrets.
- Destructive shell commands are blocked by the guard hook; ask the user to run them.

## Issue tracker

Local: GitHub Issues through `gh` when this is a GitHub repo, `docs/backlog.md` otherwise.
