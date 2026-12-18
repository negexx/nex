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

## Step 4: separate the lexer (`S1`, lexer part)

- Word table and classifier moved unchanged to `detail/lexer_words.hpp`: `e6bf0dc`. `clang-cl-debug`: 1,146 passed and 1 skipped (1,147 with the L1 test). The keyword lookup experiment's table-copy check reads the new file.
- Line rules (pending break, bracket stack, match claims, catch history, continuation rules, rule R) as a class in `detail/lexer_lines.hpp`, called in the old order (`settle`, push of the nl, `add`, push of the token), so allocations happen in the same order. Output identical (5,484 inputs, 27,420 command pairs, both recovery settings), counts equal on all rows and presets.
- Series `S-lexer` (header class in `nex::detail`): `clang-cl` lexes `valid1` 8.8% slower (apart); repeat series (`logs\S-lexer-repeat-clang-cl-release.txt`): `capped` +9.7% and `unlimited` +16.0%, both apart. Confirmed slowdown.
- Cause (`-Rpass=inline`, `logs\inline-*.txt`): in the old lexer, `settle_line_break`, `track_brackets` and `remember` were folded into `emit` (single caller, internal linkage: costs -14,605 and -14,415 against a threshold of 250). As members of a class that other files could call they stayed calls on every token (costs 310 and 605). Vendor attributes are banned by the style contract, and `misc-anonymous-namespace-in-header` is on, so internal linkage cannot come from an anonymous namespace in the header.
- `S-lexer2`: `LineRules<User>` as a template, instantiated with the lexer's own private type, which gives the instantiation internal linkage. clang-cl folds `settle`, `add` and `track_brackets` into `emit` again. Output identical, counts equal, debug tests 1,147. Lexing, ten pairs (`logs\S-lexer2-timing-*.txt`), higher in the first series with ranges apart: clang-cl `capped` +6.9%; MSVC `valid1` +4.1%, `capped` +6.6%, `unlimited` +8.1%; GCC `capped` +11.7%. `valid100` +1.2%, +6.0% and +11.6% (the last two overlap; GCC had 7 pairs thrown away).
- Rule fixed before the next measurements: `S-lexer2` is repeated on `valid100`, `valid1`, `capped`, `unlimited` and `nest` on all three presets; a row higher with ranges apart in both series on a preset is a confirmed slowdown and rejects it. `S-lexer3` is the same rules as a class in `lexer.cpp` (anonymous namespace, no header), measured on all nine rows; a row higher with ranges apart is repeated once, and confirmed in both series rejects it. If both are rejected the line rules stay as at `6662994`. A variant that passes is committed alone; the plan's `lexer_lines.hpp` is kept only if `S-lexer2` passes.
- `S-lexer2` repeat (`logs\S-lexer2-repeat-*.txt`), higher with ranges apart in both series: MSVC `capped` (+6.6%, +8.6%) and `unlimited` (+8.1%, +8.1%, the first overlapping in the other direction on `valid1`); GCC `capped` (+11.7%, +9.7%); clang-cl `unlimited` +6.6% (overlap) then +5.5% (apart). Confirmed slowdown on MSVC and GCC by the rule above: **rejected**.
- `S-lexer3` (the class in `lexer.cpp`, `logs\S-lexer3-rejected.patch`; debug tests 1,147; output identical; counts equal): first series, higher with ranges apart: GCC `capped` +9.9% and `unlimited` +10.3% (`valid100` +7.9%, overlap); clang-cl medians 11 to 19% up on five rows with overlapping ranges (6 pairs thrown away, a noisy series); MSVC flat (+0.8% to +3.3%), `comment` -28.5% and `string` -20.9%. Not repeated: the first form of the header class (`S-lexer`) had been flat on GCC and slower on clang-cl, the template form slower on MSVC and GCC, and this form slower on GCC, so the cost follows the compiler's inlining and layout of the token loop rather than one cause I could remove.
- Ruling: the line rules (pending break, bracket stack, match claims, catch history, rule R) stay in `lexer.cpp` as at `6662994` — the plan says a structural change with a confirmed slowdown is not kept and a boundary may be left in place; three forms tried, each slower on at least one compiler — the cost is a lexer whose hot state sits in one class instead of two, which the plan did not ask to give up. The patches are in `logs\`.
- Next: the word-table move (`e6bf0dc`) was only measured together with the line rules, so it is timed alone (`S-words`) against `6662994`.
- `S-words` (the table move alone, `e6bf0dc`, `logs\S-words-*.txt`): output identical, counts equal, MSVC and GCC within noise on every row. clang-cl `valid100` +2.5% and, in the repeat (`S-words-repeat-clang-cl-release.txt`), +2.8%, ranges apart both times: a confirmed small slowdown. Possible cause: `kWords` is `inline constexpr` in the header, so it has external linkage, which it did not have in the anonymous namespace.
- Rule fixed before the next series: the table declared `constexpr` (internal linkage) as `S-words2`, all nine rows on three presets; passes if no row is higher with ranges apart on `valid100` or twice in a row elsewhere. Otherwise the move is reverted and the table stays in `lexer.cpp`.
- `S-words2` (table declared `constexpr`, internal linkage; `logs\S-words2-*.txt`): output identical, counts equal on all three presets. clang-cl `valid100` +2.5% with ranges overlapping (thrown 4); no row higher with ranges apart; MSVC and GCC within noise on every row; `comment` -11.1% on clang-cl. Passes the rule fixed above. The median on clang-cl `valid100` is +2.5% in all three series (ranges apart in the first two, overlapping in this one): a small cost that I could not confirm in the last series, recorded as a loss to repeat at the close against `6662994`.
- Step 4 outcome: the word table and classifier moved to `detail/lexer_words.hpp`; the line rules stay in `lexer.cpp` (rejected, three forms). Separation gained is partial: the plan's `detail/lexer_lines.hpp` does not exist.

## Step 5: separate the syntax tree

- Moves, types only and in their order, one commit each: `4868387` (`detail/syntax_ids.hpp`: the IDs, `LocalSpan`, `SpanCodec`), `ac37c97` (`detail/syntax_nodes.hpp`: paths, expressions, types, statements, patterns), `582adf8` (`detail/syntax_declarations.hpp`: declarations). `syntax.hpp` includes all three and keeps the tree class and its comment; the names stay in namespace `nex` and the include path is unchanged.
- Check for a pure move: the machine code. `parser.cpp` and `lexer.cpp` compiled with the `clang-cl-release` flags at `4ebdf0c` and in the tree, disassembled with `llvm-objdump -d` and compared line by line after masking the path hash of the anonymous namespace (`compare\codecmp.ps1`): identical, 56,158 and 29,483 lines. A move with identical machine code cannot change a measurement, so no timing was run for these three. Format clean; the library compiles.
- IDs: the twelve ID structs are aliases of one aggregate `Id<Tag>`, with compile-time checks that the twelve are distinct, do not convert to each other and stay plain (`738f76a`). Negative control: mixing `DeclId` and `ExprId` does not compile.
- Shared arena access: the twelve arenas as one tuple, `add` and `contains` as one template each, `mark` and `rollback` as folds (`logs\S-arenas-rejected.patch`). Debug tests passed, output identical, counts equal, `lexer.cpp` machine code identical, `parser.cpp` not. Parse timings against `S-words2`, ten pairs, `clang-cl-release` (`logs\S-arenas-timing-*.txt` and the repeat), higher with ranges apart in both series: `valid100` +5.7% and +6.3%, `valid1` +5.6% and +5.5%, `capped` +8.9% and +8.3%, `unlimited` +3.9% and +4.0%, `recovery` +21.6% and +22.3%, `comment` +37.4% and +37.4%. MSVC and GCC had smaller rises on `capped` and `unlimited` (0.5 to 3.3%), one series each.
- **Rejected** (confirmed slowdown). `syntax.hpp` is back to `738f76a`; the arenas stay twelve members.
- Note for later steps: `comment` time is nearly all lexing, and the lexer's machine code was the same on both sides, so its 37% change on clang-cl (and -28.5% on MSVC in the same trial) comes from somewhere other than the instructions, most likely where the linker put them. Not checked. A change to any frontend file can move a row this way, and the rule counts it as it counts any other slowdown.
- `LocalSpan` for the offset pairs of the seven internal list payloads (`LocalImportItem`, `LocalParam`, `LocalGenericParam`, `LocalAttrArg`, `LocalAttribute`, `LocalEnumCase`, `LocalFieldInit`): debug tests passed, output identical, counts equal, `lexer.cpp` machine code identical, `parser.cpp` differs where list entries are appended (spans copied as 8 bytes, not two 4-byte halves). Parse timings against `S-words2` (`logs\S-localspan-timing-*.txt`): MSVC and GCC no row higher with ranges apart; clang-cl `capped` +1.7% apart, then +0.4% overlapping in the repeat; clang-cl `recovery` +22.3% and +22.2%, apart both times.
- The `recovery` row on clang-cl, parse phase, against the original build (`6662994`), ten pairs each (`logs\diag-recovery-*.txt`): original 17.46 ms, `S-words2` 14.30 ms (-18.1%, apart); original 17.42 ms, `S-localspan` 17.34 ms (-0.5%, overlapping). So the accepted `S-words2` build is 18% faster than the original on this row, and `LocalSpan` gives that back without being slower than the original. `S-words2` was only timed on the lexing phase, so the gain was never seen or claimed.
- Ruling: a timing row is a confirmed slowdown only when it is confirmed slower than both the preceding accepted build and `6662994` — the user's decision on 18 December 2026, written into the plan's measurement rules — cost if wrong: a gain that an earlier step got by chance can be lost without any step being rejected; the close still compares with `6662994`.
- **Accepted** `LocalSpan`: its one confirmed row against `S-words2` (clang-cl `recovery`) is not slower than `6662994`.
- The earlier rejections stand apart from the shared arenas: L1, L2 and the three line-rule forms were compared with `6662994` as their preceding build. The shared arenas are tried again under the ruling.
- Shared arenas, second trial, on top of `LocalSpan` (the same patch): debug tests passed, output identical, counts equal. Nine rows on three presets against `6662994` (`logs\S-arenas2-timing-original-*.txt`), higher with ranges apart: clang-cl `valid100` +4.9%, `capped` +8.8%, `comment` +22.4%; GCC `capped` +4.3%, `unlimited` +1.9%; MSVC none. Repeated on clang-cl for `capped` and `comment`, the two quick rows: `comment` +23.4% apart against `6662994` (`capped` +8.5%, overlapping), and both rows apart in two series against the preceding build `S-localspan` (`comment` +36.8% and +37.2%, `capped` +7.6% and +7.9%).
- **Rejected** again: clang-cl `comment` is confirmed slower than both builds. One confirmed row decides, so the other rows were not repeated. `syntax.hpp` is unchanged from `738f76a`.
- Paused on 18 December 2026 at the user's request, after this trial. In the working tree, uncommitted and not yet verified: the first part of step 6, the depth scan over a listed set of parser files (`tests/unit/depth_inventory_test.cpp`).
