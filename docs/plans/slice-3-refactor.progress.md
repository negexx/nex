# Ledger: plan docs/plans/slice-3-refactor.md

Base: `6662994` (branch `refactor/slice-3`). Plan approved by the user on 17 December 2026, committed as `db3c4fe`.

Evidence outside the repository, in `%USERPROFILE%\nex-slice3-refactor\`: `compare\` (input generator, probe, CLI runner, `run-compare.ps1`), `logs\`, and `baseline\` (a copy of the baseline logs and probes). The baseline checkout is `%USERPROFILE%\.codex\worktrees\slice-3-baseline\nex`; its MinGW toolchain is still under `%LOCALAPPDATA%\Temp\nex-6662994-slice3\toolchain`.

## Step 1: freeze the comparison

- Inputs: 5,484 files (231 corpus files, then generated: valid programs in LF and CRLF form, mutants, byte and token soups for seeds 1 to 1,000; edge cases; nesting at 255, 256 and 257; diagnostic counts around the limit; nested failures; families at three sizes).
- Compared, per input: every token, `LexStats`, `ParseStats`, every diagnostic field and order at the default limit and at 0, the full tree dump (in process); and the output and exit status of `nex_syntax_dump`, `nex check`, `--json` and `--max-errors=0` (by process).
- Controls on a 300-input subset, baseline against itself: identical. A changed token, diagnostic message, statistic, dump byte, stdout byte and exit status were each reported as a difference. No production code was changed for them.
- Full run, baseline against itself, `clang-cl-release`: identical (probe output 514,043,741 bytes, equal SHA-256; 27,420 command pairs, 0 differences).
- Slice 4's session builds in its own worktree at the same time. Timings are taken only when no other build process is running.

- Ruling: the full `tidy` target runs only in the closing gates; each step runs `clang-format` but no `clang-tidy`, not even on changed files — the user's instruction on 17 December 2026 — a finding that only the full run sees shows up at the end instead of in the step that caused it.

## Trials

Each entry names the hypothesis, the accepted revision it is compared with, and the outcome.

### L1: keyword lookup by length

- Hypothesis: comparing a name only with the words of its length lexes `valid100` faster than a linear search of 39 words. Compared with `6662994` (no compiler change before it).
- Equivalence case added first: `Lexer.ANameOfAnyLengthThatIsNoWordIsAName` (`39e326b`), passing against the linear search.
- Series 1 (lexing, ten alternating pairs; `logs\L1-timing-<preset>.txt`), median change of `valid100`: clang-cl -9.1% (ranges overlap, 4 pairs thrown away), MSVC -10.7% (apart), GCC -4.5% (overlap, 5 thrown away). Only one preset shows it outside the spread, so series 1 does not pass the rule. Worst other row: clang-cl `string` +19.7% (overlap).
- Ruling: run one independent series 2 of all nine rows on all three presets — the busy check missed `ctest`, so another session's tests may have run during series 1; it is fixed now — a repeat gives a second chance to pass, so both series are reported.
- Rule fixed before series 2 started: L1 passes only if series 2 by itself shows `valid100` lexing lower with ranges apart on at least two presets, and no row is higher with ranges apart in series 2. A row whose median is higher by more than 5% in both series counts as slower lexing as well.
- Series 2 (`logs\L1-timing2-<preset>.txt`), `valid100`: clang-cl -8.3% (overlap), MSVC -10.8% (apart), GCC -8.2% (overlap). `string` on clang-cl: +19.8% with ranges apart, after +19.7% in series 1. Faster with ranges apart: `capped` and `unlimited` on all three; `valid1`, `valid100` and `comment` on MSVC.
- Counts (`logs\L1-count-<preset>.txt`): tokens, allocations, bytes, peaks, nodes, cursor steps and diagnostics equal on all nine rows and three presets.
- **Rejected.** `valid100` is outside the spread on one preset, not two, and `string` lexes slower on clang-cl. `string` holds no word, so the likely cause is code placement, which was not checked. The change is in `logs\L1-rejected.patch`; `lexer.cpp` is back to `6662994`. The equivalence test stays.

### L2: reserve the token vector from the observed density

- Candidate (`logs\L2-rejected.patch`, compared with `6662994`): at a growth point with 4,096 tokens or more, `reserve(min(estimate × 17/16, 4 × size))`, the estimate from the bytes consumed so far.
- Counts (`logs\L2-count.txt`, lexing only, baseline → candidate):

| Input | Library | Allocations | Peak bytes |
|---|---|---|---|
| `valid100` | MSVC | 50 → 35 | 807,209,526 → 664,160,118 |
| `valid100` | libstdc++ | 30 → 24 | 603,979,904 → 600,295,556 |
| 22,000 dense tokens, then a 10 MiB comment | MSVC | 26 → 24 | 546,282 → 1,294,878 |
| 22,000 dense tokens, then a 10 MiB comment | libstdc++ | 16 → 15 | 589,824 → 983,040 |

- **Rejected.** The sparse peak rises on both libraries. The other sparse shapes, the timings and the working set were not run: one failing shape is enough.
- The rule cannot be met by any estimator of this kind, so no second candidate was tried. Fewer growth allocations needs a reservation above the library's next step somewhere. An input that is the same up to that point and then holds only a comment gets the larger buffer for one more token, and without a prescan the lexer cannot tell the two apart.
- `lexer.cpp` is back to `6662994`.

## Step 3: profile (compiler sources equal to `6662994`)

- Builds: each Release preset into `profile\build-<preset>` with debug information added (`/Z7` and `/DEBUG /OPT:REF /OPT:ICF`, or `-g`). The measured binaries are untouched.
- CPU tool: `profile\sampler.cpp`, which suspends the main thread about once a millisecond and reads the instruction pointer; names by `llvm-symbolizer`. Self time only. Logs: `logs\profile-cpu.txt`. 10,400 to 26,800 samples per input and preset; median phase times with and without the sampler are within each other's spread.
- Missing attribution: samples in runtime DLLs and `ntdll` (20 to 32% of all samples) are not charged to a caller, and the shares include the generation of the input.
- CPU, `valid100`: the lexer dominates, also inside `parse`. clang-cl and GCC inline most of it into `lex_into` and `Lexer::emit` (together 43 to 61% of all samples when lexing, 26 to 33% when parsing); MSVC shows `scan_one`, `scan_word`, `emit` and `scan_punctuation`. In the parser the largest function is `parse_unary` (6 to 7%, clang-cl and GCC). Uncapped errors: diagnostic construction and moves, `std::format` and `SyntaxTree::mark` appear; recovery was not tuned.
- Memory tool: `profile\memprobe.cpp`, its own `operator new`, keeping the call stack of each block of 32 KiB or more and the set held at the peak. Its peaks and live bytes equal the counting allocator's. Logs: `logs\profile-memory.txt`.
- Lexing `valid100` peaks in token vector growth: on MSVC's library the old buffer (322,883,763 B) and the new one (484,325,619 B) together.
- Parsing peaks while an arena doubles, with the whole token vector held. `valid100`: the `ExprNode` arena (old 301,989,888 B, new 603,979,776 B). `arguments`: `ExprNode`; `nest`: `TypeNode`. Uncapped errors: the diagnostic vector grows while about 8 MiB of tokens are held.
- Parser scratch stacks hold little at the peak: 73 KB of 2.33 MB on `arguments`, nothing above 32 KiB elsewhere.
- For step 7: the peaks fall during parsing, before the last use of the tokens, on `valid100` and on uncapped errors, so M3 is expected to be skipped.
- Outside the listed trials: `Lexer::remember` rotates its four-token history with `std::ranges::rotate` for every token, and `__std_rotate` is 4 to 6% of all samples on clang-cl and MSVC. Not tried; a follow-up with its own hypothesis and pass rule.
