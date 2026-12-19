# 0008 · C++ coding standard

**Accepted** · 13 December 2026 · Nex Draft 0.2

## Context

[ADR 0002](0002-cpp23-compiler.md) makes the compiler C++23, and agents will write most of it. With no rule, generated C++ drifts to the idioms a model has seen most: iterator pairs, `substr` comparisons, sentinel values, out-parameters, macros. Warning levels and layout then depend on whoever wrote the file. The owner asked for modern C++ using the best of every standard up to C++23, strict compiler warnings that are always on, and mechanical formatting and consistency. The first compiler code arrives in slice 3, so the rule has to exist before it. The corpus checker `corpus_lint` is the one C++ the repository has now, so it is the first code to follow the rule.

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| Language level | C++23, extensions off (`-std=c++23`, `CMAKE_CXX_EXTENSIONS OFF`), no C++26 feature. MSVC uses `/std:c++23preview`, never `/std:c++latest` | MSVC 19.51 has no `/std:c++23`, and `/std:c++latest` reports `__cplusplus` 202400, the C++26 draft. The `g++` and `clang++` builds are the gate for "nothing newer" |
| Idioms | The [C++ coding standard](../contracts/cpp-style.md) lists the idiom to use and the one to avoid for 27 topics, each with a one-line reason, and shows one before and after example from `corpus_lint` | Reviewers check a list instead of taste. The list is a contract file, so a change to it is a reviewed change |
| Warnings | One strict set per compiler family (`cl`, `clang-cl`, GCC and Clang), warnings as errors in every configuration including Debug and tests. On a probe file each flag fired, except `-Wpedantic` on `clang-cl` (never fired) and Clang's `-Wnull-dereference` (fires only on a literal null dereference), and the standard libraries added no noise. No blanket suppression, and every narrow one carries a reason comment | A warning is a build failure. Slice 2 must apply the set through one interface target. Flags that could not be verified were left out, and the contract lists them with the reason |
| Third-party code | LLVM and other third-party headers are included as system headers | Their warnings cannot fail the build, and only `nex_llvm` includes LLVM |
| Formatting | `.clang-format` (LLVM base, 4-space indent, 100 columns), `.editorconfig` and `.gitattributes` (LF) | A formatter, not a reviewer, decides layout. The fixtures under `tests/conformance/tools/fixtures/` keep their exact bytes |
| Static analysis | `.clang-tidy` enables the `bugprone`, `clang-analyzer`, `cppcoreguidelines`, `misc`, `modernize`, `performance`, `portability` and `readability` families, with every diagnostic an error. A short list of checks is off, each with a reason in the contract, and `readability-identifier-naming` enforces the naming table | Several idiom rules are enforced by name (`modernize-use-ranges`, `modernize-use-starts-ends-with`, `modernize-use-std-print` and others). A `NOLINT` needs a check name and a reason, and two exist |
| Gate | A C++ step is done only when it builds warning-free with the strict sets, is `clang-format --dry-run --Werror` clean, and its tests pass. The step reports the output. A change is done only when it is also `clang-tidy` clean: tidy runs once, at its end (amended by the owner, 17 December 2026) | Slice 2 adds `format-check` and `tidy` targets so that the gate is one command |
| Naming | `PascalCase` types, `snake_case` functions, variables and enumerators, `kPascalCase` constants, a trailing underscore on private data members of a class | It is what `corpus_lint` already used, so the tool needed no renames |
| Tool versions | clang-format and clang-tidy 23.1.7, the LLVM release in the [verified toolchain](../architecture.md#verified-local-toolchain) | Both tools change their output between releases, so the pin keeps the gate reproducible |

## Alternatives and follow-up

The Google C++ style guide is a mature, widely used standard. It is written for a very large legacy codebase, adopts new features conservatively, and bans exceptions, which [ADR 0002](0002-cpp23-compiler.md) leaves open. It would not push generated code toward the newest facilities. The project wants that pressure, and it would still need its own naming, warning and formatting decisions on top.

No enforcement, only a paragraph of advice in `CLAUDE.md`, is cheap to write. Agents then produce older idioms and different layouts on different days, and review has to catch every case by eye. The gate makes the common cases mechanical.

The C++ Core Guidelines alone are broad and mostly about safety. They choose no naming or layout, and they say little about the C++20 and C++23 library idioms the owner asked for (`std::ranges`, `std::expected`, `std::format`, `std::print`). The standard takes their checks through `cppcoreguidelines-*` in clang-tidy and adds the specific idiom rules.

Follow-up:

- Slice 2 builds the interface target, the `format-check` and `tidy` targets and `compile_commands.json`, and may refine the exception policy that [ADR 0002](0002-cpp23-compiler.md) leaves open. The contract's error row says so.
- Re-verify the warning sets, the clang-tidy checks and the disabled list when the compiler or LLVM version changes. `-Wnull-dereference` for GCC is worth trying again on a later GCC.
- The GCC and Clang sets are verified on Windows only. The first Linux build verifies them on Linux x86-64.
- [`docs/architecture.md`](../architecture.md) still says only "clang-format, clang-tidy and supported sanitizer builds" in its quality tools row. Link it to the contract when the architecture is next edited.

## Verification

`corpus_lint_test` builds with no warning and passes under MSVC `cl` 19.51, `clang-cl` 23.1.7, `g++` 15.2 and `clang++` 23.1.7 with the sets in the contract. `corpus_lint.cpp` and `corpus_lint_test.cpp` are clang-format and clang-tidy clean. The command line tool gave the same output and exit code as the version before the change on all 30 fixture directories with each of the three registries. These are results of the standard applied to one tool of about 640 lines and its test. They say nothing about compiler code, and no measurement was taken.

## Amendment 15 December 2026

The Context statement that `corpus_lint` is the one C++ the repository has now was true on 13 December 2026. It is no longer true. The repository also has the `nex_support` library under `compiler/support/`, the `nex` driver under `tools/nex/`, and unit and end-to-end tests under `tests/unit/` and `tests/e2e/`. The checker is three files: `corpus_lint.cpp`, `corpus_lint.hpp` and `corpus_lint_test.cpp`. This decision and the [contract](../contracts/cpp-style.md) apply to all of it. The text above is kept as it was written.
