# Slice 1 corpus_lint refactor

Standard mode. Branch `ultraflow/corpus-lint` from `main` at `33a8238`. Scope is the checker, its test, their shared implementation and this ledger.

## Audit before changes

Line numbers refer to the baseline under `tests/conformance/tools/`. The project permits small literals and two documented suppressions. Neither is required. The stricter task rules can be met without changing the contract or ADR.

| Location | Finding |
|---|---|
| corpus_lint.cpp:46–47, 97–103, 447–453, 463–482 | Directive values, parsed codes and paths copy text already owned by the loaded sources. The registry needs owned keys but lookup can borrow. |
| corpus_lint.cpp:60, 207–208 | The count accessor can be constexpr. The numbering view borrows a vector by reference and can use a span. |
| corpus_lint.cpp:76, 357–381, 671–672 | No reader uses Case::shown. The call copies a display path, and the single-file path is stored twice. |
| corpus_lint.cpp:121–131, 134–142, 395 | ID and name predicates repeat the same character set. Code width and registry field offsets are repeated across recognition and extraction. The canonical example permits the literals. Deriving positions from the grammar avoids drift. |
| corpus_lint.cpp:145, 168–188, 461, 550, 568 | The prefix comment repeats the predicate. Tokenization allocates vectors for two short fixed grammars and every comma list. Preserve blank runs and empty fields. |
| corpus_lint.cpp:214–234 | The file reader invents a -1 size sentinel and repeats the read failure message. Preserve bad streams, short reads and the exception boundary. |
| corpus_lint.cpp:274–300, 308–351, 638–645, 670–672 | Top-level sorting repeatedly converts paths to UTF-8. Directory sources are sorted again after filtering an ordered list. A set allocates nodes for three possible revisions. The name check returns true on success despite its negative name. |
| corpus_lint.cpp:395–399, 559 | Insertion results use second directly. Registry insertion copies the extracted code. |
| corpus_lint.cpp:436–439, 488–490, 498–542, 545–547, 575–576, 604–630 | Redundant narration, short case parameter names, vector-specific borrowing and passing a whole case or directive for a single field. Expectation validation mixes outcome and location checks. Repeated expect and runs directives use the same reporting loop. |
| corpus_lint.cpp:648–651, 703 and corpus_lint_test.cpp:4–6 | The external entry point and direct inclusion of a .cpp use the two documented NOLINTs and a conditional main. A private implementation header can keep both single-source builds and the in-process tests. |
| corpus_lint.cpp:659–683, 723–728 | A boolean loop branches twice for counts. CLI argument conversion allocates a vector to pass two paths. |
| corpus_lint_test.cpp:26–33, 101–133, 147, 153–160 | Vector and string reference parameters, stream and line copies, repeated str() calls and unchecked npos + 1 in the test comparator. |
| corpus_lint_test.cpp:45–56, 75–79, 176 | Scratch cleanup uses C output. Keep cleanup nonthrowing. The write comment restates the code. The failure count can be constexpr. |
| corpus_lint_test.cpp:182–410, especially 196–254, 309–315, 381, 386 | One runner combines fixtures, filesystem setup, reads and CLI checks. Repeated exact-output boilerplate, redundant unchecked back() checks, an arbitrary byte count and an owned usage literal. |

The file-level diagnostic line 1, argument counts, grammar cardinalities and literal expected results express the contract. The decimal base in the digit fold expresses decimal arithmetic. There is no need for polymorphism, custom allocation, branch hints or a new error protocol.

## Test first

The additional checks ran on the unchanged checker with MSVC 19.51 and STL hardening before the production edits. The scratch corpus exercises repeated directives and duplicate registry rows in order, near-miss registry rows, tabs, a missing description, empty comma fields, a colon inside a path, line zero and a capped decimal. Separate malformed expect and runs inputs cover incorrect arity and non-digits. No tracked fixture changed.

```text
corpus_lint_test.cpp
corpus_lint_test: all checks passed
```

## Review by standard

