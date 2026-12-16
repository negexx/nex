# Slice 3 architecture review: findings, dispositions and revised plan

14 December 2026. Status: **approved by the maintainer on 14 December 2026: D1 to D5 approved, D6 deferred (error-dense input: measure in steps 14a and 14b, then bring a concrete bounded-memory recommendation back before slice 3 closes), with two corrections (qualify the cause of the speedup, because the benchmark changed allocation strategy and span size together; never run the indented dump on a 100,000-term chain, use a linear-output digest).** The binding text is spec revision 4 and plan Revision 2. Input: the Codex brief (`Nex-Slice-3-architecture-review.md` and its archive), an independent review by an Opus (high effort) agent, and the orchestrator's own checks. Implementation is paused after step 4a, which is still uncommitted in this worktree and untouched by this review.

## 1. Verdict

The brief is mostly right and worth acting on, but its headline needs two corrections.

- **The 2x is allocation count, not "layout".** The current tree makes 1.0 to 2.5 heap allocations per type node (two `std::vector`s inside every node). The orchestrator and Opus measured this independently. The brief's time gap divided by those counts is a near-constant 66 to 87 ns per allocate-and-free pair, the cost of the Windows heap.
- **Candidate B (pooled lists) captures about 80 to 85 percent of candidate C's (compact rows) gain, keeps the approved design, and keeps memory lower than C once tokens are counted.** C is not needed in Slice 3.

Real defects found, whatever the storage decision: GCC does not compile the lexer, per-site depth counting does not bound the stack, an unclosed `(` or `[` at module level hides every later item, and an unclosed `{` cascades through later items.

## 2. What was verified, and how

| Claim | Result | Evidence |
|---|---|---|
| GCC rejects `std::ranges::shift_left` at `lexer.cpp:300` | **Reproduced** on the committed lexer (MinGW g++ 15.2) | orchestrator |
| Codex's fix `std::shift_left` is acceptable | **False**: it fails `modernize-use-ranges` under the project's `.clang-tidy`, and NOLINT is not allowed | orchestrator re-ran Opus's probe |
| Same-tree vs flat-recursive is a fair control | **Sound as a control**, but it isolates allocations, not "layout" or "traversal" | code read by orchestrator and Opus; allocation counts by Opus |
| `slice3` (counters, guard, checks) costs nothing over `same-tree` | **Confirmed** (11.25 vs 11.64 ms, 18.75 vs 19.01, 76.2 vs 72.5) | Codex logs |
| "Removing recursion made little difference" | True but uninformative: depth was at most 6 | code read |
| "+alloc:rpmalloc" explains the allocator | **Irrelevant**: that line describes how clang was built; the benchmark used the Windows CRT heap, as the Nex build does | Opus |
| Compact rows save 35 to 44 percent of memory | True against the current tree; **pooled lists (B) beat rows once rows' retained tokens are counted** | orchestrator benchmark, below |
| Lexer keyword buckets give +25.8 percent | Plausible as a constant factor on 121 small warm files; says nothing about `nex check` or large files | code read; not re-run |
| Module-level unclosed `(` hides later items | **Confirmed** at token level; already the OPEN item recorded in the ledger at step 3 | ledger, Codex, Opus |

### Orchestrator's independent storage benchmark

File: `layout-bench/layout_bench.cpp` in the session scratchpad (not in the repository). One recognizer over the real Nex lexer's tokens, instantiated over four storages. All four give the identical canonical trace on all three workloads. Workloads are Codex's generators (10,000 type aliases each). Allocation and byte counts are deterministic. Timings ran while another single-threaded job was active on a 12-core machine, so only **minimums** are quoted; a rerun on a quiet machine is still to be done.

