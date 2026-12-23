# Conformance corpus

Status: slice 1. The corpus holds 151 programs under `pass/` and `fail/`, and `coverage.txt` lists the manifest. The checker `corpus_lint` validates the corpus format only. `nex check` also runs on every case (the `nex_corpus_*` tests) and checks its syntax, its names and, since slice 5, its types, results and required constants, since slice 6 its constraints and conformances, and since slice 8 its moves (NX0203, NX0210 and NX0211), its mutable places (NX0207), its view and origin rules (NX0205, NX0206 and NX0208, and the origins that NX0603 compares) and, inside one function, its loans and view lifetimes (NX0201, NX0202, NX0203 under a loan, NX0204 and NX0209). A case whose ownership code is not given yet is on the pending list (`tests/e2e/corpus_pending.cmake`) and is only shown to be clean. Not checked yet: a loan that comes through the result of a call, and a call that stores a view. One case is pending for the first, until part 3b. There is no working Nex compiler.

- Format: [conformance-corpus.md](../../docs/contracts/conformance-corpus.md)
- Diagnostic codes: [diagnostic-codes.md](../../docs/contracts/diagnostic-codes.md)
- Checker: `tools/corpus_lint.cpp` (entry point) and `tools/corpus_lint.hpp` (shared implementation, not built on its own). Its test: `tools/corpus_lint_test.cpp`. Fixtures: `tools/fixtures/`.

## How the corpus tests are checked

`tests/e2e/run_corpus_case.cmake` runs one case (one `nex_corpus_<id>` test per case, 151 in all) and requires the exact diagnostic, severity `error` included, a clean document everywhere else, byte-identical repeated runs, and a tree printed by `nex_syntax_dump` for every file. Its controls are the 56 `nex_runner_*` tests: 12 in which the runner accepts the faithful double and the real tools on each of five fixture cases (`tests/e2e/fixtures/corpus`), and the real tools on one type error (`fixtures/corpus_types`) and on one pending case (`fixtures/corpus_pending`), and 44 negative controls. Three show that a type code that is not given, an ownership code that is not given and a pending case with a diagnostic fail the runner. The other 41 run the runner on the five cases with `nex_corpus_double` in place of the tools, with one fault each (a warning or a note instead of an error, missing or extra diagnostics, a wrong code, file, line or exit status, a range where NX0306 has none, invalid, empty or `{}` JSON, unexpected stderr, nondeterministic output, a dump that prints nothing), and `expect_failure.cmake` requires exit status 1 and the message of that fault. The faithful double and the real tools pass the same fixtures. NX0306 has no line, so it is expected at a path alone: one error, at that path, with a null range.

Four more tests make sure that those tests are all there and all ran. `nex_corpus_count` checks 151 cases in 166 files. `nex_corpus_registered` asks `ctest --show-only=json-v1` for the registered tests and requires one test per case on the disk, running that case, no other test running it, none disabled or `WILL_FAIL`. `nex_corpus_setup` and `nex_corpus_executed` are the setup and the cleanup of the CTest fixture `nex_corpus`: each case test writes `ran.stamp` when its runs and dumps ended, and the cleanup requires a stamp of the right counts for every case on the disk. The 20 `nex_gate_*` tests are the negative controls of these checks, on the same fixtures.

So a run that selects some of the corpus tests (`ctest -R nex_corpus_pass_min_generic`) fails `nex_corpus_executed` on purpose: it is not a run of the corpus. Run `ctest -R nex_corpus` for the corpus alone. An empty selection fails through `noTestsAction: error` of the test presets. What the runner shows is what a clean or failing `nex check` document says. A pending case is only shown to be clean, as above.

## Hand build without CMake

The current build is CMake and CTest, which build and run this test and the checker. These commands are the standalone path, with no CMake. Run them from the repository root, in a shell where the MSVC environment is set up (a Developer Command Prompt, or a shell after `vcvars64.bat` has run).

The tool follows the [C++ coding standard](../../docs/contracts/cpp-style.md), so every build uses its strict warning set with warnings as errors, and the language level is C++23 with extensions off. MSVC 19.51 has no `/std:c++23`: use `/std:c++23preview`, because `/std:c++latest` selects the C++26 draft. The test commands also define the standard library's own checks: `_MSVC_STL_HARDENING=1` for the MSVC library, which defaults the macro to 0, and `_GLIBCXX_ASSERTIONS` for libstdc++. With them an out-of-range `operator[]` stops the program. Define both flag sets once per shell:

```bat
set MSVC_WARN=/W4 /WX /permissive- /Zc:__cplusplus /utf-8 /w14062 /w14242 /w14263 /w14265 /w14287 /w14296 /w14311 /w14365 /w14555 /w14619 /w14668
set CLANGCL_WARN=/W4 /WX /permissive- /Zc:__cplusplus /utf-8 -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-qual -Wextra-semi
```

