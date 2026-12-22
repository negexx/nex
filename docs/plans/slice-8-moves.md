# Plan: slice 8, pull request 1 (moves and use after move)

Root of every path: `D:\nex\.claude\worktrees\slice-8\`. Paths below are relative to it. Read-only planning: nothing was built or run. "Clean" and "reported" predictions come from reading the lowering.

## 5. Open questions

No question blocks PR 1. Two items need the owner:

- **`.claude/CLAUDE.md`** will be wrong after PR 1 ("There is no ownership checker yet", 122/137 counts, the list of codes). No agent may authorize that edit. Ask the owner; it is in no step.
- **ADR 0018** (section 4) is written as *proposed* and needs the owner's acceptance.

Readings I made of ADR 0017 (the owner can veto):
- `files[0]?` and `holder.result?` with a non-`Copy` payload are NX0210, because the last projection is the payload.
- `match files[0] { f => .. }` is NX0211 and `match pair.first { f => .. }` is NX0210, because the borrowed path's last projection decides.
- A bare borrowed scrutinee is NX0211 for a `read` or `edit` parameter, else NX0210.

## 1. Approach

Close the graph gaps first. Then `ownership::check` lowers one graph at a time, verifies it in resolved mode, checks it and drops it. Moves use a forward "maybe moved" analysis: one bit per root (a local or owned temporary), union at joins, 64 roots per batch, sparse worklist. A payload move marks its root. Only for roots with a violation does a linear backward pass find the first use each move reaches. The driver calls it once, after a clean `analyze` and before any `--emit` form.

Rejected:
- **Block-by-root bit matrix:** quadratic memory.
- **Walking the syntax again:** ruled out by the spec.
- **A separate bit per payload:** the only accepted payload moves are by `?`/`catch`, which consume the whole `Result`.
- **One forward flood per move:** quadratic for one move followed by many uses, or many moves of one root.
- **Pruned SSA now:** the spec keeps it as the fallback.
- **New verifier rules for double moves:** the dataflow finds them on every path (ADR 0015 leaves this to slice 8).

## 2. Steps

All steps run in order: they share headers, goldens and one build directory. There are no independent groups. Steps 5, 6 and 7 must be verified together at the end of 7, when the corpus first exercises the checker.

Every step:
- Exclusive resource: `build/` of the `clang-cl-release` preset.
- The check runs from a shell with `vcvars64` and LLVM 23.1.7 on `PATH`, after `cmake --preset clang-cl-release`.
- **BUILD** = `cmake --build --preset clang-cl-release -j 6 --target all format-check` (strict warnings are errors). `ctest` always uses `-j 6`. No tidy before step 10.
- Write the listed tests first.

### S1. Prefactor: facts the graph must carry (no behaviour change)
- **Change**
  - `graph.hpp`: `enum class ArgumentMode { take, read, edit, open }` replaces `lent`. Add `bool reassignable{};` to `Local` (true for `var` only) and `bool pattern{};` to `Read` (a match pattern made it).
  - `lower_values.cpp`: `argument_mode()` maps read to read and edit to edit. `take` and `read` get a trailing `bool pattern = false`.
  - `lower.cpp`: set `reassignable = binding.kind == BindingKind::var`.
  - `lower_control.cpp`: `bind(..., bool pattern)`, true from `lower_arm`, false from `start_handler`.
  - Move `Named`, `add_place`, `names_of`, `names_in` out of `verify.cpp`. `verify.cpp` uses the new header.
- **Interface** (`flow/mentions.hpp`, namespace `nex::analysis::flow::detail`)
  - `struct Mentions { std::optional<TempId> defined; std::vector<TempId> read; std::vector<LocalId> locals; };`
  - `Mentions mentions_of(const Instruction&)`, `Mentions mentions_of(const Terminator&)`, `std::vector<std::vector<Mentions>> mentions_in(const Graph&)`
- **Files**
  - Create: `compiler/analysis/flow/mentions.hpp`, `compiler/analysis/flow/mentions.cpp`
  - Modify: `compiler/analysis/CMakeLists.txt`, `compiler/analysis/flow/graph.hpp`, `compiler/analysis/flow/lowering.hpp`, `compiler/analysis/flow/lower.cpp`, `compiler/analysis/flow/lower_values.cpp`, `compiler/analysis/flow/lower_control.cpp`, `compiler/analysis/flow/verify.cpp`, `tests/unit/flow_graph_test.cpp`, `tests/unit/flow_print_test.cpp`, `tests/unit/flow_verify_test.cpp`, `tests/unit/flow_lower_test.cpp`, `tests/unit/flow_handling_test.cpp`
- **Tests:** `FlowLower.ABindingRecordsLetOrVar`, `FlowLower.ReadAndEditArgumentsAreToldApart`, `FlowHandling.OnlyAMatchPatternMarksItsRead` (pattern true, `catch |e|` false). In existing tests `lent` becomes `read`. Printed text is unchanged.
- **Blocked by:** none. **Rating:** easy, low.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^Flow" -LE slow`