| Standard | Review result |
|---|---|
| Language and portability | The three Windows compilers built both programs with C++23 and the README warning sets. MSVC used the installed 14.51 toolset explicitly. The existing print and format facilities link on MinGW with the documented static libraries and -lstdc++exp. No vendor extensions or deprecated APIs added. |
| Ownership and lifetime | Value types use the Rule of Zero. Source lines own the text throughout validation. Directives and parsed fields borrow those lines. Registry keys remain owned. No manual memory management. The existing test-only TempDir resource guard needs a destructor and deleted copy/move operations to remove its unique directory on every exit. Both removal and error reporting are guarded against exceptions. |
| Modern C++ | constexpr and noexcept mark bounded parsing. Existing scoped enums and optional results carry the grammar. Required results are nodiscard. Spans borrow sequences, and projections sort UTF-8 paths once. No new failure type is needed because recoverable problems already go to Report. Unreadable inputs retain their tested runtime errors. |
| Architecture | The private header shares the implementation between the two one-source builds. Inline definitions in the corpus_lint namespace avoid duplicate definitions. No separate library, build edits, global mutable state or new flags. The two directory iterators share one ordering function. Layout state has three flags and expectation location checks have one owner. Tests are grouped by behavior. |
| Code quality | Code widths derive from the prefix and digit count. The conditional main, .cpp inclusion and both NOLINTs are gone. The only pragma is the header guard required by cpp-style. No diagnostic settings changed. Test output comparisons borrow the stream buffer and check the ending safely. |
| C++11 through C++23 | Moves and range-for handle owned entries. The cap uses digit separators. Structured bindings and string views avoid temporary fields. Concepts constrain directory ranges. Designated initializers, spans and source_location make data and call sites explicit. C++23 zip, fold_left, optional::transform and println serve existing operations. There are no overload pairs, ownership graphs, casts between representations or exhaustive switches requiring additional facilities. |
| Checks and limitations | The strict builds, format, tidy and tests below ran on Windows. MinGW skipped symlinks. MSVC and clang-cl exercised them. The comparison captures redirected streams. Linux and interactive console encoding were not verified. This is format validation only. |

## Windows verification

MSVC 19.51.36256, clang-cl 23.1.7 and MinGW g++ 15.2.0. The baseline executables were built from 33a8238 before editing. The final run used the same compiler-specific flags for the checkers and enabled the README hardening definitions for the tests. The build harness prints the command and the final line from each real-corpus run.

Each old/new pair received identical arguments. The harness compared the entire stdout and stderr as bytes and the process return code. For each compiler it used every fixture directory with registry.md, registry-bom.md and registry-duplicate.md, the real corpus with diagnostic-codes.md, and six errors covering zero, one or three arguments, a missing corpus, a missing registry and a directory as registry.

```text
cl /nologo /std:c++23preview /EHsc /MD /D_MSVC_STL_HARDENING=1 /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /w14062 /w14242 /w14263 /w14265 /w14287 /w14296 /w14311 /w14365 /w14555 /w14619 /w14668 /Fo:build\conformance\cl-new-corpus_lint_test.obj /Fe:build\conformance\cl-new-corpus_lint_test.exe tests\conformance\tools\corpus_lint_test.cpp
corpus_lint_test.cpp
corpus_lint_test: all checks passed
cl /nologo /std:c++23preview /EHsc /MD /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /w14062 /w14242 /w14263 /w14265 /w14287 /w14296 /w14311 /w14365 /w14555 /w14619 /w14668 /Fo:build\conformance\cl-new-corpus_lint.obj /Fe:build\conformance\cl-new-corpus_lint.exe tests\conformance\tools\corpus_lint.cpp
corpus_lint.cpp
corpus_lint: ok (37 pass, 69 fail, 105 manifest entries)
clang-cl /nologo /std:c++23preview /EHsc /MD /D_MSVC_STL_HARDENING=1 /W4 /WX /permissive- /Zc:__cplusplus /utf-8 -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-qual -Wextra-semi /Fo:build\conformance\clang-cl-new-corpus_lint_test.obj /Fe:build\conformance\clang-cl-new-corpus_lint_test.exe tests\conformance\tools\corpus_lint_test.cpp
corpus_lint_test: all checks passed
clang-cl /nologo /std:c++23preview /EHsc /MD /W4 /WX /permissive- /Zc:__cplusplus /utf-8 -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-qual -Wextra-semi /Fo:build\conformance\clang-cl-new-corpus_lint.obj /Fe:build\conformance\clang-cl-new-corpus_lint.exe tests\conformance\tools\corpus_lint.cpp
corpus_lint: ok (37 pass, 69 fail, 105 manifest entries)
g++ -std=c++23 -D_GLIBCXX_ASSERTIONS -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-align=strict -Wcast-qual -Wextra-semi -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op -Werror -o build\conformance\gcc-new-corpus_lint_test.exe tests/conformance/tools/corpus_lint_test.cpp -static-libstdc++ -static-libgcc -lstdc++exp
corpus_lint_test: skipped the symbolic link check: Function not implemented
corpus_lint_test: all checks passed
g++ -std=c++23 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-align=strict -Wcast-qual -Wextra-semi -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op -Werror -o build\conformance\gcc-new-corpus_lint.exe tests/conformance/tools/corpus_lint.cpp -static-libstdc++ -static-libgcc -lstdc++exp
corpus_lint: ok (37 pass, 69 fail, 105 manifest entries)
32 fixtures x 3 registries + 1 corpus + 6 CLI errors
cl 0 corpus_lint: ok (37 pass, 69 fail, 105 manifest entries) 4817 bytes 0 stderr bytes
cl: 103 comparisons, 0 differences (exit code, stdout bytes, stderr bytes)
clang-cl 0 corpus_lint: ok (37 pass, 69 fail, 105 manifest entries) 4817 bytes 0 stderr bytes
clang-cl: 103 comparisons, 0 differences (exit code, stdout bytes, stderr bytes)
gcc 0 corpus_lint: ok (37 pass, 69 fail, 105 manifest entries) 4817 bytes 0 stderr bytes
gcc: 103 comparisons, 0 differences (exit code, stdout bytes, stderr bytes)
```

