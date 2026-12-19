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
- Resumed on 18 December 2026. The depth scan over a listed set of parser files is committed (`e769f64`): 32 of 32 `DepthInventory` tests.

## Step 6: split the parser

- First form, committed as `3b6e77c` to `614d6c8`: the class in `detail/parser.hpp`, shared state in `detail/parser_state.hpp`, six `parser_<area>.cpp` files. All 1154 tests passed on `clang-cl-debug`, both negative controls failed by name, output identical and counts equal on the three Release presets.
- **Rejected.** clang-cl `valid1` confirmed slower than `6662994` (+4.8%) and than `S-localspan` (+2.9%) (`logs\S-split-valid1-rule.txt`). Measured later, its lowest remaining stack on clang-cl Release was 688 KiB against 760 (`logs\stack-at.txt`), so it failed the stack rule too.
- The plan's fallback, `detail/parser_<area>.hpp` files included by `parser.cpp`, with the class still in a header with external linkage, was as slow on `valid1` (+5.0% against `6662994`, +3.5% against `S-localspan`), and so was every definition out of class in one `parser.cpp` (+5.1% and +3.5%). The class had been in an anonymous namespace: with it there again, in the headers, `valid1` was +1.0% (ranges apart) and +0.8% (overlapping) against `6662994` and not higher than `S-localspan`.
- Ruling: two `misc-anonymous-namespace-in-header` suppressions, in `detail/parser.hpp` and `detail/parser_state.hpp` — the user's decision on 18 December 2026, written into the plan — cost if wrong: two headers that must be included by `parser.cpp` alone, which nothing checks.
- Ruling: clang-cl Release may keep 752 KiB of stack, 8 KiB under the original — the user's decision on 18 December 2026, written into the plan. `parse_expression` takes 432 bytes a level, not 400, because `parse_block_expression` is now inlined into it (unwind tables, `compare\frames.ps1`). `inline` on every definition, the area helpers in the private state, and the original definition order did not undo it. Cost if wrong: 8 KiB of 1 MiB.
- **Accepted**: the one-unit layout with a private parser. All 1154 tests on six presets; output identical and counts equal as for the first form (the same definitions, checked again at the close). Negative controls on the moved files: without the `DepthSite::type` guard in `detail/parser_types.hpp` the scan reported "DepthSite::type has no DepthGuard construction" and the unguarded cycle from `parse_annotation`; without the suppression on `parse_block` in `detail/parser_statements.hpp` it reported "kSuppressedFunctions lists parse_block, which has no suppression in the source". Restored, 32 of 32.
- Timings of the accepted layout against `6662994`, nine rows on three presets (`logs\S-split-final-timing-original-*.txt`): MSVC and GCC no row higher with ranges apart; clang-cl `valid100` +1.6%, `capped` +1.8%, `unlimited` +1.3% apart, none apart on repeat, and none higher than `S-localspan`. Storage comparison, quiet machine (`logs\S-split-final-storage2-*.txt`): no parser or total row slower outside the spread.
- Lowest remaining stack in KiB, original then now: clang-cl-debug 592/592, clang-cl-release 760/752, msvc-debug 524/524, msvc-release 600/600, gcc-debug 624/620, gcc-release 608/608.

## Step 7: memory trials

- **M1 rejected on paper.** `Token` is 12 bytes: two 32-bit offsets and a one-byte kind, 9 bytes of data padded to the alignment of the offsets. Below 12 bytes the offsets must be stored as arrays of bytes or of 16-bit halves, which turns the public members `kind`, `begin` and `end` into functions. The plan keeps accessors and value semantics, and excludes packed extensions and offset limits.
- **M2, one policy tried: the arenas and pools grow by 1.5 instead of 2** (`make_room` in `tree_storage.hpp`, `logs\S-m2.patch`, counts in `logs\S-m2-count-*.txt`). The tree asks for its capacity itself, so the policy is the same on both libraries. An earlier entry here said M2 was not worth running because MSVC's library already grows by 1.5; that was wrong, and the user corrected it. Output identical. Parse counts, `clang-cl-release` and `msvc-release` alike (GCC within 1.1 points): peak `valid100` -15.8%, `capped` -11.0%, `arguments` and `nest` -5.6%, `unlimited` -3.1%, `valid1` **+9.2%**; retained `valid100` -20.9%, `nest` -16.7%, `arguments` -15.6%, `recovery` **+4.4%**; allocations higher on seven rows (`valid100` 720 to 1099).
- **Rejected** (common vetoes): more parse allocations, five pinned allocation tests failing on each of the three Release presets, a higher peak on `valid1` and more retained bytes on `recovery`. Not timed. The memory gain on the large inputs is real and is what a change of the allocation gates would buy.
- **M3 skipped**, as expected in step 3: on `valid100` and on uncapped errors the peak falls during parsing, before the last use of the tokens.
- The idiom checklist over the touched files is part of the review of the whole branch.