### S2. `T` moves; constraint calls take the signature's modes
- **Change** (`modes.cpp`)
  - `copyness`: a `generic_param` without `Copy` is `Copyness::no`; `open` stays for `error` and `handed_off`.
  - `call_modes`: when the site is a `SigId`, return `receiver_mode(tree.sig(id).data.receiver)` and the modes of `tree.sig(id).data.signature.params`. Change `param_modes` to take the parameter list. Fix the comment in `modes.hpp`.
- **Goldens** (nothing else in them may change)
  - `flow_lower_test`: `Box.mine` and `Box.other` print `move`. `ACallThroughAConstraintNamesTheSignature`: `%1: T = borrow read x` with no begin or end-scope, `%2: u8 = copy n`.
  - `flow_index_test`: `TheBaseOfAParameterReceiverIsBorrowedToItsMode` prints `borrow read` for `%1` and `%4` with no markers. `TheBaseOfALengthIsBorrowedToRead`: `%1: T = borrow read w`, no markers.
  - `flow_builder_test`: the copyness row for a plain `T` becomes `no`.
- **New tests:** `FlowLower.AConstraintCallUsesEditAndTakeModes` (`edit fn` receiver is `borrow edit`, `take` parameter is `move`), `FlowLower.AStaticConstraintCallHasNoReceiver`.
- **Files**
  - Modify: `compiler/analysis/flow/modes.hpp`, `compiler/analysis/flow/modes.cpp`, `tests/unit/flow_lower_test.cpp`, `tests/unit/flow_index_test.cpp`, `tests/unit/flow_builder_test.cpp`
- **Blocked by:** S1. **Rating:** medium, medium.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^Flow" -LE slow`

### S3. Every accepted graph verifies in resolved mode
- **Change**
  - `omitted_defaults`: give the default temporary the field's **declared** type (`Option<T>`), not `handed_off_`; remove `own` and `instance`. The tables are const and cannot intern the substituted type. The aggregate consumes the value at once, and NX0602 forbids views in user generics, so no ownership rule needs more. Golden: `%1: Option<T> = default main.Slot.item`; rename the test `ADefaultOfAnInstanceHasItsDeclaredType`.
  - `emit_cfg` verifies in `VerifyMode::resolved`.
  - Switch `built` to `resolved` in `flow_fixture.hpp` `lowered()`, `flow_closure_test.cpp`, `flow_scaling_test.cpp`. Keep `built` in `flow_builder_test.cpp` and `flow_verify_test.cpp`.
  - New table test `AnalysisGenericBodies.NoOpenFormReachesTheGraphs`: each row has a diagnostic or lowers and verifies in resolved mode.

| Program form | Expected |
|---|---|
| `x == nothing()`, `x: T` | NX0404 |
| `list[nothing()]` | one or more errors |
| `for i in 0..nothing()` | one or more errors |
| `n += nothing()` | one or more errors |
| `x?`, `x: T` | NX0502 |
| `T.x`, `T.x.go()` | NX0301 |
| `one.x`, `one` a function | an error |
| `let x = nothing()`, `id(nothing())` | accepted, resolved |

  - If `one.x` is accepted, add a final `else` in `Walker::unresolved_path` (`expressions.cpp`): `report(kTypeMismatch, before_at, "`<name>` is a function, which can only be called")` when `named.kind == SymbolKind::function`. If any other row is accepted with an open mark, stop and report it.