| Storage | Heap allocations, repeated / mixed / unique | Retained bytes, tree structure only, repeated | Min ms parse + walk + free, repeated / mixed / unique (lexing removed) |
|---|---|---:|---|
| 4a layout (`std::vector` per node, 16-byte `Span`) | 80,082 / 148,613 / 520,091 | 4.40 MB | 9.1 / 10.0 / 44.1 |
| Naive arena (`std::pmr` monotonic) | 61 / 63 / 70 | **19.4 MB** | 5.2 / 7.4 / 33.6 |
| **Pooled lists, 8-byte local range (B)** | 138 / 148 / 157 | 2.14 MB | 2.8 / 3.5 / 16.8 |
| Compact rows (C) | 82 / 84 / 91 | 0.75 MB, plus 2.49 MB of retained tokens | 1.7 / 2.3 / 9.8 |

Reading: B removes 62 to 69 percent of build, traversal and free time and 99.8 percent of allocations. C removes a further 1 to 7 ms but keeps every token alive. A simple arena allocator is rejected: a monotonic arena never frees a growing vector's old storage, so memory grew 4.4 times. **Lexing is 29 percent of the total with today's tree, 57 percent with B and 69 percent with C (repeated workload)**, so after the storage fix the lexer is the next cost (about 150 MB/s on this input).

Limits of this benchmark: type aliases only, no expressions or statements, one machine, one allocator. B's gain mixes two changes (pooled lists and 8-byte ranges instead of 16-byte `Span`); the split between them is unmeasured. Direction should carry to the full grammar (every `PathExpr` allocates under the current layout), but the size of the effect on real code is not known and is expected to be smaller because lexing takes a larger share.

## 3. Disposition of every proposal

Adopt now = in the plan, before the next step. Experiment = bounded test with a pass rule. Defer = later slice or later in this slice. Reject = not done.

