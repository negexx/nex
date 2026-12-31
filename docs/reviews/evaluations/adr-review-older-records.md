# Audit of older ADRs (0002 to 0034, 0035-c-exports, 0040)

Code was read at origin/main 23ed8a5. 0040 was read on its branch, now at 25e7209. Nothing was edited, built or tested. `N:L` means record N, line L. Line numbers are the same in the working tree.

**Main result.** I found no bug where the compiler breaks one of the seven records accepted today. Their problems are stale text, missing pointers, and conflicts with the new records 0036 to 0043. 0011 needs the most work, then 0023 and 0020.

## A. Conflicts between accepted records

**1. Two accepted records are numbered 0035.**
- origin/main has `0035-c-exports.md`. The working tree has the untracked `0035-error-conversion-from-cases.md`.
- Main already links to 0035 as C exports from 0029:25, `docs/contracts.md:248`, `docs/reference.md:3051` and `docs/backlog.md:84`.
- Fix: renumber the untracked record. `docs/reviews/evaluations/adr-review-new-decisions.md:39` says 0044 and 0047 are free.

**2. 0043 breaks lexer recovery rule R (0005, 0010).**
- 0005 and 0010:46 say no valid program starts a line with an item keyword inside a module-level `(` or `[`. 0005's stated reason is that Nex has no function type. 0043:17 adds `fn(T) -> U`.
- `compiler/frontend/lexer.cpp:117` (`starts_item`) includes `kw_fn`. `recovery_applies` (line 249) tests only that no brace is open, and `recover` then pops every bracket.
- So a parameter list with a line break before `fn(u32)` would be rejected although it is valid. This follows from reading the code; there is no function type yet to test.
- 0010:46 says a further amendment of 0005 needs a new ADR.
- Fix: 0043 amends 0005 and 0010, so that rule R does not act on `fn` followed by `(`. Add a test for it.

**3. 0041 reverses 0011 decision 5 without naming it.**
- 0011:93 says "An import is not needed for a method of an `impl` to count". 0041:21 requires the file to declare or import the interface.
- 0041:39 also changes `--emit=deps`, which 0011 D1 (line 176) fixes.
- 0041 does not say whether two `impl` methods of one name in different files stay NX0303.
- Fix: 0041 says it amends 0011 decision 5 and D1 and answers the duplicate question. 0011 gets a pointer.

**4. 0038 leaves open something 0023 decides, and 0039's example relies on it.**
- 0038:52 leaves open whether an implementation may write `from static` where its interface does not. 0039:19-23 shows exactly that (`enum DecodeError: Describe` with `describe() -> str from static`).
- 0023:22 already says a method with no origin conforms to any interface origin. The code agrees: `compiler/analysis/conformance.cpp:318-321`.
- Fix: 0038 says that 0023:22 applies to `from static`, and drops the open point.

**5. 0038 changes more of 0006 and 0023 than it says.**
- 0038:51 limits its change of 0006 to receivers. `from static` also reverses 0006:18, where `from` is an error when no parameter is eligible.
- 0023:67 says a type without storage infers `v` and cannot write `from self`. Under 0038 the receiver always counts, so that becomes NX0206 or a legal `from self`. 0023:19 also changes for receivers.
- Fix: list these lines in 0038 and add a "changed by 0038, not implemented" note to 0006 and 0023.

**6. 0036 conflicts with the evaluation order, and leaves out views.**
- 0036:21 evaluates `replace`'s second argument first. 0009:15 evaluates arguments left to right, and 0015 implements that order.
- 0036 also does not say whether the place may hold a `ViewMut`. The proof for `x = f(x)` in 0023:42 must be revisited if a callee may replace a `ViewMut` parameter.
- Fix: name the exception or drop "evaluated first", and either exclude places that hold a view or redo the 0023 argument.

**7. Smaller unstated changes in 0042 and 0043.**
- 0042 adds the attribute `@must_finish` but does not extend the closed list of ruling 27 (0021:64). It also widens `Discard` (ruling 24) beyond `Result`.
- 0042 names no change to 0024:12 or 0028:48, where only a type that holds a `File`, `Buffer` or `String` has cleanup. A `drop` block changes that.
- 0043:17 lets a closure go to an `edit` parameter with no `edit` at the call. That is an unnamed exception to ruling 1.
- Fix: name each amended record.

## B. The seven records accepted today

**8. 0011 was accepted with rules that accepted ruling record 0021 had already reversed.** The code still follows 0011.