- **Files**
  - Modify: `compiler/analysis/flow/lower_aggregates.cpp`, `compiler/analysis/flow/print.cpp`, `compiler/analysis/flow/flow.hpp`, `compiler/analysis/expressions.cpp` (only for the case above), `tests/unit/flow_fixture.hpp`, `tests/unit/flow_aggregate_test.cpp`, `tests/unit/flow_closure_test.cpp`, `tests/unit/flow_scaling_test.cpp`, `tests/unit/analysis_generic_bodies_test.cpp`
- **Blocked by:** S2. **Rating:** medium, medium.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^(Flow|AnalysisGenericBodies|nex_emit)" -LE slow`

### S4. One graph at a time
- **Interface** (`flow.hpp`)
  - `void visit_graphs(const SourceMap&, const names::Package&, const names::Resolution&, const Analysis&, const std::function<void(Graph)>& visit);` Same order as today; `build_graphs` becomes a call of it.
  - `std::optional<std::string> fault_of(const Graph&, const SourceMap&, const names::Resolution&, const TypeTable&);` The first resolved-mode problem in `emit_cfg`'s text; `emit_cfg` calls it.
  - `context.hpp`: declare `Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out);` in `nex::analysis::detail`, moved out of the anonymous namespace of `context.cpp`.
- **Tests:** `FlowClosure.VisitingGivesTheGraphsOfTheSet` (same printed bytes, same order). `EmitNamesTheFirstProblem` stays unchanged.
- **Files**
  - Modify: `compiler/analysis/flow/flow.hpp`, `compiler/analysis/flow/lower.cpp`, `compiler/analysis/flow/print.cpp`, `compiler/analysis/context.hpp`, `compiler/analysis/context.cpp`, `tests/unit/flow_closure_test.cpp`
- **Blocked by:** S3. **Rating:** easy, low.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^(Flow|Analysis|nex_emit)" -LE slow`

### S5. The move checker: NX0203
- **Interface**
  - `codes.hpp`: `kUseAfterMove = DiagnosticCode::code<203>()`
  - `ownership/ownership.hpp`, namespace `nex::analysis::ownership`: `std::expected<std::vector<Diagnostic>, std::string> check(const SourceMap&, const names::Package&, const names::Resolution&, const Analysis&, std::size_t max_diagnostics);` Unexpected is the `fault_of` text: an internal error.
  - `ownership/moves.hpp`, namespace `...::ownership::detail`:
    - `struct Violation { DiagnosticCode code; Span at{}; std::string message; std::vector<RelatedLocation> related; };`
    - `struct Findings { std::vector<Violation> kept; std::size_t left_out{}; std::optional<Span> first_left_out; };`
    - `Findings check_moves(const flow::Graph&, const names::Resolution&, std::size_t limit);`
- **Reuse:** `flow::consumed`, `flow::reachable`, `flow::detail::successors`, `mentions_of`, `not_reported_note`.
- **Events** (reached blocks only, instruction order; terminators are uses only)
  - *Move:* a `Read{move}` of a bare local; a temp in `consumed()` whose `owned` is true; a `Read{move}` whose last projection is `payload`, marking its root local or owned temp.
  - *Whole write:* `Begin`, `EndScope`, a definition, `Init` of a local, `Store` to a bare local.
  - *Use:* every other mention of the root, including a projected `Store`, a `CaseTest`, and a move itself.
  - Transfer: use, then move sets the bit, then whole write clears it. A use alone leaves the bit as it is (changed after review: clearing it hid an earlier use in a loop).
- **Items:** each root with a move. Skip one with a single mention that a whole write precedes in the same block. Batches of 64 by index; the worklist starts at blocks with a move; reset only touched blocks.
- **First use per move:** for a root with violating uses, take them in source order `(span.begin, block, instruction)`. Walk backward from each over predecessors, each point visited once. A whole write or a move stops the walk, and a plain use does not. A move records this use as its first (if unset) and stops it. Total linear per root.
- **Where it is reported:** at that first use `u`. Exception, for the reference's next-pass rule: if `u` comes before move `m` in the source and `m` is reachable from `u` with no whole write between (one forward flood per distinct `u`, ignoring uses), report at `m`. A move that is its own first use is reported at itself. Take moves in source order; drop a later report with the same code and span.
- **Limit:** order roots by first violating use, process the first `limit`; each remaining root counts as one left out at its first violating use. `check` passes the remaining limit to each graph and appends one `not_reported_note` when any were left out. With `kNoDiagnosticLimit`, process all.
- **Text:** `` `p` is used after it was moved ``; at the move itself `` `p` is moved again on a later pass of the loop ``; a nameless root is `this value`. One related location, chosen by what consumes the moved temporary (one scan of the graph, only when something is reported):