Build and run the test with MSVC:

```bat
if not exist build\conformance mkdir build\conformance
cl /nologo /std:c++23preview /EHsc /MD /D_MSVC_STL_HARDENING=1 %MSVC_WARN% /Fo:build\conformance\ /Fe:build\conformance\corpus_lint_test.exe tests\conformance\tools\corpus_lint_test.cpp
build\conformance\corpus_lint_test.exe
```

Build and run the test with clang-cl. Put the LLVM `bin` directory on PATH first.

```bat
if not exist build\conformance mkdir build\conformance
clang-cl /nologo /std:c++23preview /EHsc /MD /D_MSVC_STL_HARDENING=1 %CLANGCL_WARN% /Fo:build\conformance\ /Fe:build\conformance\corpus_lint_test_clang.exe tests\conformance\tools\corpus_lint_test.cpp
build\conformance\corpus_lint_test_clang.exe
```

Build the checker and run it on a corpus:

```bat
if not exist build\conformance mkdir build\conformance
cl /nologo /std:c++23preview /EHsc /MD %MSVC_WARN% /Fo:build\conformance\ /Fe:build\conformance\corpus_lint.exe tests\conformance\tools\corpus_lint.cpp
build\conformance\corpus_lint.exe tests\conformance docs\contracts\diagnostic-codes.md
```

Exit 0 means the corpus is clean. Exit 1 means there are problems, the arguments are wrong, or an input cannot be read.

MinGW g++ 15 can also build the test as a third compiler check. It needs two extra link options: `-lstdc++exp` for `std::print`, and a static `libstdc++` so that a different `libstdc++-6.dll` earlier on PATH (Git Bash puts its own first) cannot be loaded by mistake. `-Wnull-dereference` is left out for GCC; see the warning section of the standard.

```sh
mkdir -p build/conformance
GCC_WARN="-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough -Wcast-align=strict -Wcast-qual -Wextra-semi -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op -Werror"
g++ -std=c++23 -D_GLIBCXX_ASSERTIONS $GCC_WARN -o build/conformance/corpus_lint_test tests/conformance/tools/corpus_lint_test.cpp -static-libstdc++ -static-libgcc -lstdc++exp
build/conformance/corpus_lint_test
```

## Format and tidy gate

`clang-format` is part of every C++ step; `clang-tidy` runs once, at the end of a change (the final task of a plan). `.clang-format` and `.clang-tidy` are at the repository root. The tools are clang-format and clang-tidy 23.1.7 from the LLVM `bin` directory. Both must report nothing.

```sh
clang-format --dry-run --Werror tests/conformance/tools/corpus_lint.cpp tests/conformance/tools/corpus_lint.hpp tests/conformance/tools/corpus_lint_test.cpp
```

clang-tidy needs the MSVC and Windows SDK header paths. Run it in the same shell where `vcvars64.bat` has run, so that `INCLUDE` is set, and pass the compile line after `--`. `--driver-mode=cl` makes clang-tidy parse it like a `clang-cl` command, and the options are the ones the builds above use. CMake exports a `compile_commands.json` for `clang-tidy -p` (since slice 2); this command passes the compile line instead.

```bat
clang-tidy tests\conformance\tools\corpus_lint.cpp tests\conformance\tools\corpus_lint.hpp tests\conformance\tools\corpus_lint_test.cpp -- --driver-mode=cl /std:c++23preview /EHsc /Zc:__cplusplus
```

A line `Suppressed N warnings` is normal: it counts diagnostics in system headers. The exit code is 0 only when nothing is reported, because `.clang-tidy` makes every warning an error. Git Bash rewrites arguments that start with `/` (it turns `cmd.exe /d /c` into `cmd.exe D:/ C:/`, which starts nothing useful). Run these commands from `cmd.exe`, or from Git Bash with `MSYS_NO_PATHCONV=1` set, through a batch file that calls `vcvars64.bat` first.

Notes:

- The test finds its fixtures next to its source file, so run it from the repository root.
- The test never writes into `tools/fixtures/`. It builds scratch corpora (a copy of `layout-cases` plus an empty case directory, and a copy of `clean` plus symbolic links) in a new directory under the system temporary directory and removes it at the end. If the system refuses to create symbolic links, the test prints `skipped the symbolic link check` and runs the rest. MinGW `g++` does this, and Windows needs Developer Mode or the symbolic link privilege.
- Files under `tools/fixtures/` keep their exact bytes (`.gitattributes` marks them `-text`, `.editorconfig` leaves them alone), so the CRLF fixture stays CRLF in the repository.
- `build/` is git-ignored.