| # | Proposal (source) | Disposition | Reason | Affected | Fallback |
|---|---|---|---|---|---|
| 1 | GCC fix (3.A, Codex) | **Adopt, different fix**: `std::ranges::rotate(recent_, std::next(recent_.begin()))`, or copy with `views::drop(1)` | `std::shift_left` fails tidy | `lexer.cpp:300`; add `g++ -fsyntax-only` of the frontend to every step and one `gcc-debug` build and ctest at the 4a close | copy+drop form |
| 2 | Module-level recovery (3.B) | **Adopt rule R, needs your yes** (section 5, D3) | one NL the lexer emits itself at a real line break, invalid input only; no token invented; keeps NX0102 on the right line | `lexer.cpp`, `LexStats::recovery_breaks`, ADR 0010 addendum to 0005, step 10 | documented limitation pinned by a test |
| 3 | Side table of physical breaks plus restart (3.B) | **Reject** | same result as R with parser re-lexing and state snapshots | none | none |
| 4 | Unclosed `{` cascade (found by Opus) | **Adopt, needs your yes** (D4) | step 10's own "no cascade" check fails without it | `parser.cpp`, step 10 | accept the cascade, pin it |
| 5 | Item sync "depth 0 relative to the error" | **Clarify**: relative to the item's start (D5) | cascade inside struct, impl and interface bodies | spec line 85, step 10 | member-level recovery later |
| 6 | `>=` split vs range validator (3.C) | **Adopt a derived rule**: a non-boundary endpoint is valid only at `begin + 1` of a `>=` token, the node ending there has a `NamedType` with arguments on its right spine, and any node starting there is an error node. Add negative tests (inside an identifier, inside `==`, `<=`, `=>`, at an unsplit `a >= b`) | exact, no new tree data | 4b `syntax_check.cpp` | explicit list of split offsets in the tree |
| 7 | Stable-sort of diagnostics (3.D) | **Keep the sort, fix the claim** | syntax diagnostics are not themselves ordered (NX0103 is reported after the errors nested inside its statement), so Codex's merge idea is insufficient. The comment "Time is linear" (`parser.hpp:47`) overclaims: state "scan and parse linear, ordering O(d log d)" | `parser.hpp`, ADR 0010 | radix pass, later |
| 8 | Indented dump on deep chains; sibling-chain scans (3.D) | **Adopt**: never dump the 14a chain families; sibling scans are moot under A and B | would be quadratic output | 14a | none |
| 9 | Diagnostic memory blow-up on error-dense input (3.E) | **Measure now, defer the policy** (D6) | 144 B per `Diagnostic` plus a heap string for messages over 15 characters; only NX0002 at 4 GiB bounds it. Compact events need a `Diagnostic` or `ParseResult` change (support scope); a cap needs a contract decision | add an error-dense family to 14a and 14b | none |
| 10 | Depth accounting (3.F) | **Adopt one shared counter, needs your yes** (D2) | spec text: "one depth guard ... counted per level of nesting through the one guard"; per-site counting allows sites x 256 live frames; measured `parse_type` frame: MSVC Debug 840 B, Release 352 B; expressions will cost several frames per level against MSVC's 1 MB main-thread stack | `parser_depth.hpp`, step 11 inventory test, plan | per-site counting plus a total frame cap or `/STACK:8MB`, by ADR |
| 11 | Partial nodes after an error (3.F) | **Adopt arena rollback** at the failed region | postorder creation makes truncation safe; lets the validator require "every node reachable from `items()` exactly once" | `parser.cpp`, 4b validator | none |
| 12 | Index width (3.F) | **Defer**; a debug check in `SyntaxTree::append` | one token per byte already reaches 2^32 only at the 4 GiB limit | `syntax.hpp` | none |
| 13 | Candidate A (current) | **Fallback** behind the accessor | lowest complexity | none | n/a |
| 14 | **Candidate B (pooled lists)** | **Experiment now as a bounded checkpoint (4a')**, adopt if the pass rule holds | removes the allocations, keeps the approved model (typed arenas, variants, tree-local IDs, flat destruction) | `syntax.hpp`, `parser.cpp`, plan decision on list storage | A |
| 15 | Candidate C (compact rows) | **Defer past Slice 3** | gain over B is small, retains tokens, needs insertion or postorder for Pratt, changes spec Q1, needs a scan for the n-th child | spec, ADR | none |
| 16 | List handles and a read-only accessor, so storage can change later (4.1) | **Adopt now** | lets 4b's dump and validator be written once | `syntax.hpp`, 4b | none |
| 17 | 8-byte local range instead of a 16-byte `Span` per node and per path segment (missed by Codex; Opus deferred) | **Adopt with B** | the tree already holds the `FileId` (rule 1A); accessors return `Span` by combining them; 8 of every 16 bytes are redundant | `syntax.hpp`, accessors | keep `Span` |
| 18 | Keep Pratt; iterative operator stack | **Keep Pratt; reject the iterative stack** | no evidence either way for expressions | none | none |
| 19 | Explicit parse stack instead of recursion (2.2) | **Reject** | 9.22 to 9.01 ms is within noise at depth at most 6; bounded recursion with a guard is the spec | none | none |
| 20 | Interning and shape sharing (2.2) | **Reject** | the brief's own data: loses on mixed and distinct input | none | none |
| 21 | Keyword lookup by length (2.1) | **Experiment in 14b**, low priority | constant factor; `classify_word` walks 39 entries per identifier | `lexer.cpp` | keep |
| 22 | Perfect hash, SIMD, parallel lexing | **Defer** | unmeasured | none | none |
| 23 | Lexer throughput as a whole (orchestrator) | **Measure in 14b, decide then** | after the storage fix lexing is 55 to 70 percent of the time; about 150 MB/s on the test input | `lexer.cpp` | none |
| 24 | Grammar-derived generator, mutation properties, fuzz (5.1) | **Experiment in steps 9 and 10**; shrinker deferred | catches parser bugs that hand-written examples miss | tests only | none |
| 25 | Precedence oracle (5.1.4) | **Experiment in step 5**: print a random expression tree with minimal parentheses, parse it, compare modulo `Paren` nodes | no second parser needed | tests only | none |
| 26 | Source fidelity, `a /*x\ny*/ b`, comment retention (4.2) | **Defer** | comment retention is a spec non-goal; the existing token-partition property already holds; the `nl` inside a comment is the specified rule | none | none |
| 27 | Measurement discipline (5.2) | **Adopt**: deterministic allocation counts and retained bytes are the primary storage metric; wall clock is informational | timing here is noisy | 14a, 14b | none |
| 28 | Cross-edit reuse, shape reuse, dependency recording, ownership explanations, `nex explain`, `nex diff` (6.1 to 6.4) | **Defer all** | no evidence; the interfaces (tree-local IDs with a revision-aware `FileId`, no public AST) already keep them open | none | none |
| 29 | Tree height is not bounded by the depth guard (missed by Codex; found by Opus) | **Adopt**: record in ADR 0010, correct spec line 146 | binary, postfix and `catch` chains are loops that build left-deep trees of any height; every later recursive consumer must be iterative or bounded | spec risk row, ADR | none |

## 4. Revised architecture

Unchanged from the approved spec: handwritten lexer; recursive descent for declarations and statements; Pratt for expressions; typed arenas and variants; IDs local to their tree, paired with the revision-aware `FileId`; determinism; operation-count scaling gate; recovery at items and statements on grammar-aware `NL` tokens and braces with no synthetic closers; NX0104 at 256; no changes to `compiler/support/`.

Changes, each small:

1. **List storage (plan amendment, no spec change).** Node list fields become opaque handles into tree-owned pools: `IdList<TypeId>`, `NameList` for path segments, `List<ImportItem>`. Consumers read through `std::span<const T> SyntaxTree::list(handle) const` and never see a `std::vector` member. The parser gathers a parent's children in a reusable scratch stack and appends the finished list once, so lists never interleave. Nodes hold an 8-byte local range; accessors build a `Span` with the tree's `FileId`. The 4a layout stays as the fallback behind the same handles, so the choice is reversible.
2. **Depth: one counter (needs your yes).** One shared counter, one increment per nesting construct. Guards go where a level opens (`(` `[` `{`, call arguments, type arguments, prefix operator, `else if`, payload patterns, bodies). The `DepthSite` enum stays for tests and diagnostics. Functions in a recursion cycle that open no level carry the `misc-no-recursion` suppression and no guard. Step 11's inventory scan changes to: guards equal `DepthSite` values, a `static_assert` covers every site in the generator table, and every suppressed function is listed with the site that bounds its cycle.
3. **Recovery.** Rule R (lexer, invalid input only): with a line break pending, no brace or match body open, and the next token one of `pub fn struct enum interface impl import type const comptime @`, the lexer pops every open `(` and `[` (counted in `bracket_operations`), resets the base `match` counter, and emits the `NL` that rule 2 or rule 4 would have suppressed. `test` is excluded because it is contextual. This also fixes a leak the brief missed: `const c = match x` followed by `fn good() {` would let the brace of `good` be claimed as a match body. For an unclosed `{`: at a statement start, a token that cannot start a statement but starts an item or member ends the innermost function body, with one NX0102 and no inserted token.
4. **Tree validity.** Arena rollback at a failed region; validator requires every node reachable from `items()` exactly once; the split-token rule above.
5. **Portability gate.** GCC syntax check on every step and a `gcc-debug` build with tests at the 4a close, not only at step 15.

## 5. Decisions needed from you

| ID | Decision | Recommendation |
|---|---|---|
| D1 | Run the bounded storage checkpoint (4a') and adopt pooled lists with handles if its pass rule holds, otherwise keep the 4a layout behind the handles. No spec change, plan amendment only | Yes |
| D2 | Read spec 4A as one shared depth counter (stack bound is its purpose) instead of per-site counters | Yes |
| D3 | Rule R: the lexer emits an `NL` at a real line break before an item keyword when no brace is open, popping stale `(` and `[`. It amends ADR 0005's newline rules for invalid input only, so ADR 0010 gets an addendum. It adds no synthetic token | Yes |
| D4 | An item or member keyword at a statement start ends an unclosed function body, with one NX0102 and no inserted token. Say whether you count that as a "synthetic closer" under your 2B constraint | Yes, it inserts nothing |
| D5 | Clarify spec line 85: item sync depth is relative to the item's start, not to the error | Yes |
| D6 | Error cap or output budget for error-dense input (about 176 bytes per error byte in memory, so a 1 GiB file of `#` cannot be checked). Clang's default limit is 20 | Decide after the 14a and 14b measurements; needs its own ADR and a JSON contract decision |

## 6. Revised plan

Steps 1 to 3 are complete. Step 4a is finished by its implementer first, then verified and reviewed (correctness only; storage and depth are changed by the next two items).

| Step | Change |
|---|---|
| 4a (finish) | Verify and review as built. Then the amendments: GCC fix, shared depth counter and its guard-placement rule, one depth convention for all sites (the leaf counts), arena rollback, doc fixes (`parser.hpp` linear claim, `syntax.hpp` comment on child IDs, plan header cites spec revision 2) |
| **4a' (new, before 4b)** | List handles and the `list()` accessor; pooled lists with 8-byte ranges for `Path`, `NamedType` arguments and import lists; the experiment. Workloads: single-name types, repeated, mixed, distinct (10,000 each); imports with lists; 255-level nesting; an error in every item. Measures: allocations, requested and retained bytes, node sizes, plus identical behaviour on every existing test. Pass rule: all four hold: identical behaviour; at most 0.01 allocations per node on every workload (today 1.0 to 2.5); retained bytes no worse than the current layout; no time regression beyond the measured spread. Otherwise keep the current layout behind the handles. Result and numbers go to the ledger with the fallback |
| 4b | As planned, reading only through accessors. Adds the split rule with negative controls and "every node reachable exactly once". Dump stays indented; it is never run on 14a's loop-built chains |
| 5 | Pratt with expression lists built through scratch; guards only on nesting constructs; precedence oracle experiment; record Debug frame size per expression level |
| 6, 7, 8 | As planned; step 8 re-runs the deterministic storage table with the largest node variants |
| 9 | As planned, plus grammar-derived generator and mutation properties; assert `recovery_breaks == 0` on every corpus file and every accepted example of the reference |
| 10 | Recovery, with rule R, item sync at the item's depth, the statement-level item-keyword rule for an unclosed `{`, and the tests: `fn broken(` then two items (both parse, one NX0102 on line 1); the same with `[`; `@repr(C` then a struct; `const c = match x` then `fn good() {`; an unclosed `{` then two items; a broken struct member; real multi-line parameter lists and `f(\n test)` unchanged; LF and CRLF; error-dense input |
| 11 | Shared-counter inventory scan; mixed-site 255 / 256 / 257 / 100,000 on Debug and Release including msvc-debug, with the measured stack; 100,000-term chain through the iterative dump and validator |
| 12, 13 | Unchanged |
| 14a | Adds an error-dense family; the sort is documented outside the gate |
| 14b | Adds allocations per node, bytes per diagnostic, lexer throughput, and the keyword-bucket experiment |
| 15 | ADR 0010 records the storage result and numbers, rule R, depth accounting, the split rule, unbounded tree height and the ordering bound; corrects spec line 146 and the stale references |

Deferred to later slices: candidate C and other layouts; interning; incremental and cross-edit reuse; ownership explanations and `nex explain` / `nex diff`; comment and trivia retention and a formatter; error caps and compact diagnostic events (D6); local spans across the whole support layer and `ParseResult` carrying tokens; perfect hash, SIMD and parallel lexing; radix-sorted diagnostics; member-level recovery.

## 7. What would change these recommendations

- Pooled lists stay more than about 1.3 times slower than the flat prototype at equal allocation counts: plan candidate C as a later-slice ADR.
- `recovery_breaks` is above 0 on any valid program: drop rule R and keep the documented limitation.
- Measured stack at 256 levels in msvc-debug exceeds about half of 1 MB: raise the stack size or lower the limit, by ADR.
- You count ending a body without `}` as a synthetic closer: accept the cascade and pin it with a test.
- `ranges::rotate` is flagged by tidy under the MSVC compile database: use the copy-with-drop form.

## 8. Not verified

- No project build, tidy or ctest was run for this review; the tidy probes used MinGW headers.
- GCC linking was not tested; only compilation of the frontend and three test files with the strict flag set.
- My timings ran on a partly busy machine and cover only type aliases. A quiet-machine rerun is pending. Codex's logs were not re-run.
- Rule R's "no valid program changes" is a grammar inspection, not yet a test run. The corpus check in step 9 and the generator will test it.
- Expression stack frames are estimates; that code does not exist yet.