| Consumer | Related span | Message |
|---|---|---|
| `take` argument | the call | ``moved here: the parameter of `f` is `take` `` |
| Receiver | the call | ``moved here: `close` takes its receiver`` |
| Init of a binding | the Init | ``moved here, into `x` `` |
| Init of `$ret` | the Init | ``moved here, by `return` `` (`` `throw` `` for `Wrap::err`) |
| Init of a join local | the Init | `moved here, as the value of this branch` |
| Store | the Store | `moved here, by this assignment` |
| Aggregate | the Aggregate | `moved here, into a new value` |
| Case-tested | the move | ``moved here, by `?` or `catch` `` |
| Nothing | the move | ``moved here, by `_ =` `` |
| Anything else | the move | `moved here` |

  Append `, in an earlier pass of the loop` when reported at `m` through the loop rule.
- **Tests** (`ownership_moves_test`, suite `OwnershipMoves`): code, line and related text for every rejected and accepted NX0203 block of reference sections "Copy types" to "Take arguments of failing calls", except those that need a loan (`nested`). Also:
  - `_ = r` then `r?`; `match files.try_push(file)` with a use in `.err`; `var` restored on one branch; code after `return` is silent
  - one move, then a use in each of two branches: one report, the first
  - `for { peek(p); consume(p) }`: one report, at `consume`; `for { consume(p); consume(p) }`: one report, at the second
  - `holder.f = eat(holder)`: at the assignment, without the loop text
  - generic `T` moved twice; the same callee with two different bodies gives equal caller diagnostics
  - `let body = input[1..]` then `return payload(body)?` is clean
  - hand-built with `Draft`: a temporary defined before a loop and consumed in it; a payload moved twice in a row, after a join, and in a loop
  - limit 1 with three bad roots: one error and "2 further errors were not reported"
- **Files**
  - Create: `compiler/analysis/ownership/ownership.hpp`, `compiler/analysis/ownership/ownership.cpp`, `compiler/analysis/ownership/moves.hpp`, `compiler/analysis/ownership/moves.cpp`, `tests/unit/ownership_moves_test.cpp`
  - Modify: `compiler/analysis/CMakeLists.txt`, `compiler/analysis/codes.hpp`, `tests/unit/CMakeLists.txt`
- **Blocked by:** S4. **Rating:** hard, high.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^OwnershipMoves"`

### S6. What may not be moved: NX0210, NX0211
- **Interface**
  - `codes.hpp`: `kPartialMove` (210), `kMoveOfBorrowed` (211)
  - `ownership/places.hpp`: `class MoveRules { public: explicit MoveRules(const flow::Graph&); std::optional<Violation> rejected(const flow::Read&, Span) const; };` It indexes each loan temp's defining `Read` once.
- **Rules for `Read{move}`, in order**

| Place moved | Result | Message |
|---|---|---|
| Last projection `element` | NX0211 | `an element cannot be moved out of its array or buffer` |
| Last projection `field` | NX0210 | `a field cannot be moved out of its value` |
| Last projection `payload`, `pattern` true | NX0210 | ``a pattern cannot move out a payload that is not `Copy` `` |
| Last projection `payload`, root a loan | NX0210 | `a payload cannot be moved out of a value that is only borrowed here` |
| Last projection `payload`, otherwise | accepted | |
| Bare parameter or `self` whose mode is not `take` | NX0211 | `` `r` is lent to this function, so it cannot be moved `` |
| Bare loan | follow its defining reads to a projection or root: element NX0211; other projection NX0210; `read`/`edit` parameter NX0211; else NX0210 | `a borrowed value cannot be moved out of its place` |
| Anything else | accepted | |

  - A rejected move is a use but sets no bit. Its violation joins the ordered findings and the limit. The span is the instruction's.
