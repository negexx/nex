# Plan: slice 1, language reference and conformance corpus

Mode: standard. Branch `ultraflow/slice-1`. Tracker: `docs/backlog.md` #2.
Spec: the approved spec in the backlog #2 note and `docs/specs/2026-12-12-nex-master-plan.md` (slice 1). Source of truth for the language: `Nex.md`, `docs/language/reference.md`, `docs/language/features.md`, `docs/decisions/0003-language-surface.md`.

Rules for every step: keep `Nex.md` labels (Core commitment, Prototype hypothesis, Later out of scope). No compiler code and no root `CMakeLists.txt`. Never claim a compiler checked the corpus or any measurement. Nex source accepts LF and CRLF. This checkout converts to CRLF (`core.autocrlf=true`), so every tool must accept both. One commit per step.

## Shared decisions (rulings made while planning)

**Diagnostic code scheme (ADR 0004).** `NX` plus four digits, `NXppnn`: `pp` is the phase group, `nn` is 00 to 99 within it. Never reuse a code. A retired code stays in the registry. Groups: 00 driver and source input, 01 lexical and syntax, 02 ownership and borrowing (`NX0201` pinned: cannot mutate or invalidate an owner while a view of it is live), 03 names and modules, 04 types, 05 errors and results, 06 generics and constraints, 07 constants and compile-time, 08 attributes and foreign layout, 09 tests. The number says which part of the language, not the pipeline order. Registry: `docs/contracts/diagnostic-codes.md`, one table row per code.

**Corpus format (`docs/contracts/conformance-corpus.md`).**

- Root `tests/conformance/`: `pass/`, `fail/`, `coverage.txt`, `README.md`, `tools/`. A runner scans only `pass/` and `fail/` under the root, never `tools/fixtures/`.
- A case is `<name>.nex` directly in `pass/` or `fail/`, or a directory `<name>/` holding `src/**/*.nex` (one revision) or `rev1/src/...`, `rev2/src/...` (revisions). The case id is its path below `pass/` or `fail/`.
- The header file is the case file, or for a directory the first `.nex` file in byte-wise sorted relative path order. Its leading consecutive lines starting `//! ` are the header. A later `//! ` line in any file is an error.
- Keys: `expect:` exactly once; `covers:` at least once, each line a comma-separated list of manifest ids; `runs: slice N` optional, `pass/` only, N a positive integer. Unknown keys are errors.
- `expect: ok` for `pass/`. `expect: NXnnnn line N` for a single-file `fail/` case. `expect: NXnnnn <path>:N` for a directory case, `<path>` relative to the case directory with `/`. `N` is a physical line of the file, from 1 to its line count (a final line without a newline counts, a trailing newline adds none), header lines included.
- `coverage.txt`: one `<id> <description>` per line, `#` lines and blank lines ignored. An id matches `[a-z][a-z0-9_.-]*` and is unique. Every id needs at least one covering program. Every `covers:` id must exist.
- Registry: a line matching `^\| (NX[0-9]{4}) \|` registers a code. A duplicate row is an error.
- Tool: `corpus_lint <conformance-dir> <registry>`. Exit 0 when clean, 1 otherwise (usage errors too). Each problem is a line `path:line: [id] message` with `path` relative to the conformance dir using `/`; file-level problems use line 1. Ids: `bad-layout`, `bad-header`, `late-header`, `missing-expect`, `missing-covers`, `bad-expect`, `bad-runs`, `pass-not-ok`, `fail-needs-code`, `unregistered-code`, `bad-path`, `line-out-of-range`, `unknown-cover`, `duplicate-id`, `uncovered-entry`, `registry`. A failing run ends with `corpus_lint: N problem(s)`. A clean run prints one line `covered <id>: <n> program(s)` per manifest entry, then `corpus_lint: ok (<p> pass, <f> fail, <m> manifest entries)`.

**Statement continuation (ADR 0005, decided here, written in step 2).** A newline ends a complete statement. It does not end one inside `(`, `[`, after a binary operator, `,`, `.`, `->`, `=>`, `=`, `:` or `from`, or before a line whose first token is `.` and which is not a match arm. A line starting with `.` inside a `match` body begins an arm, except directly after `=>`, where the `=>` continuation rule wins.