## Step 8: close

- First full `tidy` of the branch (`clang-cl-debug`, `logs\close-tidy.log`) failed: 488 `misc-include-cleaner`, 4 `misc-non-private-member-variables-in-classes` and 2 `readability-function-cognitive-complexity` findings.
- Most came from step 5: names moved to `detail/syntax_*.hpp`, which users reach through `syntax.hpp`. `syntax.hpp` now marks those three includes `IWYU pragma: export`, which states that it provides their names. `parser.cpp` includes `detail/parser_state.hpp` for the names it uses from it.
- The six findings in `depth_inventory_test.cpp` are in the scan added in `e769f64`: the scanner's counters are a plain struct with a free function, and two long tests are split, one of them into a new test.
- Ruling: `IWYU pragma: keep` on the six area includes of `parser.cpp`, with a comment that gives the reason — the user's approval on 18 December 2026, written into the plan — cost if wrong: an area include that stops being needed is no longer reported.
- Full gates on `5669f48`, three jobs, one preset at a time (`compare\close-gates.ps1`, `logs\close-gates.txt`): configure, build, `ctest` and `format-check` pass on all six presets with no warnings; `tidy` passes on the four `clang-cl` and `msvc` presets. 1,155 tests; one skipped on those four, none on GCC.
- Against `6662994`, without timings (`compare\close-untimed.ps1`, `logs\close-untimed.txt`): output identical on the three Release presets; counts equal (18 lines each, none unmatched); working set of the nine rows, ten alternating pairs, ranges overlap on all 27 (`logs\S-close-ws-*.txt`); lowest remaining stack in KiB 592/592, 760/752, 524/524, 600/600, 624/620, 608/608, in the preset order above.
- Review of the branch, a fresh reader that built and ran nothing (`claude-sonnet-5-5`; the configured `codex` reviewer is not on `PATH`): no Critical finding and no behaviour change found in the moved parser bodies, the word table or the codecs.
  - Fixed: the record's and the ADR's wording on what each rejected trial was compared with; comments that still named `parser.cpp`; `<ranges>` in `parser_statements.hpp`; three unused includes in `syntax.hpp`; a concept parameter that shadowed `Id`.
  - The three `IWYU pragma: export` in `syntax.hpp` were not among the approved amendments when the review ran. Ruling: they stay — the user's approval on 19 December 2026, written into the plan — cost if wrong: an include of `syntax.hpp` that only one of the three headers needs is no longer reported.