- **Tests** (`ownership_places_test`, suite `OwnershipPlaces`)
  - every row; `pairs[0].first` NX0210; `let g = files[0]` NX0211 with an owned and a lent root; `return w` for `edit w: ViewMut<u8>`
  - `r?`, `r catch x`, `_ = r` on a `read` parameter; `holder.result?`; `match r { s => .. }` with `take r` and with a read `r`
  - clean: `match make() { s => keep(s) }`, `match match k {..} { v => keep(v) }`, `.found(_)`, `r?` with `take r`, `Copy` payloads, `take fn` returning `self`
  - a rejected move followed by a use gives one report
- **Files**
  - Create: `compiler/analysis/ownership/places.hpp`, `compiler/analysis/ownership/places.cpp`, `tests/unit/ownership_places_test.cpp`
  - Modify: `compiler/analysis/ownership/moves.cpp`, `compiler/analysis/codes.hpp`, `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- **Blocked by:** S5. **Rating:** medium, high.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^Ownership"`

### S7. `nex check` reports it; the corpus requires it
- **Change**
  - `check_semantics` (`tools/nex/check.cpp`): after `analyze` with no error, call `ownership::check(..., max_errors)`. Unexpected gives `kInternalStatus` and `nex: internal error: {}\n`, as `emit_graphs` does. If the result has an error, `finish` with it. Otherwise emit or finish as today.
  - `run_corpus_case.cmake`: the reported-code regex becomes `^NX(010[1-3]|020[1-9]|021[01]|030[1-6]|0[4-7][0-9][0-9])$`. New optional `-DPENDING=ok`: legal only for a `fail/` case expecting NX02xx, any other value stops with an error; `named_run` stays empty, so the case must be clean. Update the header comment.
  - `corpus_pending.cmake`: `nex_corpus_pending`, the 25 cases below. `CMakeLists.txt` passes `-DPENDING=ok` for them and stops the configure if an entry is not a case.
- **Pending (all `fail/<name>.nex`, each with exactly: empty document, exit 0):** assign_to_let_binding, catch_fallback_owner_consumed_while_live, catch_fallback_view_of_local, edit_argument_and_converted_mention, edit_param_holds_view, exchange_same_buffer_twice, indexed_write_edit_in_index, indexed_write_edit_in_value, indexed_write_move_in_value, inspect_clear_while_view_live, nested_edit_in_call, nested_move_in_call, result_error_holds_view, result_error_holds_view_local, return_binding_with_local_origin, return_binding_with_other_origin, row1_return_view_of_local_array, row3_clear_before_view_last_use, select_field_returns_scratch, view_of_temporary_bound, viewmut_blocks_read, viewmut_from_read_origin, viewmut_read_parameter_passed_on, viewmut_read_parameter_written, viewmut_result_no_eligible_parameter.
  - If one gives exactly its expected code and line, remove it from the list. If it gives anything else, stop and report it.
- **Now required (12):**
  - NX0203: discard_then_question, match_arm_moves_binding, match_arm_value_merge, result_moved_by_question_twice, row4_move_on_branch_then_read, take_and_read_same_binding, use_after_close, use_after_failed_try_push, use_after_try_push
  - NX0210: partial_move_out_of_struct
  - NX0211: move_out_of_edit_parameter, question_on_read_parameter
- **Controls:** fixture `pending.nex` (expects NX0201, is clean). Tests `nex_runner_accepts_pending_case`, `nex_runner_rejects_pending_case_with_a_diagnostic`, `nex_runner_rejects_missing_ownership_diagnostic` (no `PENDING`: "exits 0, expected 1"), registered by hand as `nex_runner_rejects_missing_type_diagnostic` is.
- **Unit tests** (`check_command_test`): NX0203 in JSON with one related location; text form shows the move; `--emit=interface` and `--emit=cfg` on a rejected program print the diagnostic, status 1; `--max-errors=1` gives one error and the note.
- **Files**
  - Create: `tests/e2e/corpus_pending.cmake`, `tests/e2e/fixtures/corpus_pending/fail/pending.nex`
  - Modify: `tools/nex/check.cpp`, `tests/e2e/run_corpus_case.cmake`, `tests/e2e/CMakeLists.txt`, `tests/unit/check_command_test.cpp`
