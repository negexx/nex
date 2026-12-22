---
paths:
  - "**/*.cpp"
  - "**/*.hpp"
  - "**/*.h"
  - "**/*.cc"
  - "**/*.cxx"
  - "**/CMakeLists.txt"
---

# C++ rule

Read [docs/contracts/cpp-style.md](../../docs/contracts/cpp-style.md) before you write or change C++, and follow its idiom rules. Decision record: [ADR 0008](../../docs/decisions/0008-cpp-coding-standard.md).

- Language: C++23 only, extensions off, no C++26. MSVC uses `/std:c++23preview`, never `/std:c++latest`.
- Idioms: use the "use" column of the idiom table, not the "not" column. Examples: `constexpr noexcept` helpers, `string_view` and `span` parameters, `std::ranges`, `starts_with` and `contains`, `optional` and `expected` instead of sentinels and out-parameters, `enum class`, `std::format` and `std::print`, RAII with no `new`.
- Warnings: build with the strict flag set for the compiler, as listed in the contract, with warnings as errors in every configuration, tests included.
- Format and lint: run `clang-format` and `clang-tidy` (23.1.7) and fix what they report. Never suppress a warning or add a `NOLINT` without a comment on the same or previous line that names the reason.
- Gate: report the build and the output of the CMake `format-check` target (`cmake --build --preset clang-cl-release --target format-check`) with every step. Run the `tidy` target (`--target tidy`) once, in the final task of a plan or before a change is reported done, not in every task (owner, 17 December 2026). The manual fallback is the commands in `tests/conformance/README.md`.
- Review: a reviewer checks the idiom checklist in the contract and reports each "no" as a finding.
- New C++ file: follow the naming table, put `#pragma once` in headers, include what you use.
