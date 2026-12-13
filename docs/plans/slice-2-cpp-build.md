# Plan: slice 2, C++23 build, source map and diagnostics

Mode: standard. Branch `ultraflow/slice-2` (cut from `ultraflow/slice-1`). Tracker: `docs/backlog.md` #3.
Spec: master plan slice 2 plus the decisions below, taken in the 13 December 2026 brainstorm.

Rules for every step: C++ follows `docs/contracts/cpp-style.md` (strict warnings as errors, `clang-format` and `clang-tidy` 23.1.7 clean, idiom checklist). Test first. Report real command output, never a result that was not run. No LLVM, no machine paths in tracked files. Do not edit slice 1 files except the registry (step 3). Tick master-plan boxes only with evidence.

## Decisions

| Topic | Decision |
|---|---|
| Columns | 1-based line and column, column counted in cells (a code point, or one ill-formed byte). Byte offsets are the stored truth and are in the JSON |
| Malformed UTF-8 | `SourceMap` keeps raw bytes and `first_invalid_utf8()` finds the first bad byte. `nex check` reports `NX0101` there. New codes `NX0001` (file cannot be opened or read) and `NX0002` (file too large for 32-bit offsets) |
| IDs | `FileId{index, revision}`. `replace` makes a new immutable snapshot. A lookup with an old revision returns `stale_id`, an unknown index `invalid_id` |
| JSON | Hand-written writer in `nex_support`, `schema_version` 1. Contract `docs/contracts/diagnostics-json.md` plus `diagnostics.schema.json`. Tests parse with nlohmann-json and validate against the schema with a vcpkg validator library |
| Options | Only `NEX_BUILD_TESTS` (default ON) and `NEX_ENABLE_LLVM` (default OFF; ON stops with a message that points at slice 10). No other switch until something uses it |
| vcpkg | Presets use `$env{VCPKG_ROOT}`. Manifest pins `builtin-baseline` and exact versions. Default features: gtest, nlohmann-json, a schema validator. Feature `native`: zlib, zstd, libxml2. `NEX_BUILD_TESTS=OFF` builds without vcpkg |
| Presets | `clang-cl-debug`, `clang-cl-release`, `msvc-debug`, `msvc-release`, `gcc-debug`, `gcc-release`. Build presets share the names. Compiler by name from `PATH`, never a path. Targets `format-check` and `tidy` are built through the preset |
| Errors | Libraries return `std::expected` or diagnostics and do not throw. `main` catches at the process boundary. The Errors row of the contract is unchanged |
| Exit codes | `nex check`: 0 no errors, 1 diagnostics reported, 2 usage error |

## Steps

1. **Skeleton, presets, vcpkg, warnings.** Root `CMakeLists.txt`, `cmake/` interface target `nex_options` (C++23, extensions off, flag sets by compiler id, `/WX` or `-Werror` in every configuration, hardening macros in test builds, `compile_commands.json`), `CMakePresets.json`, `vcpkg.json`, an empty `nex_support` and `nex` driver, and a `std_features_test` for `std::expected`, `variant`, `span` and `pmr`. First spike: does CMake's `cxx_std_23` give MSVC `/std:c++latest`? If so, override to `/std:c++23preview` and assert `__cplusplus == 202302L` in a test.
   Check: `clang-cl-debug`, `msvc-debug`, `gcc-debug` configure, build and pass `ctest --no-tests=error`. A deliberate warning fails the build in Debug and Release. `NEX_ENABLE_LLVM=ON` fails with the slice 10 message and never runs `find_package(LLVM)`.
2. **Format, tidy, corpus_lint.** `format-check` and `tidy` targets. `corpus_lint` and `corpus_lint_test` register in CTest, plus a run on the real corpus and registry, without editing their sources.
   Check: both targets exit 0 on everything the project owns. Both fail on a planted violation.
3. **Registry rows.** Add `NX0001` and `NX0002` to `docs/contracts/diagnostic-codes.md`. Own commit.
   Check: `corpus_lint` still passes on the corpus.
4. **UTF-8 and source map.** `utf8`, `FileId`, `Span`, `SourceMap`, `locate`.
   Tests first: two files; BOM, LF and CRLF; multibyte columns; spans on a line end and at end of file; `invalid_id`; `stale_id` after `replace`; 10,000 added files with earlier text views still valid; offset limit.
5. **Diagnostics and text rendering.** `Diagnostic`, severity, a `DiagnosticCode` type that accepts only a well-formed `NXnnnn`, related locations, help, `render_text`.
   Tests first: golden text with a caret, related locations and help, spans in two files.
6. **JSON contract and writer.** `diagnostics-json.md`, `diagnostics.schema.json`, `render_json`.
   Tests first: output parses and validates against the schema, string escaping, non-ASCII text, an empty document, `schema_version`.
7. **Driver.** `nex check [--json] <file>` over the source map.
   Tests first through CTest on the built binary: valid file (exit 0, empty document), missing file (NX0001, exit 1), invalid UTF-8 (NX0101 at the byte, exit 1), no argument and an unknown option (exit 2). Output validates against the schema.
8. **Docs and verification.** `.claude/CLAUDE.md` commands and layout, `docs/architecture.md` status. On a fresh clone of the branch run configure, build and test for each preset, plus `format-check` and `tidy`, and `vcpkg install` with the `native` feature. Tick master-plan boxes with the output as evidence. Run the final branch review and report.

## Risks

- CMake language mode for MSVC (step 1 spike). Fallback: set `CMAKE_CXX23_STANDARD_COMPILE_OPTION` in the preset.
- vcpkg gtest for MinGW `g++` may not build. If it cannot, report it and build the `gcc` preset with `NEX_BUILD_TESTS=OFF`. Do not claim its tests ran.
- `tidy` under MSVC headers needs the MSVC environment. The `clang-cl` presets are the supported path, as the corpus README already says.
- Slice 1 is not merged. Expect a rebase onto `ultraflow/slice-1`.
- `format-check` and `tidy` pass every project source on one command line. Windows caps a command line near 32,000 characters, about 250 absolute paths. Batch the list or pass `--files=` before the tree grows that far.