- Ruling: `kWords` stays `constexpr`, with internal linkage, and `detail/lexer_words.hpp` now says that `lexer.cpp` alone includes it — `inline constexpr` was the confirmed slowdown of `S-words` — cost if wrong: a second includer that calls `classify_word` breaks the one-definition rule, which nothing checks.
- Ruling: the node and declaration moves are not compared line by line again — step 5 and the close compare output and counts — cost if wrong: a change in a member that no input or test reaches.
- Second review of the whole branch, to `370b36b`, at the user's request (`claude-opus-5-5`, medium; built and ran nothing). It compared the parser, lexer and tree definitions with `6662994` token by token and found no change of behaviour, which also covers what the ruling above left unchecked. No Critical finding. Important: the `IWYU pragma: export` question above, and the ADR number, which slice 5 had already taken: the ADR is now 0013. Its two corrections to this record are made. Not fixed: nothing checks who includes the `detail/` headers; `nex::Id` and `nex::id_checks` are very general names in `nex`.
- Merged with `main` (`4d4f469`, which adds `compiler/names` on top of the tree) on 19 December 2026 at `048b341`, no conflicts. Gates on the merged tree, three jobs (`compare\merged-gates.ps1`, `logs\merged-gates.txt`): configure, build, `ctest` and `format-check` pass on all six presets with no warnings; 1,583 tests with 4 skipped on `clang-cl` and `msvc`, 1,581 with 3 skipped on GCC. `tidy` fails on the four `clang-cl` and `msvc` presets with the same 54 findings, in `compiler/names`, its tests and `tests/e2e/corpus_double.cpp`, none in a file this branch changes. `main` alone gives the same 54 on `clang-cl-debug` (`compare\main-tidy.ps1`); slice 4's record says `tidy` was not run on its final code. The comparisons and timings below against `6662994` were made before the merge.
- Timings against `6662994` (`compare\close-timing.ps1`, `logs\S-close-timing-*.txt`): nine rows, lexing and parsing, ten alternating pairs, three Release presets, binaries built from `5669f48`. MSVC and GCC: no row higher with ranges apart. clang-cl: one row, `unlimited` lexing, +4.9% with ranges apart; in the second series +4.9% with ranges overlapping, so it is not confirmed. No row is a confirmed slowdown.
- Probable loss, not confirmed: clang-cl lexes the two inputs with many errors 5% slower by the median (`unlimited` +4.9% twice, `capped` +4.8% once).
- Probable loss, not confirmed: clang-cl lexes `valid100` slower by the median: +2.5% and +2.8% (ranges apart) on the word-table move, +2.5% on `S-words2` and +2.4% at the close (both overlapping). The first series of the close read +23%, with scattered times. MSVC and GCC stayed within 0.7% on this input, all overlapping.
- `valid100` and `nest` on clang-cl read +23% and +22% in the first series, with ranges overlapping and two clusters of times. Neither had to be repeated under the rule; both were, and read +2.4% and +2.6%, overlapping (`logs\S-close-repeat2-clang-cl-release.txt`). That series waited about 1 h 20 min in all for other builds.
- Storage benchmark, ten alternations of 31 rounds (`logs\S-close-storage-*.txt`): no row of any preset or phase outside the spread.
- After the review fixes: `parser.cpp` and `lexer.cpp` compile to identical instructions with the `clang-cl-release` flags at `5669f48` and in the tree (`compare\codecmp.ps1`), so the timings stand. The two negative controls of the depth scan fail by name and the restored tree passes 33 of 33 (`compare\close-controls.ps1`).
- Full gates again, on the tree with the review fixes (`compare\close-gates.ps1`, `logs\close-gates-final.txt`): configure, build, `ctest` and `format-check` pass on all six presets with no warnings, `tidy` on the four `clang-cl` and `msvc` presets. 1,155 tests; one skipped on those four, none on GCC.
- Not verified: output and counts were compared on the three Release presets, not on the debug ones; machine code after the fixes on clang-cl Release only; nothing checks that the detail headers are included by `parser.cpp` alone; timings are from one Windows machine; Linux was not built.

## Outcome of the trials

| Trial | Outcome |
|---|---|
| Separate the word table and classifier | Kept |
| Separate the syntax tree types | Kept |
| IDs as `Id<Tag>`, `LocalSpan` | Kept |
| Depth scan over a list of parser files | Kept |
| Parser areas in headers, private class, one translation unit | Kept |
| L1: keyword lookup by length | Rejected |
| L2: reserve the token vector | Rejected |
| Line rules as their own class, three forms | Rejected |
| Shared arena access, tried twice | Rejected |
| Parser in six `.cpp` files, and two other layouts with a public class | Rejected |
| M1: smaller `Token` | Rejected on paper |
| M2: arenas grow by 1.5 | Rejected |
| M3: free the tokens earlier | Skipped |

## Before and after

### Time and working set, before → after

Medians of ten alternating pairs against `6662994`. `up` or `down` means the two ranges are apart; without it they overlap. Times in ms, working set in MiB.