**Origin clause (ADR 0006, decided here, written in step 2).** `from` names exactly one parameter. A method may write `from self`. The named parameter must be `read` or `edit` and contain borrowable storage. A `take` or `Copy` scalar parameter is an error. `from` on a result with no borrowed content is an error. Without `from`, the result inherits the single eligible parameter. Two or more eligible parameters with a view-bearing result require `from`. Zero eligible parameters is allowed only when every return path returns static data. A `ViewMut` result needs an `edit` origin. Error types hold no views. The origin covers the view inside `Option` and `Result`. Several sources are not allowed in the first version.

## Steps

### Step 1: corpus formats and `corpus_lint`, test-first
Complexity: normal. Files: `docs/contracts/conformance-corpus.md`, `docs/contracts/diagnostic-codes.md` (scheme and `NX0201` row only; more codes come in step 4), `tests/conformance/tools/corpus_lint.cpp`, `corpus_lint_test.cpp`, `fixtures/**`, `tests/conformance/README.md`, `.gitignore` (add `build/`).
Interface: `int corpus_lint_run(const std::filesystem::path& conformance, const std::filesystem::path& registry, std::ostream& out)`. `main` is compiled out when `CORPUS_LINT_NO_MAIN` is defined, and the test does `#define CORPUS_LINT_NO_MAIN` then `#include "corpus_lint.cpp"`. Single file, C++23, standard library only.
Order: write fixtures and `corpus_lint_test.cpp` first, build and run it to see it fail, then write the tool. Fixtures: one clean corpus, a CRLF variant, a multi-file `path:line` case, and one fixture per failure id above that can be triggered. The test checks exit code and the set of ids and lines.
Check: build and run `corpus_lint_test` with MSVC `cl` and `clang-cl` (dynamic release CRT, `/std:c++latest`, `/W4 /WX`; this was the step 1 check, step 4c later replaced the flags with the strict sets in `docs/contracts/cpp-style.md`) through a `cmd.exe /d /c` batch that calls `vcvars64.bat` (see the memory note and `docs/architecture.md#verified-local-toolchain`). Put the documented commands in `tests/conformance/README.md` with no user-specific paths. Test exit 0.

### Step 2: full grammar
Complexity: high. File: `docs/language/reference.md` (replace the "Grammar excerpt" section). Write ADR 0005 and 0006 text for the rulings above in `docs/decisions/`. Full EBNF in two parts: lexical (tokens, keywords and reserved words including reserved Later words, literals with digit separators and binary and hex forms, strings, comments, newline handling) and syntactic (module, imports, declarations, types, generics and constraints, statements, expressions with a precedence table, patterns, test blocks, attributes `@repr(C)` and `@export(C)` named only). In scope: Core plus the Prototype forms named in the spec (`min` generics, `match`, `for`, `test`, `from`, `?`, `_ =`, `throws`). Later features appear only in the reserved-word list. Add accept and reject examples per construct.
Check: every production is defined, there is no left-recursive production that is not marked as handled by precedence, and each `Nex.md` example parses by hand against the grammar (record the hand derivation in the review notes).

### Step 3: semantic sections and stub appendix
Complexity: high. File: `docs/language/reference.md`. Fill the Core sections for ownership forms (`read`, `edit`, `take`, `Copy`, implicit transfer, use after move, branch merges), views and origins (formation, subviews, `from`, escape from locals, whole-owner conflicts, last use), errors and results (`throws`, `?`, `throw`, `catch`, `_ =`, discarded results) and traps (overflow, bounds, `assert`). Add an appendix of signature-only stubs the corpus assumes: `View`, `ViewMut`, `Buffer`, `File`, `IoError`, `AllocError`, `Option`, `Result`, `expect`, `print`, plus whichever core methods programs call (`len`, `clear`, `try_reserve`, `push_reserved`, `close`, `open`). Every rule a corpus program depends on gets a stable heading and an example.
Check: each section is checked against `Nex.md` text; no rule contradicts it.