The repository formatter ran in place and then with `--dry-run --Werror`. Tidy used `-- --driver-mode=cl /std:c++23preview /EHsc /Zc:__cplusplus` with the MSVC 14.51 environment. All warnings in the final tally came from non-user code.

```text
clang-format version 23.1.7 (https://github.com/llvm/llvm-project 6532c21545b74e8dbc62183785d397da73e2442e)
LLVM (http://llvm.org/):
  LLVM version 23.1.7
  Optimized build.
clang-format exit 0
[1/3] Processing file tests\conformance\tools\corpus_lint.cpp.
5241 warnings generated.
[2/3] Processing file tests\conformance\tools\corpus_lint_test.cpp.
10486 warnings generated.
[3/3] Processing file tests\conformance\tools\corpus_lint.hpp.
15727 warnings generated.
Suppressed 15727 warnings (15727 in non-user code).
Use -header-filter=.* or leave it as default to display errors from all non-system headers. Use -system-headers to display errors from system headers as well.
clang-tidy exit 0
```

## Before and after benchmarks

Windows 11 x64, AMD Ryzen 5 5600. The baseline came from `git show 33a8238:tests/conformance/tools/corpus_lint.cpp`. Both versions used the same strict checker flags as above with `/O2` for MSVC and clang-cl or `-O2` for MinGW. Each process checked `tests/conformance` with `docs/contracts/diagnostic-codes.md`. These measurements concern the corpus format checker only.

Each compiler ran 10 warmup pairs followed by 120 measured pairs. The harness shuffled the compiler order each round and balanced which version ran first. Wall time covers process launch through exit and capture of the two output streams. After timing, the harness read Windows process peak working set and peak commit counters. Each memory figure below is the median of the per-process peaks in KiB. These counters include runtime overhead and do not count individual heap allocations.

| Compiler | Median ms before → after | Median change | 95% interval | p95 ms before → after | Peak working set KiB | Peak commit KiB |
|---|---|---|---|---|---|---|
| MSVC 19.51 | 46.77 → 45.54 | −2.62% | −5.96% to +0.86% | 57.35 → 55.84 | 4936 → 4912 | 866 → 868 |
| clang-cl 23.1.7 | 46.90 → 46.94 | +0.08% | −5.60% to +6.49% | 57.33 → 56.11 | 4940 → 4904 | 864 → 876 |
| MinGW g++ 15.2 | 49.09 → 49.22 | +0.27% | −3.05% to +2.49% | 64.00 → 62.89 | 5152 → 5084 | 1060 → 1024 |

The intervals come from 10,000 paired bootstrap resamples of the ratio of median times. All include zero change. There was no clear runtime gain. Peak working set fell by 24–68 KiB. Peak commit rose slightly under MSVC and clang-cl and fell under MinGW. These observations apply to this machine and workload with warmed caches.

```text
Reference output 4817 bytes, SHA-256 c176efc36375b7b43efbab7854a22858a255a3fdc6e999f6d3843a3846a53482
All 720 measured runs matched the original stdout, empty stderr and exit 0.
```

Raw data is local to the worktree in the ignored file `build/conformance/bench/measurements.csv`.

## Independent review and verification (14 December 2026)

A separate reviewer compared the checker before and after with its own harness, byte for byte on stdout, stderr and exit code: 8,200 randomly mutated copies of the corpus and fixtures (6,700 under g++ 15.2, 1,500 under MSVC 19.51), and about 49,000 generated files across the expect, covers and runs grammars, plus unreadable-input cases. No differences. An injected one-token fault was caught, so the harness can fail. The review found no blockers. Fixes taken from it: the invalid-expect list gains `NX1234 file:1 extra` (a removed check survived the old list), `run_cli` has a `requires std::constructible_from<fs::path, const Argument&>` clause, the header comment of `corpus_lint.cpp` states again that only unreadable input throws, and the contract, style and README text that named the removed `NOLINT`s, `CORPUS_LINT_NO_MAIN` and the single-file checker was updated. The `namespace fs` alias in the header was left in (harmless: it is private to the checker and its test).

The three files also build and pass under the CMake gate of slice 2 without any CMake change: `corpus_lint_test` and `corpus_lint_corpus` pass on clang-cl, MSVC cl and g++, `format-check` is clean on all three, and `tidy` is clean on clang-cl.
