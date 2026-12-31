# Slice 8 refactor: ownership and borrow checking

**Status** · Approved, 29 December 2026: the owner said to accept the spec and plan without a further stop. Revised after an independent design review. Mode: critical. Plan: [2026-12-29-slice-8-refactor](../plans/2026-12-29-slice-8-refactor.md). Baseline: a0de373.

## Open questions

The owner said on 29 December to accept the spec and plan without a further stop, so the recommended answers apply after the design review.

| # | Question | Recommended answer |
|---|---|---|
| 1 | Set a speed or memory goal? | No. There is no current profile of `ownership/`. Set a no-loss limit only: at most 2% at the upper end of the interval. Step 1 measures the baseline and step 8 the result |
| 2 | Start before slice 7 merges? | Yes. Slice 7 proposes to change no flow declaration that is used here. Freeze the baseline again after any slice 7 merge |
| 3 | Keep the comparison tools outside the repo, as slices 5 and 7 do? | Yes. It avoids a clash with slice 6 in `bench/compiler/` and `tests/unit/CMakeLists.txt` |
| 4 | Split `cleanup.cpp` too? | No. It has 869 lines in three marked sections, one consumer and the thinnest exact tests |
| 5 | Write an ADR? | Yes, one short proposed one. See [Decision record](#decision-record) |
| 6 | One local commit for each accepted step, and no push? | Yes |

## Goal

Make the safety checker easier to read and review, with the same output for every input: smaller files with one job each, one home for shared types and facts, and conflict state that the type system checks.

## Why

Two files hold 3,283 of the 7,178 lines, and each has five or more separate parts. The shared types sit in the header of one checker. Facts of a graph are found up to three times in one check.

## Scope

In:

- `compiler/analysis/ownership/` (20 files)
- `tests/unit/ownership_{cleanup,corpus,loans,moves,mutability,places,scaling}_test.cpp`
- the entries for them in the two `CMakeLists.txt`

Out:

| Path | Reason |
|---|---|
| `compiler/analysis/view_headers.{hpp,cpp}` | Slice 5's refactor lists it in its scope and has just changed it |
| `compiler/analysis/storage.{hpp,cpp}` | Shared. `view_headers.cpp` uses it as much as `roots.cpp` and `loans.cpp` do |
| `compiler/analysis/analysis.hpp` | The public tables of slice 5, read by flow, ownership and lowering |
| `compiler/analysis/flow/` | Slice 7's, refactored in parallel |
| `compiler/lower/cleanup.cpp`, `lowerer.hpp` | Consumers. Lowering must compile unchanged, which also shows that the interface held |
| `compiler/support/rows.hpp`, `compact_optional.hpp` | Shared and sufficient |

No new diagnostic, wording, rule or option. No performance rewrite.

## What must not change

- Every diagnostic: code, text, spans, related places, order, and the NX0105 note with its count and place. This holds in text and `--json`, at every `--max-errors`.
- Exit codes: 1 for errors, 70 for a graph that does not verify, with the same `nex: internal error:` text.
- `ownership::check`, `count_rejections` and `Rejections`, with both counters.
- `CleanupPlan`: `before`, `old_value` and `flagged`, for every point and in order. So `--emit=ir` and the native output stay the same too.
- The interface used outside: `ownership.hpp`, `cleanup.hpp`, and `detail::ValueEvents` for `compiler/lower/cleanup.cpp:44`. Also `check_moves(graph, resolution, limit, views)` from `moves.hpp`, and `walk.hpp`, for the tests.
- Growth: the bounds in `ownership_scaling_test.cpp`. No recursion over a graph or a type.

## Audit

Paths are in `compiler/analysis/ownership/`.

### Fixed by this refactor

| # | Problem | Evidence | Step |
|---|---|---|---|
| 1 | `holders.cpp` (2,008 lines) has six jobs: liveness, versions of bindings, spread order and matching, next uses, handovers, evidence | `holders.cpp:91`, `:217`, `:929` and `:1014`, `:1406`, `:1566`, `:1727-2006` | 6 |
| 2 | `loans.cpp` (1,275 lines) has five: scan, cover, reports, what outlives its owner, and the checker that explains | `loans.cpp:147`, `:487`, `:683-920`, `:957-1010`, `:1029-1273` | 7 |
| 3 | `Violation`, `Findings`, `keep_first` and `ViewTypes` belong to every checker but sit in the header of the move checker | `moves.hpp:21-74`, included by `places.hpp`, `loans.hpp`, `mutability.hpp` and `events.hpp` | 3 |
| 4 | One check finds the reached blocks three times, and the edges twice when there is a move to look at | `flow::reachable`: `mutability.cpp:63`, `loans.cpp:1032`, `moves.cpp:499`. `edges_of`: `loans.cpp:1033`, `moves.cpp:506` | 5 |
| 5 | The order of points is written by hand, as `Point` has only `==` | `walk.hpp:22`; `holders.cpp:68`; `cleanup.cpp:704`, `:185`, `:374`, `:411`, `:663`; `loans.cpp:172`, `:733` | 4 |
| 6 | The begin and end of a span as a key is written five times | `ownership.cpp:35-42`, `loans.cpp:98`, `mutability.cpp:97`, `moves.cpp:424`, `events.cpp:51` | 4 |
| 7 | The batch size and `bit` are written again in four files | Size: `holders.cpp:62`, `loans.cpp:489`, `moves.cpp:97`, `cleanup.cpp:459`. Bit: `holders.cpp:64`, `loans.cpp:541`, `moves.cpp:105`, `:130`, `cleanup.cpp:467`, `:479` | 4 |
| 8 | Small rules have two copies: a path through an element, a shared view, the name of a callee | `roots.cpp:33` and `mutability.cpp:49`; `roots.hpp:133` and `mutability.cpp:119`; `moves.cpp:64` and `loans.cpp:909-913` | 4 |
| 10 | `Late` has two optionals of which exactly one is set, which only a comment says | `loans.hpp:67-73`, `loans.cpp:1177-1184` | 7 |

### Seen and left alone

- **Five block walks over 64-bit sets.** `Liveness`, `NextUses` (`holders.cpp`), `Cover` (`loans.cpp:487`), `MovedAnalysis` (`moves.cpp:95`) and `HeldAnalysis` (`cleanup.cpp:457`) differ in direction, stop rule, queue and kept state. One generic solver would need a setting for each difference, in the code where a mistake accepts a dangling view.
- **The reversed holder edges**, built three times (`holders.cpp:1081`, `:1573`, `:1800`). The first also follows `stored`, so they are not the same edges.
- **`Violation::live_view`** is a place in `blocked_` or in `late_`, depending on the diagnostic code (`moves.hpp:32-34`, `loans.cpp:1237-1245`). Numbered problem 9. A typed index would still leave `explain` choosing by code.
- **The rank of reports** in `ownership.cpp:66-123` and `loans.cpp:757`. The first ranks across checkers and the second inside the loans.
- **The row of an item**, worked out in `events.hpp:60-66`, `cleanup.cpp:111-117` and `compiler/lower/cleanup.cpp:48-50`. The third is out of scope, so a change would leave two forms.
- **Two ways to cut at the limit.** `keep_first` takes the first place that is cut (`moves.hpp:52`), while `check_moves` pops from the back (`moves.cpp:544-547`). Where two findings begin at one place and end at different ones, the note could name a different end. They look alike and must not be merged.
- **`cleanup.cpp`** as a file (question 4).

### Performance evidence

None that is current. [The performance review](../reviews/nex-check-performance.md) gives a share for loans and moves from an early profile, before later changes. Slice 5's spec gives 38.7 MB of live heap in `ownership/` for `mixed:808`. Step 5 removes repeated walks. Whether that can be measured is unknown, and no gain is claimed.

## Coverage

Strong: messages, places and precedence of each rule; the limit inside one function; batches over 64 for moves, views, loans and ending owners; the plan of every accepted corpus program, followed along its paths; growth.

Gaps, to be confirmed by reading the tests in full in step 2:

1. The limit and the order across several modules, and across functions with errors of different checkers. Inside one module they are pinned.
2. NX0201, NX0202, NX0205 and NX0209 in one function, all explained. This guards problem 9.
3. The place of the note where two findings begin together.
4. More than 256 findings past a small limit (`moves_to_find`, `ownership.cpp:53-64`).
5. The exact plan, not only its walk, for more than 64 values. The large plan tests check only the number of flags, and carry the `slow` label.

A graph that does not verify inside `ownership::check` has no test, and no source text is known to make one. So `ownership.cpp:144-175`, the part that handles it, keeps its statements and their order, and is reviewed by eye.

## Dependencies on slice 7

All are read only. No step needs a change in `flow/`.

| Part of `flow/` | Used at | Risk |
|---|---|---|
| `graph.hpp`: nearly every type and field | All files | A renamed or repacked field breaks the build in steps 3 to 7 |
| `flow.hpp`: `visit_graphs`, `fault_of` | `ownership.cpp:147`, `:151` | The optional `flow::Checker` of slice 7 would edit line 151. Slice 7 recommends not doing it now |
| `flow.hpp`: `reachable`, `consumed`, `consumed_into` | Problem 4 and `cleanup.cpp:832`; `moves.cpp:292`; `events.cpp:93` | Step 5 edits the calls of `reachable`. Slice 7 changes the cost of `consumed_into`, not its behaviour |
| `mentions.hpp` | `events.cpp:79`, `:85`; `holders.cpp:418`, `:543`, `:554`; `loans.cpp:208`, `:687`; `mutability.cpp:425`; `cleanup.cpp:288` | Order matters, as the first mention may be the one reported. Steps 6 and 7 move these calls |
| `dominators.hpp`: `Dominators`, `targets` | `holders.cpp:179-202`, `:239`, `:429`, `:500-530`; `walk.cpp:28` | Step 6 moves these calls. The order of children sets the order of holders |
| `modes.hpp`: `Modes::holds_view` | `ownership.cpp:146`, `moves.hpp:63-73` | Step 3 moves the class that uses it |

The ownership tests also include `tests/unit/flow_fixture.hpp`, which both sides only add to.

`ownership/` also assumes facts about the graphs that no type states:

- The entry is block 0 (`walk.cpp`), and a block has at most two targets (`walk.cpp:24`).
- `self` is the first parameter (`loans.cpp:1021`), and there is one exit (`holders.cpp:897`).
- Temporaries are numbered upwards along a path (`cleanup.cpp:275`).
- All that begins in a block has begun before a statement is left (`cleanup.cpp:148`).
- A chain block that ends a binding has one instruction (`cleanup.cpp:268`).
- The bound of `^n` is a `BinaryInstr` (`loans.cpp:689`).
- The order of blocks and instructions breaks ties (`walk.cpp:91`).

A slice 7 change to numbering, spans or order can change output here with no build error. Contract D after each merge shows it.

## Decision record

One ADR, proposed, about a page: why the five walks stay separate, that the facts of a graph have one owner for one check, and what each file is for. It adds to [ADR 0020](../decisions/0020-loan-checking.md) and [ADR 0024](../decisions/0024-cleanup-plan.md) and changes no ruling. Number 0035 appears to be the next free one; confirm it at the merge.

## Follow-ups, recorded only

1. **A receiver is inferred only when it holds storage.**
   - The rule is `lenders.self && (!header.self || storage_.holds_storage(*header.self))`, at `compiler/analysis/view_headers.cpp:554`.
   - ADR 0021 ruling 9 lists the receiver with no condition, and so does the reference.
   - The part 3 spec of slice 8 that the owner approved has the condition, and [ADR 0023](../decisions/0023-call-loans.md) gives today's result as a consequence.
   - So the code is probably intended and the texts need the condition. The owner decides. If the code were changed instead, `Analysis::origins` would change, and with it `loans.cpp:1013` and `--emit=interface`.
2. ADRs 0020, 0022 and 0023 are implemented but still proposed, so they do not bind the project.
3. Slice 5's results say that `msvc-release` does not build, with five objects of `ownership/` among the failures. The errors were not read.
4. `compiler/lower/cleanup.cpp:48-50` works out the row of an item by hand and uses a `detail` type.
5. Growth that is quadratic by design (ADR 0020), as for stores through a `ViewMut` on many branches.
6. `bench/compiler/gen.mjs` has no shape for stores through a `ViewMut`, storing calls or `x = f(x)`.

## Acceptance

- [ ] Contracts B and D of the plan show no difference from the baseline over every input.
- [ ] Every control and every planted fault of step 1 was caught before step 3 began.
- [ ] No file under `compiler/analysis/flow/` or `compiler/lower/` changed.
- [ ] No existing expectation in a test changed.
- [ ] Problems 1 to 8 and 10 are fixed, or their step is recorded as rejected, with the reason.
- [ ] The full suite passes, except `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, which failed before. `format-check` and `tidy` pass with no new `NOLINT`.
- [ ] The measured loss is within the limit, or no goal is claimed.