| 0011 | Reversed by | Code today |
|---|---|---|
| Decision 4: a field wins over a module name | Ruling 2 (0021:19), which does not name 0011 | `compiler/names/body_names.cpp:85-107` |
| Lines 31, 57, 65: `source` key, linked folders skipped silently | Ruling 39 (0021:86) | `compiler/names/manifest.cpp:105` |
| Line 154: only `repr` and `export` are known attributes | Ruling 27 (0021:64) | `compiler/names/builtins.cpp:169` |

Fix: add a "decided later, not implemented" note to 0011, and add 0011 to ruling 2's Supersedes cell.

**9. 0011's new line "The acceptance leaves the open questions below open" is misleading.**
- Closed: `FnInfo::self_generic` (line 20) no longer exists in the code.
- Closed: E3 (26, 195). The built-in table has parameter types, receivers and modes (`compiler/names/builtins.hpp:19-37`).
- Closed: E4a (27, D7). An interface used as a value type is now an error (`compiler/analysis/written_types.cpp:81`).
- Overtaken: E4c and lines 95-97. An `impl` for `Box<u8>` or an array is NX0606 (`compiler/analysis/declarations.cpp:321` and 337). The Superseded list 0022:23-29 omits 0011.
- **Really still open:** a private import binding inside a binding cycle (21, 110), which is "flagged for the owner's confirmation". The code poisons it silently. The owner should confirm or reject this.
- Line 7 "The status of this record is unchanged" is now false. Line 5 (no type checker) and line 154 (`from` not looked up) are dated.
- D11 (186) omits that `.` and `..` segments are refused (`manifest.cpp:62-68`).
- Fix: replace the status line with "one question is open: line 21", mark the others closed with their record, and correct lines 5, 7, 154 and 186.

**10. 0023:62 is false for receivers today.**
- It says "A private field no longer changes what a signature means".
- `compiler/analysis/view_headers.cpp:554` infers the receiver only if its type `holds_storage`, private fields included. Adding a private array field can therefore cause NX0206.
- 0038:11 admits this; 0023 does not.
- Fix: "for parameters; for receivers only once 0038 is built".

**11. 0020 omits NX0205 from both report orders (lines 29, 30).**
- The code ranks it after NX0202 and before NX0209 (`compiler/analysis/ownership/loans.cpp:757-763`; same order in the comment at `ownership.cpp:70`). 0023:25 is right.
- Line 5 "There is no code generation" is outdated.
- Line 43 (whole-owner conflicts) is reversed by ruling 19 with no note. The code still does whole owners.
- Line 5's file list becomes incomplete when 0040 merges.
- Fix: insert NX0205 in both rows, add a ruling 19 note, and point the file list to 0040.

**12. 0030:19 is outdated.**
- It says `walker.hpp` keeps the generic, inference and requirement types "until slice 6 moves them". Slice 6 moved them under 0032.
- `compiler/analysis/walker.hpp:22-36` includes `bindings.hpp`, `inference.hpp`, `signatures.hpp` and `requirements.hpp`.
- Fix: say it is done and link 0032.

**13. 0022 and 0023 still read as undecided.** The "By" column says "proposed" (0022:18-19 and many rows of 0023), and 0023:5 says 0020 and 0022 are "both still proposed". Fix: one sentence that acceptance covers those rows, and correct line 5. The order-independent inference spec (0022:35) is still outstanding: `docs/reference.md:2891` says "Decided, not implemented".

**14. 0013 leaves out one file.** It says "Parser. One translation unit", but `compiler/frontend/CMakeLists.txt:4` also builds `parser_recovery.cpp`. Fix: name it. **0031** has no finding.

## C. Older records

**15. "(proposed)" labels that are now false.**
- For 0022: 0006:48, 0009:27, 0014:5 and 52, 0015:79, 0017:37, 0019:27, 0020:7. For 0023: 0020:5. For 0011: 0012:84.
- Other docs: `docs/architecture.md` lines 5, 103, 139 and 171; `docs/contracts.md` lines 42 and 276; `docs/backlog.md` lines 37, 44, 60 and 65.
- Fix: one search and replace.

**16. 0021 was not updated after later answers.**
- "Nothing here is implemented" (line 8) is wrong. Rulings 9 and 32 and part of 36 are built.
- Still listed as open but answered: 115 (by 0022:13), 124 (by 0023:17), 121 (by 0042:30-31), 111 for `View<u8>` (by 0035-c-exports), and the `@export(C)`-on-a-method part of 129 (by 0035-c-exports: NX1004).
- Ruling 34 (line 82) and point 117 are withdrawn by 0042, with no mark in 0021.
- Fix: mark each with its record.