- **Blocked by:** S6. **Rating:** medium, high.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^(nex_|CheckCommand|PackageCommand|Ownership)"`

### S8. Corpus cases, reference, registry, records
- **New cases** (expected line = the offending line)

| Case | Expect | `covers:` |
|---|---|---|
| `fail/move_in_loop.nex` | NX0203 | rule.moves-in-loops |
| `fail/generic_value_moved_twice.nex` | NX0203 | rule.generic-moves (new) |
| `fail/pattern_binds_owned_payload.nex` | NX0210 | rule.partial-moves |
| `fail/partial_move_through_element.nex` (`pairs[0].first`) | NX0210 | rule.partial-moves |
| `fail/match_binds_borrowed_whole.nex` (`take r`) | NX0210 | rule.match-whole-binding (new) |
| `fail/move_out_of_element.nex` | NX0211 | rule.move-out-of-borrowed |
| `fail/return_edit_viewmut.nex` | NX0211 | rule.move-out-of-borrowed |
| `pass/match_binds_temporary.nex` (also a wildcard) | ok | rule.match-whole-binding |
| `pass/subview_through_question.nex` | ok | rule.subview-through-question (new) |
| `pass/moves_in_unreachable_code.nex` | ok | rule.unreachable-code (new) |

- **Counts:** 132 cases, 147 files, 44 pass, 88 fail, 81 semantic. Update `corpus_parse_test.cpp`, `tests/e2e/CMakeLists.txt`, the usage comment in `run_corpus_case.cmake`, and the prose. Record the `recovery_fuzz_test.cpp:751` digest again; only the corpus inputs may explain the change.
- **Documents**
  - `reference.md`: line ~344, say what is checked now and what is not. Add ADR 0017's PR 1 rows: whole binding of a borrowed scrutinee, a temporary scrutinee moves, the code for each taken value, no ownership diagnostics in unreachable code, a value is needed on every incoming path. In "Moves in loops": one report per move, at the move when it repeats.
  - `diagnostic-codes.md`: NX0203, NX0210, NX0211 enforced (NX0203 without loans); other NX02xx not yet.
  - `conformance-corpus.md`: run codes, pending list, counts (`nex_runner_*` is 56: 12 accept, 44 reject).
  - `architecture.md`: ownership stage after types, graphs built for every check, one at a time.
  - `features.md` and `tests/conformance/README.md`: status and counts. `docs/language/README.md:11`: counts.
  - ADR 0015: mark closed the open points on payload moves, whole borrowed scrutinees and the "For slice 6" forms; note that the driver verifies in resolved mode.
  - ADR 0014: correct the note that `transfer?` is live.
  - Create ADR 0018 (section 4).
- **Files**
  - Create: the ten cases under `tests/conformance/`, `docs/decisions/0018-move-checking.md`
  - Modify: `tests/conformance/coverage.txt`, `tests/conformance/README.md`, `tests/unit/corpus_parse_test.cpp`, `tests/unit/recovery_fuzz_test.cpp`, `tests/e2e/CMakeLists.txt`, `tests/e2e/run_corpus_case.cmake`, `docs/language/reference.md`, `docs/language/features.md`, `docs/language/README.md`, `docs/contracts/diagnostic-codes.md`, `docs/contracts/conformance-corpus.md`, `docs/architecture.md`, `docs/decisions/0014-generics.md`, `docs/decisions/0015-control-flow-form.md`