| Release | Input | Lex ms | Parse ms | Peak working set MiB |
|---|---|---|---|---|
| clang-cl | valid100 | 1435.241 → 1765.760 (+23.0%) | 2169.957 → 2681.409 (+23.6%) | 1234.861 → 1234.881 (+0.0%) |
| clang-cl | valid1 | 14.374 → 14.304 (-0.5%) | 21.595 → 21.584 (-0.1%) | 16.541 → 16.521 (-0.1%) |
| clang-cl | capped | 19.067 → 19.989 (+4.8%) | 35.953 → 36.628 (+1.9%) | 26.543 → 26.568 (+0.1%) |
| clang-cl | unlimited | 19.136 → 20.075 (+4.9% up) | 76.179 → 77.157 (+1.3%) | 57.029 → 56.973 (-0.1%) |
| clang-cl | arguments | 0.981 → 0.970 (-1.1%) | 1.904 → 1.876 (-1.5%) | 7.115 → 6.945 (-2.4%) |
| clang-cl | nest | 1.969 → 2.402 (+22.0%) | 3.130 → 3.577 (+14.3%) | 7.129 → 6.918 (-3.0%) |
| clang-cl | recovery | 0.651 → 0.645 (-0.8%) | 21.450 → 19.421 (-9.5%) | 5.582 → 5.598 (+0.3%) |
| clang-cl | comment | 21.396 → 19.028 (-11.1%) | 21.376 → 18.974 (-11.2%) | 14.928 → 14.932 (+0.0%) |
| clang-cl | string | 5.970 → 5.970 (+0.0%) | 5.937 → 5.935 (+0.0%) | 14.961 → 14.955 (+0.0%) |
| msvc | valid100 | 1551.737 → 1546.982 (-0.3%) | 2495.236 → 2435.835 (-2.4%) | 1234.830 → 1234.768 (+0.0%) |
| msvc | valid1 | 16.253 → 16.239 (-0.1%) | 25.543 → 25.504 (-0.2%) | 16.602 → 16.635 (+0.2%) |
| msvc | capped | 24.514 → 24.416 (-0.4%) | 48.911 → 48.566 (-0.7%) | 26.598 → 26.568 (-0.1%) |
| msvc | unlimited | 24.578 → 24.527 (-0.2%) | 91.712 → 91.613 (-0.1%) | 57.068 → 57.059 (+0.0%) |
| msvc | arguments | 1.176 → 1.196 (+1.7%) | 2.397 → 2.433 (+1.5%) | 7.164 → 6.773 (-5.5%) |
| msvc | nest | 2.316 → 2.316 (+0.0%) | 3.508 → 3.485 (-0.7%) | 7.070 → 6.922 (-2.1%) |
| msvc | recovery | 0.708 → 0.718 (+1.3%) | 13.892 → 13.917 (+0.2%) | 5.686 → 5.682 (-0.1%) |
| msvc | comment | 16.625 → 16.627 (+0.0%) | 16.595 → 16.601 (+0.0%) | 14.930 → 14.930 (+0.0%) |
| msvc | string | 11.898 → 11.893 (+0.0%) | 11.860 → 11.857 (+0.0%) | 14.969 → 14.973 (+0.0%) |
| gcc | valid100 | 1076.725 → 1068.773 (-0.7%) | 1968.240 → 1969.102 (+0.0%) | 1234.727 → 1234.750 (+0.0%) |
| gcc | valid1 | 11.149 → 11.180 (+0.3%) | 19.965 → 20.026 (+0.3%) | 15.959 → 15.941 (-0.1%) |
| gcc | capped | 16.987 → 17.064 (+0.5%) | 38.509 → 38.723 (+0.6%) | 26.439 → 26.369 (-0.3%) |
| gcc | unlimited | 17.041 → 17.137 (+0.6%) | 71.802 → 73.071 (+1.8%) | 52.227 → 52.227 (+0.0%) |
| gcc | arguments | 0.635 → 0.645 (+1.7%) | 1.821 → 1.831 (+0.5%) | 7.031 → 7.029 (+0.0%) |
| gcc | nest | 1.470 → 1.500 (+2.1%) | 2.508 → 2.539 (+1.2%) | 7.434 → 7.434 (+0.0%) |
| gcc | recovery | 0.406 → 0.415 (+2.1%) | 16.554 → 14.512 (-12.3%) | 5.742 → 5.742 (+0.0%) |
| gcc | comment | 11.881 → 11.881 (+0.0%) | 11.852 → 11.852 (+0.0%) | 14.934 → 14.934 (+0.0%) |
| gcc | string | 8.312 → 8.319 (+0.1%) | 8.296 → 8.294 (+0.0%) | 14.984 → 14.979 (+0.0%) |