**17. Reversed records do not point to 0021.** 0003 (rulings 1, 2), 0006 (9), 0007 (3, 6, 28, 30, 33, 35), 0009 and 0017 (12, 13, 19, 21), 0012 (4, 7), 0014 (15, 16, 24, 25, 36). A reader of those records alone gets the old rule. Fix: one "Amended by 0021, rulings ..." line in each.

**18. 0025:30 is wrong.** "Only `nex check --emit=ir` lowers", but `nex build` lowers too (`tools/nex/build.cpp:269`). Fix: name both.

**19. 0033's title and Decision describe chunks that were not kept.** The status and Outcome say so, and `compiler/analysis/persistent_arrays.hpp:169` is one vector. Fix: retitle it and mark the chunk bullets "not kept".

**20. Dated sentences, low priority.**
- 0014:54 and 88 name `exact_methods`, which is gone (line 5 covers it). 0014:9 is fine.
- 0007:49 "Nothing runs this grammar yet"; 0009:35 "No compiler or tool checks these rules"; 0012:5 and 0018:5 (no code generation); 0018:41 "Pull request 2 adds loans".
- 0015:57 says views of named constants are not static; 0015:79 and 0022 correct it.
- 0034:50 and 0035-c-exports:8 speak of numbers on other branches, now merged.
- `docs/contracts.md:42` says there is no code generator. `docs/architecture.md:9`, `docs/roadmap.md:11` and `docs/backlog.md:84` say slice 11 is not merged; it is (#37).

**Links.** No relative link or anchor in any record is broken. Files linked at commit 765a180 all exist; anchors inside those URLs were not checked.

## Verdicts

"Stale" means dated or missing a pointer. "Wrong" means a present-tense claim is false.

| Record | Verdict | Why |
|---|---|---|
| 0002 | accurate | C++23, CMake, LLVM kept apart |
| 0003 | stale | No pointer to rulings 1, 2 |
| 0004 | stale | No note of code group 10 |
| 0005 | accurate today | Premise broken by 0043 |
| 0006 | stale | Ruling 9, 0038, false label |
| 0007 | stale | Six rulings reverse rows |
| 0008 | accurate | Its layout and tool pins match |
| 0009 | stale | Rulings, "no compiler checks" |
| 0010 | accurate today | Same premise as 0005 |
| 0011 | **wrong** | Findings 3, 8, 9 |
| 0012 | stale | Rulings 4, 7; 0011 label |
| 0013 | accurate | Omits `parser_recovery.cpp` |
| 0014 | stale | Rulings; history under S6 |
| 0015 | stale | Line 57, false label |
| 0016 | accurate | Four constants match |
| 0017 | stale | Rulings 12, 13, 19, 21 |
| 0018 | stale | Dated sentences only |
| 0019 | stale | False label only |
| 0020 | stale | NX0205 missing; ruling 19 |
| 0021 | **wrong** | "Nothing implemented"; closed points listed |
| 0022 | accurate | Superseded list omits 0011 |
| 0023 | **wrong** | Line 62, receivers |
| 0024 | accurate | 0042 will change it |
| 0025 | **wrong** | Line 30 |
| 0026 | accurate | No conflict found |
| 0027 | accurate | Presets, pins and CMake match |
| 0028 | accurate | Layout and limits match |
| 0029 | accurate | Status code, stack, linker variables match |
| 0030 | stale | Line 19 |
| 0031 | accurate | Tables match |
| 0032 | accurate | Modules and members match |
| 0033 | stale | Title and Decision not in force |
| 0034 | accurate | Decision only; line 50 dated |
| 0035-c-exports | accurate | Number clash is the other file's fault |
| 0040 | accurate | Files, five walks, `GraphFacts`, `Late` match |

## How deeply each was checked

- **Compared with code in detail:** 0011, 0013, 0020, 0022, 0023, 0030, 0031. For 0020 and 0023, the holder-graph rows (versions, liveness, storing calls, `x = f(x)`) were compared with the documentation comments and structure of `holders.cpp`, not line by line. For 0011, D2, D9 and the message-order rules were not traced.
- **Structure compared:** 0032, 0040.
- **Read in full, spot-checked only:** 0005 and 0010 (rule R), 0014, 0015, 0016 (constants), 0021, 0024, 0025, 0027, 0028, 0029, 0033, 0035-c-exports.
- **Only skimmed against the code (read in full, language rules not traced):** 0002, 0003, 0004, 0006, 0007, 0008, 0009, 0012, 0017, 0018, 0019, 0026, 0034. "Accurate" for these means no conflict found.