### Step 4: ADRs for ambiguities and the diagnostic registry
Complexity: medium. Files: `docs/decisions/0004-diagnostic-codes.md` and any further ADR for an ambiguity found in steps 2 and 3 (numbered from 0007), `docs/contracts/diagnostic-codes.md` (add the codes the corpus needs, with phase group, one-line meaning and the reference section that defines the rule).
Check: every ambiguity recorded in the ledger from steps 2 and 3 has an ADR; the registry has no duplicate row.

### Step 4c: C++ coding standard and tooling (added at the user's request)
Complexity: high. Files: `docs/contracts/cpp-style.md`, `docs/decisions/0008-cpp-coding-standard.md`, `.clang-format`, `.clang-tidy`, `.editorconfig`, `.gitattributes`, `.claude/rules/cpp.md`, `.claude/CLAUDE.md` (pointer line), `tests/conformance/README.md` (strict build commands), `tests/conformance/tools/corpus_lint.cpp` and `corpus_lint_test.cpp` (behaviour-preserving refactor to the standard). The standard uses the best features of C++11 to C++23 for readability, makes warnings strict and errors, and rules out performance tricks in tooling code.
Check: both tool files build with zero warnings under `cl`, `clang-cl` and `g++` with the strict sets; `corpus_lint_test` passes; `clang-format --dry-run --Werror` and `clang-tidy` with the repo config exit 0; a differential run of the old and new `corpus_lint` over the fixtures shows no difference.

### Step 5: corpus and manifest
Complexity: high. Files: `tests/conformance/pass/**`, `tests/conformance/fail/**`, `tests/conformance/coverage.txt`. `coverage.txt` lists every program example in `Nex.md` (`payload` function, `payload` tests, `inspect` rejected, `inspect` fixed, `Counter` and `main`, `display_code`, `append_marker`, `min`, `add` hot loop; omit the C declaration `nex_payload_size`) and all 7 "Correctness before speed" rows (`row.1` to `row.7`). Rows 1 to 4 become `pass/` and `fail/` programs with the listed outcome. Rows 5 to 7 get `pass/` programs with `//! runs: slice 9`, `//! runs: slice 12` and `//! runs: slice 14` (row 7 as a two-revision directory). Add `fail/` programs for further rules the reference states: use after move, mismatched nominal types, non-exhaustive `match`, discarded result, private item use across modules, a type without ordering passed to `min`. Each program declares its expected code and line; programs must rely only on the reference and its stub appendix.
Check: `corpus_lint <tests/conformance> docs/contracts/diagnostic-codes.md` exits 0 and reports every manifest id covered.

### Step 6: blind review
Complexity: reviewer. A reviewer agent receives only `docs/language/reference.md` and a copy of the corpus with every `//!` header removed (made by script into the scratchpad). It predicts accept or reject and, for rejects, the line and a reason, for every program. Record the predictions in `docs/reviews/slice-1-corpus-prediction.md`, then compare with the headers. Every disagreement is either a corpus fix or a reference fix, recorded in the ledger.
Check: the notes cover every program and every disagreement is resolved.

### Step 7: project pointer and final check
Complexity: normal. File: `.claude/CLAUDE.md` gets a corpus pointer (`tests/conformance/`, `docs/contracts/conformance-corpus.md`, `docs/contracts/diagnostic-codes.md`) and a corpus-lint command; keep it under 200 lines. Update the master plan slice 1 checkbox lines to done only with evidence.
Check: link check over all markdown, `corpus_lint` run, `corpus_lint_test` run, `wc -l .claude/CLAUDE.md`.

### Step 8: branch review before ship
Complexity: reviewer (external). Added at the user's request; standard mode does not run it by default. After step 7, send the spec, this plan and `git diff <merge-base>...HEAD` to GPT-6.3 Astra at high effort through codex in the read-only sandbox, using the same invocation the `branch-reviewer` wrapper builds (`codex exec -m gpt-6.3-astra --sandbox read-only --ephemeral -c model_reasoning_effort=high -`) with the model id swapped. The ultraflow config has no per-project override, so the plugin's `config/models.json` (still `gpt-6.2-sol`) is left unchanged. Verify each finding against the code before acting. Blockers and majors go to one implementer pass; minors go to the ledger. Ship only when the user asks.
Check: the review output is saved in the notes folder or the ledger, and each finding is fixed, rejected with evidence or recorded.