### Repeated rows: a second, independent series

| Release | Input | Lex ms | Parse ms |
|---|---|---|---|
| clang-cl | unlimited | 19.198 → 20.146 (+4.9%) | 76.898 → 77.618 (+0.9%) |
| clang-cl | valid100 | 1322.874 → 1354.492 (+2.4%) | 2033.588 → 2041.247 (+0.4%) |
| clang-cl | nest | 2.984 → 3.063 (+2.6%) | 4.412 → 4.331 (-1.8%) |

### Storage benchmark, total µs, before → after

Ten alternations of 31 rounds. No row of any preset or phase was outside the spread.

| Workload | clang-cl | msvc | gcc |
|---|---|---|---|
| single-name | 2281.8 → 2121.9 (-7.0%) | 5206.7 → 5200.6 (-0.1%) | 3995.1 → 3858.1 (-3.4%) |
| repeated-path | 3149.3 → 2879.8 (-8.6%) | 6798.0 → 6776.5 (-0.3%) | 5060.5 → 5101.6 (0.8%) |
| mixed | 3857.2 → 3599.1 (-6.7%) | 8300.1 → 8293.1 (-0.1%) | 6101.9 → 6046.4 (-0.9%) |
| distinct-names | 2354.8 → 2174.1 (-7.7%) | 5363.3 → 5365.4 (0.0%) | 4009.2 → 3996.2 (-0.3%) |
| import-lists | 5753.2 → 5444.6 (-5.4%) | 11898.0 → 11765.5 (-1.1%) | 7661.3 → 7709.6 (0.6%) |
| nested-255 | 31.8 → 29.8 (-6.4%) | 68.2 → 68.4 (0.2%) | 49.5 → 48.5 (-1.9%) |
| nested-255-repeated | 1480.5 → 1370.7 (-7.4%) | 3117.2 → 3117.4 (0.0%) | 2248.4 → 2208.1 (-1.8%) |
| error-in-every-item | 2116.6 → 1963.4 (-7.2%) | 4949.9 → 4830.2 (-2.4%) | 3891.6 → 3772.7 (-3.1%) |

### Lines per file of `compiler/frontend/`, before → after

| File | Before | After |
|---|---:|---:|
| CMakeLists.txt | 6 | 6 |
| detail/lexer_words.hpp | — | 75 |
| detail/parser_expressions.hpp | — | 551 |
| detail/parser_items.hpp | — | 576 |
| detail/parser_members.hpp | — | 336 |
| detail/parser_patterns.hpp | — | 192 |
| detail/parser_state.hpp | — | 421 |
| detail/parser_statements.hpp | — | 472 |
| detail/parser_types.hpp | — | 129 |
| detail/parser.hpp | — | 460 |
| detail/syntax_declarations.hpp | — | 452 |
| detail/syntax_ids.hpp | — | 104 |
| detail/syntax_nodes.hpp | — | 395 |
| diagnostic_list.hpp | 157 | 157 |
| lexer.cpp | 970 | 910 |
| lexer.hpp | 79 | 79 |
| list_view.hpp | 157 | 157 |
| parser_depth.hpp | 173 | 173 |
| parser_recovery.cpp | 205 | 205 |
| parser_recovery.hpp | 193 | 193 |
| parser.cpp | 3132 | 305 |
| parser.hpp | 78 | 78 |
| syntax_codes.hpp | 19 | 19 |
| syntax.hpp | 1447 | 487 |
| token.hpp | 105 | 105 |
| tree_storage.hpp | 155 | 155 |
