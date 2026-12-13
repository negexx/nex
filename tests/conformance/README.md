# Conformance corpus

Status: slice 1, step 1. The corpus programs are not written yet. Slice 1 step 5 adds `pass/` and `fail/`. The checker validates the corpus format only. No Nex compiler exists, so no compiler has checked any program in this corpus.

- Format: [conformance-corpus.md](../../docs/contracts/conformance-corpus.md)
- Diagnostic codes: [diagnostic-codes.md](../../docs/contracts/diagnostic-codes.md)
- Checker: `tools/corpus_lint.cpp`. Its test: `tools/corpus_lint_test.cpp`. Fixtures: `tools/fixtures/`.

## Hand build until slice 2

Slice 2 replaces these commands with CMake and CTest. Run them from the repository root, in a shell where the MSVC environment is set up (a Developer Command Prompt, or a shell after `vcvars64.bat` has run).

Build and run the test with MSVC:

```bat
if not exist build\conformance mkdir build\conformance
cl /nologo /std:c++latest /EHsc /W4 /WX /permissive- /MD /Fo:build\conformance\ /Fe:build\conformance\corpus_lint_test.exe tests\conformance\tools\corpus_lint_test.cpp
build\conformance\corpus_lint_test.exe
```

Build and run the test with clang-cl. Put the LLVM `bin` directory on PATH first.

```bat
clang-cl /nologo /std:c++latest /EHsc /W4 /WX /MD /Fo:build\conformance\ /Fe:build\conformance\corpus_lint_test_clang.exe tests\conformance\tools\corpus_lint_test.cpp
build\conformance\corpus_lint_test_clang.exe
```

Build the checker and run it on a corpus:

```bat
cl /nologo /std:c++latest /EHsc /W4 /WX /permissive- /MD /Fo:build\conformance\ /Fe:build\conformance\corpus_lint.exe tests\conformance\tools\corpus_lint.cpp
build\conformance\corpus_lint.exe tests\conformance docs\contracts\diagnostic-codes.md
```

Exit 0 means the corpus is clean. Exit 1 means there are problems, the arguments are wrong, or an input cannot be read. Until slice 1 step 5 adds `pass/`, `fail/` and `coverage.txt`, the command exits 1 and reports the missing parts.

MinGW g++ 15 can also build the test as a third compiler check:

```sh
mkdir -p build/conformance
g++ -std=c++23 -Wall -Wextra -Werror -o build/conformance/corpus_lint_test tests/conformance/tools/corpus_lint_test.cpp
build/conformance/corpus_lint_test
```

Notes:

- The test finds its fixtures next to its source file, so run it from the repository root.
- Files under `tools/fixtures/` keep their exact bytes (`.gitattributes` marks them `-text`), so the CRLF fixture stays CRLF in the repository.
- `build/` is git-ignored.
