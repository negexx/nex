# C++ coding standard

Status: stable interface, added 13 December 2026 under [ADR 0008](decisions/0008-cpp-coding-standard.md). It binds all C++ in this repository: the corpus checker (`tests/conformance/tools/corpus_lint.cpp` and `corpus_lint.hpp`) and its test, the `nex_support`, `nex_frontend`, `nex_names` and `nex_analysis` libraries and the `nex` driver, and their tests, and it will bind the later compiler libraries. The language checker is partial: since slice 5 it reads and parses, resolves names and checks types, result handling and required constants, since slice 6 it checks generic constraints, and since slice 8 it checks ownership. Since slice 10 it generates native code for Windows x86-64, for a subset of the language.

The compiler is C++23 ([ADR 0002](decisions/0002-cpp23-compiler.md)) and most of its code will be written by agents. This file says which C++ is acceptable, so that code is modern, uniform and checked by tools instead of by memory. Readers who write C++ for this repository read it first. Reviewers use the [checklist](#review-checklist).

## Scope

All C++ the project owns: compiler libraries, the driver, tools (`corpus_lint`), and tests, including test helpers. Fixtures and Nex corpus programs are not C++. Third-party code and LLVM are not edited here and are included as system headers (see [Warnings](#warnings)).

## Language level

- C++23, and nothing newer. No C++26 language or library feature, and no use of a feature-test macro above the C++23 value.
- No compiler extensions. CMake sets `CXX_STANDARD 23`, `CXX_STANDARD_REQUIRED ON` and `CMAKE_CXX_EXTENSIONS OFF` (`-std=c++23`, never `-std=gnu++23`). No `__attribute__`, `__declspec`, `__builtin_*`, `__int128`, statement expressions or other vendor syntax in project code. `#pragma once` is the one non-standard directive that needs no reason, because `cl`, `clang-cl`, GCC and Clang all accept it. A `#pragma warning` that silences a warning follows the suppression rule below.
- Each compiler gets the switch that means C++23, checked on 13 December 2026:

  | Compiler | Switch | `__cplusplus` seen |
  |---|---|---|
  | MSVC `cl` 19.51 | `/std:c++23preview /Zc:__cplusplus` | 202302 |
  | `clang-cl` 23.1.7 | `/std:c++23preview /Zc:__cplusplus` | 202302 |
  | `g++` 15.2, `clang++` | `-std=c++23` | 202302 |

  MSVC 19.51 has no `/std:c++23` (it ignores the option with warning D9002). Never use `/std:c++latest`: it selects the C++26 draft (`__cplusplus` 202400 on `cl`, 202700 on `clang-cl`). The `g++` and `clang++` builds are the gate for "nothing above C++23", because the MSVC switch is a preview.
- A standard library facility may be used when `cl`, `clang-cl` and `g++` all build it. These compiled and ran under all three on 13 December 2026: `std::print` and `println` (to `stdout`, `stderr` and an `std::ostream&`), `std::format`, `std::expected`, `std::optional::transform`, `std::variant`, `std::span`, `std::byteswap`, `std::bit_cast`, `std::to_underlying`, `std::unreachable`, `std::source_location`, `std::pmr`, `std::ranges::sort`, `fold_left`, `contains` and `to`, `views::split`, `zip`, `iota`, `take`, `drop`, `transform` and `enumerate`, `string_view::contains`, defaulted `<=>`, concepts, `using enum`, deducing `this` and designated initializers. MinGW `g++` 15.2 needs `-lstdc++exp` to link `std::print`.

## Naming

| Kind | Rule | Example |
|---|---|---|
| Types: class, struct, enum, union, alias, concept, template parameter | `PascalCase` | `Report`, `Registry`, `Revisions` |
| Functions, methods, variables, parameters, data members, namespaces | `snake_case` | `split_lines`, `block_size` |
| Enumerators | `snake_case` | `Kind::at_line` |
| Private and protected data members of a class | `snake_case_` with a trailing underscore. Members of a plain `struct` have none | `count_` |
| Constants: every `constexpr` variable and every `const` variable at namespace or class scope | `kPascalCase` | `kMaxNumber` |
| Macros (see the macro rule) | `UPPER_SNAKE_CASE` | none in the repository |
| Files | `snake_case.cpp`, `snake_case.hpp`. A test is `<unit>_test.cpp` | `corpus_lint_test.cpp` |

`readability-identifier-naming` enforces everything above except file names. A name says what the thing is, not its type: no Hungarian prefixes and no `m_`.

## Layout

`.clang-format` owns layout and is the only authority on it: LLVM base style, 4-space indent, 100 columns, attached braces, `T* p` and `const T&`, operators at the end of a broken line, no single-line `if` or loop, `#include` blocks sorted and regrouped (project headers, other third-party headers, then the C++ standard library). Long string literals are not split. `.editorconfig` keeps other editors and file types consistent: UTF-8, LF, a 100-column limit for C++, final newline, no trailing whitespace (Markdown excepted), the fixtures under `tests/conformance/tools/fixtures/` untouched. `.gitattributes` makes the working tree LF to match.

Braces are required on every `if`, `else`, `for` and `while` body (`readability-braces-around-statements`). Headers start with `#pragma once`.

## Idiom rules

Write the "use" form. The "not" form is what older code does. Each row has a reason; a rule bends only for a reason that a reviewer can read in a comment.

| Topic | Use | Not | Why |
|---|---|---|---|
| Pure helpers | `constexpr` (or `consteval` when the call must happen at compile time) and `noexcept` on a function that computes from its arguments and cannot fail | a plain function that could be `constexpr`, or a missing `noexcept` on code that cannot throw | The compiler can check it at compile time, and callers know there is no failure path. Add `noexcept` only where nothing can throw (no allocation, no `at`) |
| Non-owning parameters | `std::string_view`, `std::span<const T>` | `const std::string&`, `const char*`, `const std::vector<T>&`, pointer plus length | One parameter takes every contiguous source without a copy. Never store one past the owner's life ([views in the architecture](architecture.md#host-implementation-rules)) |
| Algorithms | `std::ranges` algorithms (`all_of`, `find`, `contains`, `sort` with a projection such as `&Source::name`, `fold_left`) and `std::views` (`split`, `zip`, `iota`, `take`, `drop`, `transform`) ending in `std::ranges::to` | `std::all_of(x.begin(), x.end(), ...)`, hand-written index loops, comparison lambdas that only project a member | The range and the member are named once, and an iterator pair cannot be mismatched. Keep a plain loop when the pipeline reads worse |
| Prefix, suffix, membership | `starts_with`, `ends_with`, `contains` on `std::string` and `std::string_view`, and `std::ranges::contains` | `substr(0, n) == x`, `rfind(x, 0) == 0`, `find(x) != npos`, `front() == c`, `back() == c`, `std::find(...) != end` | It says what it means and cannot read past the end |
| Predicates | A small named `constexpr` predicate: `is_digit`, `is_lowercase` | A character-range test written inline inside a larger expression | The name documents the intent and the test exists once |
| Absence and failure | `std::optional`, `std::expected<T, E>` (with `transform`, `and_then`, `value_or`) and `std::variant` | A sentinel value (`-1`, `npos`, a `Kind::invalid` enumerator), a `bool` plus an out-parameter, a null pointer meaning "none" | The type makes the caller handle the failure case |
| Enumerations | `enum class`, `using enum` where a function names many cases, `std::to_underlying` for the number | Unscoped `enum`, `static_cast<int>(e)` | No implicit conversion to int and no names leaking into the enclosing scope |
| Decomposition | Structured bindings: `const auto& [name, path]`, `const auto [it, inserted] = map.emplace(...)` | `.first`, `.second`, `std::get<0>` | The names say what the parts are |
| Results | `[[nodiscard]]` on every function whose result is its purpose or that returns an error (`optional`, `expected`, a status, a resource). Exempt: a `bool` predicate local to one `.cpp`, and a function called for its effect that also hands back a convenience value (the test's `Suite::check_problems` in `corpus_lint_test.cpp`, which has no `[[nodiscard]]`) | A result that can be dropped silently | An ignored error is a bug the compiler can report. A const member function that returns a value always has it (`modernize-use-nodiscard`) |
| Aggregates | Designated initializers: `Entry{.id = id, .line = n, .programs = 0}`. Name every member, or give each a default member initializer | Positional braces for an aggregate with two or more members | The argument order cannot be wrong, and `-Wmissing-field-initializers` stays quiet |
| Comparison | A defaulted `operator==` and `operator<=>` | A hand-written set of `==`, `!=`, `<`, `<=`, `>`, `>=` | The compiler writes them and keeps them in step with the members |
| Text output | `std::format`, `std::print`, `std::println`, also to an `std::ostream&` | `operator<<` chains, `printf`, `sprintf`, string `+` with `std::to_string` | Checked at compile time, one format string per message. A stream stays fine as a sink and for `getline` |
| Library facilities | `std::filesystem` for paths, `std::source_location` for the call site, `std::bit_cast` to reinterpret bits, `std::byteswap` for byte order, `std::unreachable()` after a switch over an `enum class` that handles every case | String paths, `__FILE__` and `__LINE__`, `reinterpret_cast` or `memcpy` punning, hand shifts or `_byteswap_*`, `__builtin_unreachable`, `__assume(0)` | Portable and checkable. `std::unreachable()` is undefined behavior when reached, so use it only where the value space is closed. Otherwise return an error |
| Constraints | Concepts and `requires` | SFINAE, `std::enable_if`, tag dispatch used as a constraint | The error names the requirement that failed |
| Overload pairs | Deducing `this` (`this auto&& self`) where it replaces a `const` and non-`const` (or reference-qualified) pair with one body | Two member functions with the same body | One definition |
| Ownership | `std::unique_ptr` with `std::make_unique`, containers, RAII types. A raw pointer or reference is non-owning. A re-seatable non-null reference member is `std::reference_wrapper` | `new`, `delete`, `malloc`, an owning raw pointer, a reference or `const` data member | The destructor releases the resource on every path, errors included. Reference and `const` members delete assignment |
| Arrays | `std::array`, `std::vector`, `std::span` | `T[N]`, a pointer plus a count, pointer arithmetic such as `argv[i]` on a raw pointer | The size travels with the data. `main` wraps `argv` in a `std::span` |
| `auto` | `auto` when the type is on the right (`make_unique`, a cast, an iterator, a structured binding, a lambda) or is noise (a `std::views` adaptor type) | `auto` for a plain value whose type the reader must guess (`auto n = 0`) | The type is spelled where it documents the code |
| Constness | `const` on every variable, by-reference parameter and member function that does not change, and `constexpr` where possible | Mutable by default | A reader sees what changes (`misc-const-correctness`) |
| Aliases | `using Registry = std::map<...>;` | `typedef` | Reads left to right and works for templates |
| Casts | `static_cast`, `const_cast`, `std::bit_cast`. No cast at all where the conversion is implicit and safe | C-style `(T)x` and functional `T(x)` casts | Each cast names its conversion and can be searched (`-Wold-style-cast`) |
| Null | `nullptr` | `NULL`, `0` | It has a pointer type |
| Macros | None, except `#pragma once` in place of include-guard macros. Constants are `constexpr`, operations are functions, conditions are `if constexpr` | `#define` constants and function-like macros, `#ifndef` guards | Macros ignore scope and types. Reading `__cplusplus` or a feature-test macro is fine |
| Namespaces | Qualified names (`std::ranges::all_of`), anonymous namespaces for file-local code, `namespace fs = std::filesystem;` in a `.cpp`, and a literal namespace such as `using namespace std::string_view_literals;` inside a function or in a `.cpp` | `using namespace std;` or any `using namespace` at file or header scope except a literal namespace in a `.cpp`; `static` on file-local functions | A header cannot change the meaning of its includer's names |
| Values | Immutable value types, results returned by value, structs of values passed by value or `const&`. A function may take a non-`const` reference to a parameter it mutates by design (a sink or accumulator such as `Report&`) | An out-parameter that delivers a result, a mutable global, a singleton | Easier to reason about and to test |
| Errors | Recoverable errors are values: `std::expected<T, E>` or a diagnostic sink, as in the [architecture](architecture.md#host-implementation-rules). Exceptions only for an unrecoverable failure at a process boundary, such as a tool that cannot read its input | `throw` for an expected outcome (bad source text, a failed check), exceptions as control flow | Compiler errors are data that tests can compare. [ADR 0002](decisions/0002-cpp23-compiler.md) does not decide an exception policy and slice 2 may refine this row. LLVM in `nex_llvm` is built without RTTI and exceptions, so code that links it neither throws nor catches nor uses `dynamic_cast` or `typeid` |
| Includes | Include what the file uses, directly. Project headers in quotes first, then third-party headers in angle brackets, then the standard library | Relying on a transitive include | The file builds with all three standard libraries (`misc-include-cleaner`) |

### Canonical example

An illustration of the style change, from the corpus checker's predicates before the refactor of 14 December 2026. The two versions behave the same. The checker now derives the widths from `kCodePrefix` and `kCodeDigits` instead of the literals shown.

Before, C++11 to C++17 style:

```cpp
bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool all_digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), is_digit);
}

// [a-z][a-z0-9_.-]*
bool is_valid_id(std::string_view id) {
    if (id.empty() || id.front() < 'a' || id.front() > 'z') return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || is_digit(c) || c == '_' || c == '.' || c == '-';
    });
}

// NX followed by exactly four digits.
bool is_code(std::string_view text) {
    return text.size() == 6 && text.substr(0, 2) == "NX" && all_digits(text.substr(2));
}

// A registry row starts with "| NXnnnn |".
bool is_registry_row(std::string_view line) {
    return line.size() >= 10 && line.substr(0, 4) == "| NX" && all_digits(line.substr(4, 4)) &&
           line.substr(8, 2) == " |";
}
```

After, C++23 style:

```cpp
constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr bool is_lowercase(char c) noexcept { return c >= 'a' && c <= 'z'; }

constexpr bool all_digits(std::string_view text) noexcept {
    return !text.empty() && std::ranges::all_of(text, is_digit);
}

// [a-z][a-z0-9_.-]*
constexpr bool is_valid_id(std::string_view id) noexcept {
    return !id.empty() && is_lowercase(id.front()) && std::ranges::all_of(id.substr(1), [](char c) {
        return is_lowercase(c) || is_digit(c) || std::string_view("_.-").contains(c);
    });
}

// NX followed by exactly four digits.
constexpr bool is_code(std::string_view text) noexcept {
    return text.size() == 6 && text.starts_with("NX") && all_digits(text.substr(2));
}

// A registry row starts with "| NXnnnn |".
constexpr bool is_registry_row(std::string_view line) noexcept {
    return line.size() >= 10 && line.starts_with("| ") && is_code(line.substr(2, 6)) &&
           line.substr(8).starts_with(" |");
}
```

What changed: the helpers are `constexpr` and `noexcept`; `std::ranges::all_of(text, is_digit)` replaces the iterator pair; the character ranges have names (`is_lowercase`) and the punctuation is one `contains`; `starts_with` replaces `substr` comparisons, and a registry-row test reuses the code predicate instead of repeating its digits. These are file-local predicates, so `[[nodiscard]]` is optional on them (see the Results row).

## Warnings

Every build of project code, in every configuration (Debug, Release, tests, tools), uses the sets below with warnings as errors. A warning that appears is fixed, not tolerated. On 13 December 2026 each flag was tried on a probe file with one construct per flag. Every flag fired except two: `-Wpedantic` on `clang-cl` never fired, and Clang's `-Wnull-dereference` fires only on a literal null dereference. The project's own code, and a file that includes every standard header the project may use, also built clean with every flag, so the standard libraries added no noise.

### MSVC `cl` (19.51)

```text
/std:c++23preview /EHsc /W4 /WX /permissive- /Zc:__cplusplus /utf-8
/w14062 /w14242 /w14263 /w14265 /w14287 /w14296 /w14311 /w14365 /w14555 /w14619 /w14668
```

| Flag | Warning | What it catches |
|---|---|---|
| `/W4 /WX` | all level 1 to 4 | The base level, as errors |
| `/permissive-` | | Standard conformance mode |
| `/Zc:__cplusplus` | | Makes `__cplusplus` report the real level, so the C++23 switch is testable |
| `/utf-8` | | Source and execution character sets are UTF-8 |
| `/w14062` | C4062 | An enumerator not handled in a `switch` without a `default` |
| `/w14242` | C4242 | A conversion that can lose data |
| `/w14263` | C4263 | A member function that overrides nothing |
| `/w14265` | C4265 | Virtual functions with a non-virtual, non-trivial destructor |
| `/w14287` | C4287 | An unsigned compared with a negative constant |
| `/w14296` | C4296 | A comparison that is always true or false |
| `/w14311` | C4311 | A pointer cast that truncates |
| `/w14365` | C4365 | A signed and unsigned conversion. This is MSVC's `-Wsign-conversion`, and `/W4` omits it |
| `/w14555` | C4555 | An expression with no effect |
| `/w14619` | C4619 | A `#pragma warning` naming a warning that does not exist |
| `/w14668` | C4668 | An undefined macro in `#if` |

Dropped from the usual MSVC list because a probe could not make them fire, or because they cannot apply here: `/w14254` (no trigger found), `/we4289` (only fires under `/Zc:forScope-`, which `/permissive-` rules out), `/w14545`, `/w14546`, `/w14547`, `/w14549` (comma-operator forms, no trigger found), `/w14640` (only fires under `/Zc:threadSafeInit-`), `/w14826` (no trigger on x64, where `/W4` already reports C4312), `/w14905`, `/w14906`, `/w14928` (Windows `LPSTR` casts and chained conversions; old-style casts are already banned).

### `clang-cl` (23.1.7)

```text
/std:c++23preview /EHsc /W4 /WX /permissive- /Zc:__cplusplus /utf-8
-Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual
-Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
-Wcast-qual -Wextra-semi
```

`clang-cl` ignores the `/w14xxx` options, so it takes the Clang family instead. The `-W` options are accepted directly.

### GCC (`g++` 15.2) and Clang (`clang++`)

```text
-std=c++23 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast
-Woverloaded-virtual -Wnon-virtual-dtor -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
-Wcast-qual -Wextra-semi -Werror
```

GCC adds `-Wcast-align=strict -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op`. Clang adds `-Wnull-dereference`.

Left out, with the evidence:

- `-Wnull-dereference` for GCC. GCC reports it only with optimization, and on 15.2 at `-O2` it reported false positives inside inlined `libstdc++` code (`std::istreambuf_iterator` in `read_file`), which a user cannot fix. Clang's version built clean at `-O2` in `clang-cl` and `clang++`, but it fires only on a literal null dereference (`*static_cast<int*>(nullptr)`). The null dereferences that matter are found by `clang-analyzer-core.NullDereference` in clang-tidy.
- Plain `-Wcast-align`. It never fires on x86-64: GCC needs `=strict`, and Clang skips `reinterpret_cast`. GCC gets `=strict`, which a probe made fire. `reinterpret_cast` is also reported by `cppcoreguidelines-pro-type-reinterpret-cast`.

Probe results for the other flags: each fired on a one-construct probe in the compiler that uses it, except `-Wpedantic` on `clang-cl`, where no trigger was found (it fired on `g++`).

Not verified: GCC and Clang on Linux x86-64 (the second target). The flags are the same, and `g++` 15.2 and `clang++` 23.1.7 built and ran `corpus_lint_test` on Windows with them.

### Suppressions

- No `/wd`, `-Wno-...`, `#pragma warning(disable...)`, `#pragma GCC diagnostic ignored` or `-Wno-error=...`, in a build file or a source file, without a comment on the same or the previous line that names the reason. Scope a suppression to the single statement, with push and pop.
- A blanket suppression (a whole file, a whole directory, a global flag) is not allowed.
- Fix the code first. A warning in project code is a finding, not noise.
- The same applies to clang-tidy `NOLINT` (see [NOLINT in use](#nolint-in-use)).

### System headers

Third-party and LLVM headers are included as system or external headers, so their warnings never fail the build: `SYSTEM` on `target_include_directories`, or an imported target (CMake marks its include path as system); `-isystem` for GCC and Clang, `/external:I <dir> /external:W0` for `cl`, and `/external:env:INCLUDE /external:W0` for the toolchain's own headers. The MSVC standard library headers gave no warning under the sets above with or without `/external:env:INCLUDE /external:W0`. Outside the native tests, LLVM headers appear only in `nex_llvm` ([architecture](architecture.md#cmake-targets-and-data-flow)).

### Library hardening

`cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` is off, so no static check proves that an index is in range. Test builds turn on the standard library's own checks: `_GLIBCXX_ASSERTIONS` for libstdc++ and `_MSVC_STL_HARDENING=1` for MSVC's STL (Debug builds with `/MDd` already have checked iterators). The MSVC library defaults `_MSVC_STL_HARDENING` to 0 (`yvals.h` in toolset 14.51.36231), so a build that does not define it has no checks: on 13 December 2026 an out-of-range `std::vector` index read past the end without it and stopped the program with it (a `/MD /O2` probe, exit code 0xC0000409). The test commands in [`tests/conformance/README.md`](../tests/conformance/README.md) define both macros. `corpus_lint_test` built and passed with both defined. Use a size guard before an `operator[]` that the code cannot prove in range.

### What CMake provides

Slice 2 applies this section through one `INTERFACE` library that every target links, tests included, so no target can leave the set out. It sets `CXX_STANDARD 23` and `CMAKE_CXX_EXTENSIONS OFF`, chooses the flag set by compiler id, adds `-Werror` or `/WX` in every configuration, defines the hardening macros in test builds, and exports `compile_commands.json`. It also provides two targets: `format-check` (`clang-format --dry-run --Werror` over every project source) and `tidy` (`clang-tidy` over this platform's project sources with the checked-in `.clang-tidy`, less the deliberate exclusions in item 3 of the [Tooling gate](#tooling-gate)). Both must pass. The commands in [`tests/conformance/README.md`](../tests/conformance/README.md) apply the same sets by hand, without CMake.

## Tooling gate

A C++ step is not done until items 1, 2 and 4 pass, and the step reports their output. A change is not done until item 3 passes too: `clang-tidy` runs once, at the end of the change (the final task of a plan), not in every step (amended by the owner, 17 December 2026).

1. The change builds with the strict sets above under `cl` and `clang-cl`, and under `g++` for code that must stay portable, with warnings as errors.
2. `clang-format --dry-run --Werror` reports nothing on every C++ file in the change.
3. `clang-tidy` reports nothing on every C++ file in the change. `.clang-tidy` makes every diagnostic an error. Three behaviours of the `tidy` target are deliberate: with `NEX_BUILD_TESTS=OFF` it skips the test sources; it skips the other platform's `stdio_mode_*` and `native_path_*` file, because each host checks its own; and it is registered only for `cl` and `clang-cl` builds, because it reads their compile database, so any other preset gets a `tidy` target that says so and fails.
4. The tests pass.

The commands, including the Windows environment that clang-tidy needs, are in [`tests/conformance/README.md`](../tests/conformance/README.md#format-and-tidy-gate). clang-format and clang-tidy are pinned to 23.1.7 (the LLVM release in the [verified toolchain](architecture.md#verified-local-toolchain)), because both change their output between releases.

### clang-tidy configuration

`.clang-tidy` enables `bugprone-*`, `clang-analyzer-*`, `cppcoreguidelines-*`, `misc-*`, `modernize-*`, `performance-*`, `portability-*` and `readability-*`, and names the checks that carry the idiom rules so that nobody drops them by editing a wildcard: `modernize-use-ranges`, `modernize-use-starts-ends-with`, `modernize-use-nodiscard`, `modernize-use-string-view`, `modernize-use-constraints`, `modernize-use-std-print`, `modernize-avoid-c-arrays`, `readability-use-std-min-max`, `readability-make-member-function-const`. `readability-identifier-naming` carries the naming table. `HeaderFilterRegex` covers only this repository's headers.

Checks that are turned off. The counts are diagnostics on `corpus_lint.cpp` and its test when the check was run alone on 13 December 2026.

| Check | Reason | Hits |
|---|---|---|
| `modernize-use-trailing-return-type` | The codebase writes the return type first; the owner asked for it off | 38 |
| `readability-magic-numbers`, `cppcoreguidelines-avoid-magic-numbers` | The `6` and `10` in the canonical example's `is_code` and `is_registry_row` are literal there, and a named constant for each would hurt a three-line predicate. The checker itself now derives them from `kCodePrefix` and `kCodeDigits`. Tests and tables are literal by nature | 5 |
| `readability-identifier-length` | `c`, `i`, `a` and `b` are normal names in a three-line lambda or loop. Review judges names | 14 |
| `bugprone-easily-swappable-parameters` | Flags every adjacent pair of same-typed parameters, such as `Report::add(path, line, id, message)`. A strong type for each would be churn. Tests and review catch swapped arguments | 1 |
| `cppcoreguidelines-owning-memory` | Needs `gsl::owner`, which the project does not use, so it cannot report anything useful. The no-owning-pointer rule is checked by review and by `modernize-make-unique`, `cppcoreguidelines-no-malloc` and `cppcoreguidelines-avoid-c-arrays` | 0 |
| `performance-enum-size` | Asks for `: std::uint8_t` on every enum to save bytes. That is layout tuning, which needs a measurement, and this standard is about readability | 2 |
| `portability-avoid-pragma-once` | Asks for include guards. The standard requires `#pragma once` | 0 |
| `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access` | Flags every `operator[]` and wants `.at()`, which throws. Bounds come from size guards and [library hardening](#library-hardening) | 14 |
| `readability-trailing-comma` | Wants a trailing comma in every multi-line braced list, and clang-format then puts each element on its own line. Layout belongs to clang-format | 13 |

One option is set: `bugprone-exception-escape.CheckMain: false`. A tool's `main` calls a function that catches `std::exception` and prints it (`run_cli` in `corpus_lint`), but the check still follows a throw from the handler's own `std::println` out of `main` (checked on 13 December 2026 with the option on).

### NOLINT in use

Form: `// NOLINTNEXTLINE(check-name): reason` on the line directly above the code, with the reason on that one line. A `NOLINT` with no check name, or with no reason, is a finding. These are the only ones in the repository:

| File | Check | Reason |
|---|---|---|
| `stdio_mode_windows.cpp`, on `#include <io.h>` and on the `_setmode` line | `misc-include-cleaner` | The UCRT declares `_setmode` in `corecrt_io.h` and `_fileno` in `stdio.h`, MinGW has only `io.h`, and `<stdio.h>` is itself rejected by `modernize-deprecated-headers`, so no one portable header satisfies the check for both toolchains |
| The parser's area headers `compiler/frontend/detail/parser_{items,expressions,types,patterns,statements}.hpp`, on each recursive-descent function (one line directly above the function's name line) | `misc-no-recursion` | Bounded by the parser depth guard: every cycle of recursive functions contains a function that takes a `DepthGuard` (the convention is written once in `compiler/frontend/parser_depth.hpp`), and the architecture mandates recursive descent ([syntax tree and recovery](architecture.md#syntax-tree-and-recovery)). The check reports each function of a recursive cycle at its definition |
| `compiler/frontend/detail/parser.hpp` and `detail/parser_state.hpp`, on their `namespace {` line | `misc-anonymous-namespace-in-header` | Both are included by `parser.cpp` alone, through which the whole parser is one translation unit. With external linkage the parser was confirmed slower (clang-cl, the 1 MiB valid input), so the class and its helpers keep internal linkage |
| `native_path_windows.cpp`, on `#include <windows.h>` | `misc-include-cleaner` | `stringapiset.h`, `errhandlingapi.h` and `winnls.h` are included for what the file uses, but none of them compiles alone: the target architecture macros come from `windows.h` (`No Target Architecture` otherwise under `cl` and `clang-cl`), so it is included first and the check sees it as unused. The same include is wrapped in `#pragma warning(push)`, `#pragma warning(disable : 4668)` and `pop`, because the SDK headers use undefined macros in `#if`, which `/w14668` makes an error under `cl`. The pragmas sit under `#ifdef _MSC_VER`, because `g++` reports them as unknown |
| `tests/unit/analysis_scaling_test.cpp`, on `#include <windows.h>` | `misc-include-cleaner` | As for `native_path_windows.cpp`: `processthreadsapi.h` and `psapi.h`, which give the peak memory of the process, need the target architecture macros of `windows.h`, so it is included first and the check sees it as unused. It has the same push, `disable : 4668` and pop under `#ifdef _MSC_VER` |
| `tests/e2e/corpus_double.cpp`, on the `_dupenv_s` call | `misc-include-cleaner` | `getenv` is deprecated under `cl`, so the MSVC ABI builds read the environment with `_dupenv_s`, which the UCRT declares only in `stdlib.h`. Including `<cstdlib>` does not satisfy the check, and `<stdlib.h>` is itself rejected by `modernize-deprecated-headers` |
| `tests/native/harness.cpp` and `tests/native/runner.cpp`, on `#include <windows.h>` | `misc-include-cleaner` | As for `native_path_windows.cpp`, with the same push, `disable : 4668` and pop under `#ifdef _MSC_VER`: the headers for processes, jobs and libraries need the target architecture macros of `windows.h` |
| `tests/native/scripted_rt.cpp`, on the `_dupenv_s` call, and `tests/native/agree_test.cpp`, on the `_putenv_s` call | `misc-include-cleaner` | As for `corpus_double.cpp`: the UCRT declares both only in `stdlib.h` |
| `compiler/analysis/flow/graph.hpp`, on the line above each of the members `callees`, `case_subjects` and `open_names` of `Graph` | `readability-redundant-member-init` | As for `inference.hpp`: a `Graph` is made with designated initializers that leave these members out, which `-Wmissing-designated-field-initializers` rejects without the `{}` |
| `tests/ir/eval.hpp`, on the line above each of the members `failing_opens`, `failing_closes` and `failing_allocations` of `Script` | `readability-redundant-member-init` | As for `inference.hpp`: a `Script` is made with designated initializers that leave these members out, which `-Wmissing-designated-field-initializers` rejects without the `{}` |
| `tests/ir/eval.hpp` (`Parts`, `Chosen`, `FakeVec`, `Value`), on the line above the type, and `tests/ir/eval.cpp`, on the copy constructor of `ValueData` and on the `operator==` of the same four types | `misc-no-recursion` | A value of the test interpreter holds values, so copying or comparing one does the same to its parts. The check reports an implicit copy at the type. `eval.cpp` defines the copy of `ValueData`, because in the other files that include the header the check reports the cycle in a header of the standard library, where no `NOLINT` can stand |
| `compiler/support/compact_optional.hpp`, on the four converting members of `CompactOptional` | `*-explicit-constructor` (`cppcoreguidelines-` and `misc-`) | It stands in for `std::optional` in records that are kept in numbers, so it converts from and to one as `std::optional` does |
| `tests/unit/flow_verify_test.cpp`, on the seeded generator | `bugprone-random-generator-seed` | The test checks the dominator tree on generated graphs, and a fixed seed makes every run check the same ones, so a failure can be repeated |
| `compiler/analysis/analysis.hpp` (`TypeTable`, `ModuleTypes`, `StorageHolders`, `Analysis`), `compiler/ir/ir.hpp` (`TypeTable`, `Module`), `compiler/lower/lower.hpp` (`Lowered`), `compiler/lower/lowerer.hpp` (`Lowerer`), `tests/unit/lower_fixture.hpp` (`Made`, `Ran`), `constant_table.hpp` (`ConstantTable`), `context.hpp` (`Context`), `declarations.hpp` (`DeclaredTypes`), `conformance.hpp` (`Conformances`), `constraints.hpp` (`UseChecks`), `tests/unit/analysis_fixture.hpp` (`Typed`), `tests/unit/accepted_programs.hpp` (`Program`), `tests/unit/flow_fixture.hpp` (`Lowered`) and `tests/unit/flow_scaling_test.cpp` (`Made`), each on the line above the type | `bugprone-exception-escape` | The check takes every move constructor for one that must not throw, the implicit ones too. These types hold a `std::map`, a `std::set` or a `std::deque`, or a type that holds one, which the MSVC standard library may allocate when it moves them, so their implicit move constructors are rightly not `noexcept`; nothing declares them so |
| `bench/buffer/bench.hpp`, a `NOLINTBEGIN` and `NOLINTEND` pair around the buffer | `cppcoreguidelines-no-malloc`, `cppcoreguidelines-pro-bounds-pointer-arithmetic` | The type is the buffer implementation that is measured |
| `bench/deque/ring.hpp`, a `NOLINTBEGIN` and `NOLINTEND` pair around the ring | `cppcoreguidelines-no-malloc` | The type is the container that is measured |
| `bench/buffer/buffer_bench.cpp`, on three `push_back` calls | `performance-inefficient-vector-operation` | The growth is what is measured |
| `bench/buffer/speed_bench.cpp`, on two constants of stream open modes | `bugprone-signed-bitwise` | `openmode` is the library's own bitmask type |
| `bench/deque/deque_bench.cpp`, on two seeded generators | `bugprone-random-generator-seed` | A failure must repeat, and every run and variant reads the same values |
| `compiler/analysis/inference.hpp`, on the line above each of the members `receiver`, `pending`, `solution` and `values` of `Inference` | `readability-redundant-member-init` | The check calls the `{}` redundant for a member with a default constructor. The strict warning `-Wmissing-designated-field-initializers` (an error) then rejects every designated initializer of `Inference` that leaves the member out, and these members are left out on purpose |
| `runtime/nex_rt.hpp`, on the line above `nex_rt_heap` | `readability-identifier-naming` | A symbol of the C interface, named as its functions are; another name would change the emitted IR |
| `tests/native/image.hpp`, on the line above each of four members with `{}` (`providers`, `blocks`, `adopted`, `blocks`) | `readability-redundant-member-init` | As for `inference.hpp`: designated initializers leave these members out |
| `tests/native/scripted_rt.cpp`, on its `malloc` and `free` calls | `cppcoreguidelines-no-malloc` | The test runtime imitates the heap of a C runtime |
| `tests/native/scripted_rt.cpp`, in `header_of` and `block_of` | `cppcoreguidelines-pro-bounds-pointer-arithmetic` | A block follows its header, and these two functions hold the arithmetic |
| `compiler/llvm/cleanup.cpp`, on the line above `add_incoming` | `misc-const-correctness` | The check asks for pointers to const, but LLVM changes the PHI, and the use lists of the value and the block, through the handles of the C interface |

`misc-include-cleaner` also reads IWYU pragmas, and these are the only ones in the repository. `compiler/frontend/parser.cpp` marks its six area includes `IWYU pragma: keep`, with the reason above them: the headers hold the definitions of the parser's members, and the file names nothing from them. `compiler/frontend/syntax.hpp` marks its three `detail/syntax_*.hpp` includes `IWYU pragma: export`: it is the header that provides their names. `compiler/analysis/analysis.hpp` marks its include of `binding_table.hpp`, and `compiler/analysis/walker.hpp` those of `bindings.hpp`, `inference.hpp`, `signatures.hpp` and `work.hpp`, the same way, for the same reason.

A suppression that a rewrite avoids is rewritten instead. For example, with the MSVC standard library `misc-include-cleaner` reports `operator""sv` as having no header, however the literal namespace is brought in, so a string-view literal is written `std::string_view("_.-")` and needs no `NOLINT`.

## Review checklist

A reviewer reads the diff against these questions and reports each "no" as a finding. The idiom rows are the table above, so the checklist names the rule and not the reason.

1. **Gate.** Does the step show build output with no warnings under the strict sets, a clean `clang-format --dry-run --Werror` and, for the last step of a change, a clean `clang-tidy`? A step that only says "passes" without the output is incomplete.
2. **Level.** Is everything C++23, with no extension and no C++26 name? Are `/std:c++23preview` (not `latest`) and `-std=c++23` used?
3. **Suppressions.** Is every `NOLINT`, `#pragma warning`, `-Wno-` and `/wd` justified by a comment naming the reason, scoped to one statement, and listed in this file?
4. **Helpers.** Are pure helpers `constexpr` and `noexcept`? Are non-owning parameters `std::string_view` or `std::span`?
5. **Ranges.** Do `std::ranges` algorithms and views replace iterator pairs and index loops where they read better? Is a projection used instead of a lambda that only picks a member?
6. **Strings.** Do `starts_with`, `ends_with` and `contains` replace `substr`, `find` and `rfind` comparisons? Are character-range tests behind a named predicate?
7. **Absence.** Do `std::optional`, `std::expected` and `std::variant` replace sentinels, out-parameters and null pointers meaning "none"?
8. **Types.** `enum class` everywhere? Structured bindings instead of `.first` and `.second`? Designated initializers for aggregates? Defaulted `==` and `<=>` instead of hand-written sets?
9. **Results.** Is `[[nodiscard]]` on every function that returns an error or a result (file-local `bool` predicates excepted)?
10. **Output.** Does `std::format`, `std::print` or `std::println` replace `printf`, `operator<<` chains and `std::to_string` concatenation?
11. **Facilities.** Are `std::filesystem`, `std::source_location`, `std::bit_cast`, `std::byteswap` and `std::unreachable` used where they fit, and `std::unreachable` only after an exhaustive switch?
12. **Templates.** Concepts and `requires`, not SFINAE or `enable_if`? Deducing `this` where it removes a duplicate overload pair?
13. **Ownership.** Is every owner a `std::unique_ptr`, a container or an RAII type? No `new`, `delete`, `malloc`, owning raw pointer, C array, or pointer arithmetic? Are views never stored past their owner?
14. **Const and values.** Is everything `const` that can be? Are results returned by value rather than through out-parameters? No mutable globals?
15. **Casts and null.** No C-style cast, no `NULL`, `typedef` replaced by `using`?
16. **Macros and namespaces.** No new macro and no `using namespace` outside a literal namespace in a `.cpp` or function?
17. **Errors.** Are recoverable errors values? Does an exception appear only at a process boundary? Does code that links LLVM neither throw nor use RTTI?
18. **Names.** Do names follow the naming table, with `auto` only where the type is obvious?
19. **Includes.** Does every file include what it uses and nothing else, in the project, third-party, standard order?
20. **Tests.** Does each behavior change have a test that failed first, and does the test file follow the same rules?

## Verified on 13 December 2026

Windows 11 x86-64 with the [local toolchain](architecture.md#verified-local-toolchain): MSVC `cl` 19.51.36256 (toolset 14.51), `clang-cl` and clang-format and clang-tidy 23.1.7, MinGW `g++` 15.2.0.

- `corpus_lint_test` built with no warning and passed under `cl` (also at `/O2` with `/D_MSVC_STL_HARDENING=1`, and as a Debug build with `/MDd /Od`), `clang-cl` (also at `/O2`), `g++` (`-O0`, `-O2`, `-O3`, and `-O2 -D_GLIBCXX_ASSERTIONS`) and `clang++` (`-O2`), each with the sets above.
- The `corpus_lint` command line gave the same output and exit code as the version before this change on all 30 fixture directories, with each of the three registries (90 runs), and on the real corpus as it stood at the time. With stdout and stderr redirected to files, the new tool's output was byte-identical to the previous version's on those runs and on the usage and unreadable-input cases, under `cl`, `clang-cl` and `g++`. Console output of non-UTF-8 paths on Windows was not tested: `std::println` transcodes when stdout is a console, so only piped output is claimed to be identical.
- On 13 December 2026, `corpus_lint.cpp` and `corpus_lint_test.cpp`, the checker's two C++ files at that date, were clang-format clean and clang-tidy clean. Later C++ is checked by the [Tooling gate](#tooling-gate), not by this record.
- No measurement is claimed: build times and run times were not recorded or compared.