- **Blocked by:** S7. **Rating:** medium, medium.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "corpus|Corpus|Fuzz|^Flow|^nex_" -E Scaling`

### S9. Scaling tests for moves
- **Change:** `ownership_scaling_test`, `LABELS slow TIMEOUT ${nex_scaling_timeout}`, pattern of `flow_scaling_test.cpp`; the timeout is the assertion. Each test times `ownership::check` alone and prints it.
  - `ManyBindingsEachMovedOnABranch`: 20,000 `take` parameters, each consumed in its own `if flag`; clean
  - `ManyTakeArguments`: 10,000 bindings moved in one call; clean
  - `LoopsNestedToTheDepthLimit`: `kMaxDepth - 2` loops with a moved, restored `var` at each level, 100 nests; clean
  - `OneMoveBeforeManyBranchesThatUseIt`: 50,000 `if flag { peek(p) }`; exactly one NX0203
  - `ManyMovesOfOneValueInALongElseIfChain`: 50,000 arms, then one use; exactly one NX0203
- If one times out, stop and report the times. Do not shrink sizes or raise the limit.
- **Files**
  - Create: `tests/unit/ownership_scaling_test.cpp`
  - Modify: `tests/unit/CMakeLists.txt`
- **Blocked by:** S7 (after S8 in order). **Rating:** medium, medium.
- **Check:** BUILD `&& ctest --preset clang-cl-release -j 6 -R "^OwnershipScaling"`

### S10. Final gate
- **Change:** fix what tidy finds, in code or tests; no new `NOLINT`. Record results in the change file.
- **Files**
  - Modify: `docs/changes/slice-8-ownership.md`, and files from S1 to S9 that tidy names
- **Blocked by:** S9. **Rating:** easy, medium.
- **Check:** BUILD `&& cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0 && ctest --preset clang-cl-release -j 6`
- Not covered: `msvc-*` and `gcc-*`. Earlier slices found C4365 warnings only on `msvc-debug`. Ask the owner before that longer run.

## Review focus: failure inputs

| Input | Must give | Step |
|---|---|---|
| `for { peek(p); consume(p) }` | one NX0203, at `consume` | S5 |
| `holder.f = eat(holder)`, no loop | NX0203 at the assignment, no loop text | S5 |
| Payload moved twice, straight and through a back edge (hand-built) | NX0203 | S5 |
| `match r { s => keep(s) }` with `take r`, against `match make() { s => keep(s) }` | NX0210; clean | S6 |
| `struct Slot<T> { item: Option<T> = .none }`, `Slot {}` used as `Slot<u8>` | clean, never status 70 | S3 |

## Acceptance map (PR 1 part)

| Criterion | Step |
|---|---|
| S8-MOVE; `payload(body)?` clean | S5, S8 |
| S8-OWN; code for each value taken out | S6, S8 |
| 12 cases reported, 25 pending exact, every `pass/` clean | S7 |
| PR 1 rows of ADR 0017, Clarifications 3 and 8 | S5, S6, S8 |
| A callee's body changes no caller diagnostic | S5 |
| ADR 0015 open forms rejected or resolved | S3 |
| `let`/`var`, `read`/`edit`, `T` moves, constraint modes | S1, S2 |
| Table row 4 | S7 |
| Scaling | S9 |
| Documents change with the rule | S8 |

PR 1 has no consumer yet for `Local::reassignable` and the `read`/`edit` split. They are there because the spec's delivery section puts them in PR 1; PR 2 reads them.

## 3. Risks

| Risk | How noticed | Back-out |
|---|---|---|
| A valid program rejected | `pass/` cases, accept tests beside each rule | Remove the call in `tools/nex/check.cpp`, add the 12 cases and S8's new `fail/` cases to the pending list |
| A valid program reaches status 70, since every check now verifies graphs | S3 closure in resolved mode, S7 corpus | Same call |
| Slow with very many long-lived moved values (roots x blocks / 64) | S9 | Spec's fallback: pruned SSA |
| A pending case is not clean (read, not run) | S7 fails on that case | Rule in S7 |
| `nex check` slower and larger on big packages | S9 times; one graph is held at a time | Same call |
| The "further errors" note counts an unprocessed value once | Documented in ADR 0018 | None needed |

No step writes persistent data; each reverts by itself in reverse order.

## 4. Decisions that need an ADR

One: `docs/decisions/0018-move-checking.md`, status proposed:
- one bit per root, 64 at a time, and why payloads need none of their own
- one report per move: its first use in source order, or the move itself when a loop repeats it
- the meaning of the note's count
- a default in a generic instance keeps its declared type in the graph (slice 9 may need the substituted one)
- the readings listed under Open questions

Before S8, confirm that number 0018 is free; I saw nothing above 0017 but did not list the directory.

## Missing evidence

- Nothing was run. The "25 clean" and "12 reported" lists come from reading.
- Whether `one.x` is reported today is unconfirmed; S3 has the rule for both outcomes.
- I did not open every document line that repeats the counts. In S8, search `docs/` and `tests/` for `122`, `137` and "no ownership checker".
