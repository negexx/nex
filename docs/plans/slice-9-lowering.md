# Plan: slice-9-lowering

Every path is relative to the repository root. I only read the code. I ran no build or test, so test names and expected results are predictions from reading.

## Open questions
None block the work. Two points for the owner to confirm. The plan proceeds on these choices, and both are cheap to change.
- **New code:** group 10 "lowering", `NX1001`, "not lowered yet: a limit of this compiler, not a rule of the language".
- **From-end bound past the length** (`v[^9]`, `v[..^9]` with a short `v`): the reference lists no separate trap. The plan uses kind `index` for an index and `range` for a range, not `overflow`.

**Coordination:** the session status showed `slice-8-origins` in progress and `slice-8-call-loans` not started. Steps 3 and 5 edit `compiler/analysis/ownership/`. Do not run them beside work in that directory.

## Approach
Four additions, joined by a thin driver option:
- `nex_ir`: a slot-based typed IR.
- A cleanup plan per graph in `nex_analysis`.
- `nex_lower`: visits the graphs again after ownership succeeds.
- `nex_ir_eval`: the test interpreter.

Every graph local and temporary becomes a slot. Drops, flag tests, checks and moves are explicit instructions.

Rejected alternatives:
- **Cloning blocks per held set, or drops the interpreter skips:** the spec rejects both.
- **Lowering constant initialisers as IR functions:** untyped constants need exact arithmetic, and views of constants need static storage.
- **Ordering drops by `EndScope` order alone:** wrong for `catch` and `match` join locals.
- **Reusing `analysis::TypeTable` in the IR:** it breaks "`nex_ir` depends on `nex_support` only", and the table is const after analysis.

## Shared definitions
**Commands**, in a `vcvars64` shell with LLVM 23.1.7 first on PATH:
- **BUILD** = `cmake --preset clang-cl-release && cmake --build --preset clang-cl-release -j 6 --target all format-check`
- **TEST(re)** = `ctest --preset clang-cl-release -j 6 -LE slow -R "re"`

Tests come first in each step. Register new test files in `tests/unit/CMakeLists.txt`.

**IR (`nex::ir`)**
- IDs: `TypeId`, `StructId`, `EnumId`, `GlobalId`, `FunctionId`, `SlotId`, `BlockId`, each `{std::uint32_t index}`.
- Types: void, bool, i8 to i64, u8 to u64, isize and usize (64-bit), array, view, view_mut, str, reference, struct, enum, buffer, string, file. `Option`, `Result`, `IoError` and `AllocError` are enums.
- `Place{root: SlotId|GlobalId, steps: deref|field|element|payload}`.
- Instructions, each with a `Span`:

| Group | Instructions |
|---|---|
| Values | `const`, `copy`, `move`, `neg`, `not`, `add`, `sub`, `mul`, `div`, `rem`, compare, `convert` (the verifier requires that the target holds every source value) |
| References | `ref`, `view`, `subview`, `len` |
| Checks | `check_index`, `check_range`, `check_bound{kind}`, `check_assert` |
| Building | `aggregate`, `call`, `call_builtin`, `set_case` (the first three take a destination place) |
| Other | `drop`, `fail_test` |

- Terminators: `jump`, `branch`, `case_test`, `return`, `unreachable`.
- `enum class TrapKind { overflow, zero_divisor, index, range, assertion, no_capacity }`.
- A flag is an ordinary `bool` slot.

**Cleanup type:** Buffer, String, File, or a type that holds one by field, payload, element, `Option` or `Result`. The answer is memoised and iterative, and Buffer answers yes without looking inside.

## Steps

**1. IR data model, printer and verifier.** The printer gives module and source order and no pointers or IDs that depend on input order. The verifier checks IDs, place and operand types, one terminator per block, and that `drop` targets a cleanup type.
- Files: Create `compiler/ir/CMakeLists.txt`, `compiler/ir/ir.hpp`, `compiler/ir/types.cpp`, `compiler/ir/print.cpp`, `compiler/ir/verify.cpp`, `tests/unit/ir_fixture.hpp`, `tests/unit/ir_print_test.cpp`, `tests/unit/ir_verify_test.cpp`; Modify `CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Interface:
  - `TypeId TypeTable::intern(Type)`
  - `bool needs_cleanup(const Module&, TypeId)`
  - `std::string print(const Module&)`
  - `std::vector<Problem> verify(const Module&)`, with `Problem{FunctionId, BlockId, std::string message}`
- Reuse: `support/source_map.hpp` (`Span`), `support/compact_optional.hpp`; layout and tests modelled on `flow/print.cpp` and `flow/verify.cpp`
- Exclusive resources: build directory; root and unit CMake files
- Blocked by: none
- Rating: medium, medium failure cost
- Check: BUILD, then TEST(`^Ir(Print|Verify)\.`)

**2. Interpreter and fakes, on hand-built IR.** Every value node is held or empty.
- Faults: `copy`, `move` or `drop` of an empty value; overwriting a held cleanup value; returning while an owned slot still holds one (references from `edit` parameters are exempt); calling a function without a body.
- Moving a payload empties the whole root.
- A destination under `payload` counts as held only after `set_case`.
- Drops walk fields, payloads and elements in reverse.
- A trap ends the run at once, with no further event.
- The call stack is explicit, not C++ recursion.
- Files: Create `tests/ir/CMakeLists.txt`, `tests/ir/eval.hpp`, `tests/ir/eval.cpp`, `tests/ir/fakes.hpp`, `tests/ir/fakes.cpp`, `tests/unit/ir_eval_test.cpp`; Modify `tests/CMakeLists.txt` (`add_subdirectory(ir)` before `unit`), `tests/unit/CMakeLists.txt`
- Interface, in `nex::ir::eval`:
  - `Script{std::set<std::uint32_t> failing_opens, failing_closes, failing_allocations}` (0-based call counts)
  - `Limits{std::uint64_t steps = 1'000'000; std::uint32_t depth = 1'000}`
  - `Outcome{std::variant<Value, Trap, Fault, LimitReached> end; std::vector<Event> events; std::vector<Failure> failures}` (a count until the final review; `Failure{Span site; std::vector<Value> values}`)
  - `Trap{TrapKind, Span}`
  - `Event{EventKind opened|closed|cleaned|allocated|called, std::uint32_t resource, std::string name}`; `called` records entry to a user function
  - `Outcome run(const Module&, FunctionId, std::vector<Value> arguments, const Script&, const Limits& = {})`
  - View values keep their storage identity, offset and length
- Reuse: step 1; no existing interpreter found after searching interpreter, eval, execute
- Exclusive resources: build directory; `tests/unit/CMakeLists.txt`
- Blocked by: 1
- Rating: hard, high failure cost
- Check: BUILD, then TEST(`^IrEval\.`). Covers IR-FAULT, minimum / -1 and % for each signed width, and unbounded recursion giving `LimitReached`

**3. Prefactor: one shared event scanner, no behaviour change.** Move `EventLog` out of `moves.cpp`. `check_moves` treats `initialises || begins || ends` as today's `writes`. The existing ownership tests are not edited.
- Files: Create `compiler/analysis/ownership/events.hpp`, `compiler/analysis/ownership/events.cpp`; Modify `compiler/analysis/ownership/moves.cpp`, `compiler/analysis/CMakeLists.txt`
- Interface: `struct ValueEvent{Point point; bool uses, moves, initialises, begins, ends;}`; `class ValueEvents` with the constructor of today's `EventLog`, `const Rows<ValueEvent>& all() const noexcept`, `std::vector<Violation> rejected() const`
- Reuse: the `EventLog` body, `MoveRules`, `mentions_of`, `consumed_into`, `Rows`
- Exclusive resources: build directory; `compiler/analysis/ownership/`
- Blocked by: none
- Rating: medium, high failure cost
- Check: BUILD, then `ctest --preset clang-cl-release -j 6 -R "^Ownership"` (slow tests included), and `git diff --stat -- tests` shows nothing (if the tree is not a git checkout, compare the ownership tests with a copy taken before the step)

**4. Export constant values, literals and payload types from the analysis.** Today the evaluator's values and `Context::declared.payloads` are lost at `finish`.
- Before `finish`, copy each value reachable from an evaluated constant, local constants included, with new IDs. Keep sharing and never expand a spread.
- Make the evaluator's string value hold its module and `ExprId`, and decode the text at export.
- Evaluate nothing that was not evaluated before.
- `flow::Static` gains the literal's `ExprId`; the printed cfg does not change.
- Files: Create `compiler/analysis/constant_table.hpp`, `compiler/analysis/constant_table.cpp`, `tests/unit/constant_table_test.cpp`; Modify `compiler/analysis/analysis.hpp`, `compiler/analysis/analyze.cpp`, `compiler/analysis/context.cpp`, `compiler/analysis/constants.hpp`, `compiler/analysis/constants.cpp`, `compiler/analysis/walker.hpp`, `compiler/analysis/flow/graph.hpp`, `compiler/analysis/flow/lower_aggregates.cpp`, `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Interface:
  - `ConstantId`; `ConstantInteger{std::uint64_t magnitude; bool negative;}`
  - `ConstantValue` = variant of `ConstantUnsupported` (floats, integers beyond 64 bits), `ConstantInteger`, `bool`, `std::string`, `ConstantArray` (parts with a spread flag), `ConstantStruct` (given fields only), `ConstantCase`
  - `ConstantTable{std::vector<ConstantValue> values; std::map<names::SymbolId, ConstantId> constants;}`
  - `Analysis::constants`, and `Analysis::payloads` (`std::map<names::SymbolId, std::vector<TypeRef>>`)
  - `std::optional<ConstantInteger> integer_literal(std::string_view)`; `std::string text_literal(std::string_view token)` (escapes `n r t 0 \ "`)
- Reuse: `ExactInteger::parse`, `literals.hpp`; no string decoder found after searching escape, unescape, decode
- Exclusive resources: build directory; `compiler/analysis/CMakeLists.txt`; `tests/unit/CMakeLists.txt`
- Blocked by: none
- Changed while building: `Analysis::constants` is filled only with `analysis::Options{.keep_constants = true}`, so plain `nex check` pays nothing. Steps 6 and 10 (and the lowering fixture) set it, and lowering treats a constant with no table entry as a compiler fault. Struct field defaults are not exported.
- Rating: hard, medium failure cost
- Check: BUILD, then TEST(`^(ConstantTable|AnalysisConstants|AnalysisClosure|Flow)`). Includes the `i64` minimum literal and a shared spread chain that stays small

**5. Cleanup plan, tested on graphs.** Forward dataflow over `ValueEvents` with two bits per value, "may be held" and "may be empty".
- **Entry:** `take` parameters are held after their `Begin`. `edit` parameters are held and planned only at stores. `read` parameters are never planned. Everything else is empty. `self` follows its mode.
- **Transfers:** initialise gives held; move, begin, end and a planned drop give empty. Both bits set means `maybe`.
- **Bindings** drop in `EndScope` order.
- **Statement items** drop in descending creation order. The key of a temporary is its ID. The key of a join or scrutinee is the largest ID among its `Init` values, ranked just after that temporary.
- At `EndScope(i)`, first plan every not-yet-dropped item of the same run (up to the next binding or parameter) with a larger key, in descending order, then `i`.
- Changed while building: a run holds only items whose storage begins in the same block. Items that begin in different blocks are already in creation order, and without this condition many exits inside one statement cost quadratic work.
- Changed after review: the key of a binding is that of its `Init` value. On an exit chain only, `EndScope` of a `match` or `catch` binding first plans the temporaries of its statement that were made after it, in descending order, and then the binding. So `touch(risky() catch |e| pick(two(), open()?))` with a failing `open` drops the result of `two` before `e`. On the normal path the binding still ends with its arm, before those temporaries.
- Changed while building: `CleanupTypes` takes no `names::Package`, as the resolution and the analysis have all it reads.
- Files: Create `compiler/analysis/ownership/cleanup.hpp`, `compiler/analysis/ownership/cleanup.cpp`, `tests/unit/ownership_cleanup_test.cpp`; Modify `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `tests/unit/ownership_scaling_test.cpp`
- Interface, in `nex::analysis::ownership`:
  - `enum class Held { held, empty, maybe }`; `struct PlannedDrop{flow::Item item; Held held;}` (empty ones are left out)
  - `class CleanupTypes` with constructor `(const names::Resolution&, const Analysis&)` and `bool needs(TypeRef)`
  - `class CleanupPlan` with `std::span<const PlannedDrop> before(Point) const`, `Held old_value(Point) const` (whole-value stores, after the right side is consumed), `std::span<const flow::Item> flagged() const`
  - `CleanupPlan plan_cleanup(const flow::Graph&, CleanupTypes&)`
- Reuse: `ValueEvents`, `walk.hpp` (`Point`, `edges_of`), `flow::reachable`, `Rows`; `Draft` and `lowered` in `flow_fixture.hpp`
- Exclusive resources: build directory; `compiler/analysis/ownership/`; both CMake files
- Blocked by: 3, 4
- Rating: extreme complexity, high failure cost
- Check: BUILD, then `ctest --preset clang-cl-release -j 6 -R "^Ownership(Cleanup|Scaling|Moves)"`. Includes the spec's `touch(r catch pick(pass(a), b))` order, a move on one branch in a loop, `struct Node { children: Buffer<Node> }`, and linear growth on nested joins

**6. `nex_lower`: scalars, control flow, views, traps, scope check.**
- Build the function table first, in module then source order, with a declaration for each function that is not lowered. Then visit the graphs.
- Report one `NX1001` per function, at the first construct outside the scope. For a generic body, report at its name. A call of a generic function is reported in the caller.
- Keep the first `max_diagnostics` and then add one NX0105 note.
- Constants used in place become typed globals.
- A `subtract` whose left operand is a `Len` with the same span becomes `check_bound` and then `sub`.
- Until later steps land, these are also `NX1001`: aggregates (until 7), cleanup types (until 8), and built-ins other than `len` and `assert` (until 9).
- Files: Create `compiler/lower/CMakeLists.txt`, `compiler/lower/lower.hpp`, `compiler/lower/codes.hpp`, `compiler/lower/lowerer.hpp`, `compiler/lower/lower.cpp`, `compiler/lower/types.cpp`, `compiler/lower/scope.cpp`, `compiler/lower/values.cpp`, `tests/unit/lower_fixture.hpp`, `tests/unit/lower_scalars_test.cpp`; Modify `CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `docs/contracts/diagnostic-codes.md`
- Interface, in `nex::lower`:
  - `struct Options{std::size_t max_diagnostics{kDefaultMaxDiagnostics};}`; `struct Lowered{ir::Module module; std::vector<Diagnostic> diagnostics;}`
  - `std::expected<Lowered, std::string> lower(const SourceMap&, const names::Package&, const names::Resolution&, const analysis::Analysis&, const Options& = {})`. The error string is a compiler fault, including IR that does not verify
  - `kNotLowered = DiagnosticCode::code<1001>()`
  - Fixture: `Ran run(std::vector<names_fixture::Module>, std::string_view function, std::vector<ir::eval::Value>, const ir::eval::Script& = {})`
- Reuse: `flow::visit_graphs`, `names::Queries`, `kErrorsNotReported`, `type_check` in `analysis_fixture.hpp`
- Exclusive resources: build directory; root and unit CMake files; the code registry
- Blocked by: 2, 4
- Rating: hard, high failure cost
- Check: BUILD, then TEST(`^LowerScalars\.`). Covers IR-DIV, IR-TRAP (all kinds but `no_capacity`), IR-SCOPE diagnostics, index order and first failure

**7. Aggregates, `Option`, `Result`, `?`, `catch`, `match`, field defaults, methods, test blocks, return destinations.**
- `return` of a call or aggregate written there builds in `$ret`, or in its `ok` payload followed by `set_case`: this applies when `Init $ret` consumes the temporary that the instruction just before it defines. A named local is relocated by `move`.
- Struct constants take omitted fields from the field's default function.
- Changed after review: only the part of a constant that is read is made (up to the first index), so reading a field that the literal gives runs no default. `ConstantStruct::given` is in written order, and the defaults run in the order of the reference.
- Changed while building: a constant part that takes a default is made where it is used and is not static data, so a view of it is `NX1001`. So is a constant whose omitted default leads back to a use of that constant.
- Files: Create `compiler/lower/aggregates.cpp`, `tests/unit/lower_aggregates_test.cpp`; Modify `compiler/lower/lowerer.hpp`, `compiler/lower/lower.cpp`, `compiler/lower/types.cpp`, `compiler/lower/scope.cpp`, `compiler/lower/values.cpp`, `compiler/lower/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Interface: `Lowerer::aggregate`, `Lowerer::case_test`, `Lowerer::init`, `Lowerer::return_destination`, each taking the graph instruction or terminator and its `Point` and returning `void`, except `return_destination`, which returns `std::optional<ir::Place>`
- Reuse: `Analysis::payloads`, `Queries::member_of`; the decoder source in `tests/conformance/pass/payload_decoder.nex`
- Exclusive resources: build directory; `compiler/lower/`; `tests/unit/CMakeLists.txt`
- Blocked by: 6
- Rating: hard, high failure cost
- Check: BUILD, then TEST(`^Lower(Scalars|Aggregates)\.`). Covers IR-DECODER (four table rows, all 256 first bytes, the view's storage identity), IR-EVAL, IR-RESULT printed form

**8. Drops, flags, stores and `File`.**
- Emit planned drops before the matching `EndScope`: `held` gives a drop, `maybe` gives a flag branch and a drop.
- Set flags false at entry, at `Begin` and at a move or drop, and true at initialise.
- Stores: a whole-value store uses `old_value`. Field and element stores always drop the old value. The new value is always complete before the drop.
- `File.open` and `close` become `call_builtin`. `close` consumes on failure too and records `closed`, never `cleaned`.
- Files: Create `compiler/lower/cleanup.cpp`, `compiler/lower/builtins.cpp`, `tests/unit/lower_cleanup_test.cpp`; Modify `compiler/lower/lowerer.hpp`, `compiler/lower/lower.cpp`, `compiler/lower/scope.cpp`, `compiler/lower/values.cpp`, `compiler/lower/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Changed while building: a constant of a type with cleanup, such as `const empty: Option<File> = .none`, is `NX1001`, because each use would need a value of its own to clean up and the IR copies none.
- Interface: `Lowerer::emit_drops(Point)`, `Lowerer::store(const flow::Store&, Point)`, `Lowerer::set_flag(flow::Item, bool)`, `Lowerer::builtin(const flow::CallInstr&, Point)`, all `void`
- Reuse: `plan_cleanup`, `CleanupTypes`; the step 2 fakes
- Exclusive resources: build directory; `compiler/lower/`; `tests/unit/CMakeLists.txt`
- Blocked by: 5, 7
- Rating: extreme complexity, high failure cost
- Check: BUILD, then TEST(`^(Lower|IrEval|OwnershipCleanup)`). Covers IR-ORDER, IR-MOVED, IR-TEMP, IR-STORE, IR-ERROR, IR-RESULT cleanup, and IR-PARTS for struct, array and enum. Expected event orders are written by hand from the reference

**9. `Buffer`, `get`, `expect`.** Lower `clear`, `try_push`, `try_reserve`, `push_reserved`, `get`, `expect.equal`, `expect.error`.
- Changed while building: `expect.error` on a `Result` whose error type is `void` is NX1001 (the IR has no value to refer to). The step also touched `lowerer.hpp`, `cleanup.cpp` and `lower_cleanup_test.cpp` (declarations and step 8 review follow-ups); the fakes needed no change.
- A failed `try_push` cleans its value once.
- `clear` and a Buffer drop clean elements last to first.
- `push_reserved` without capacity traps `no_capacity`.
- A failed `expect` is recorded and the test goes on.
- `print` and every other built-in stay `NX1001`.
- Files: Create `tests/unit/lower_builtins_test.cpp`; Modify `compiler/lower/builtins.cpp`, `compiler/lower/scope.cpp`, `tests/ir/fakes.hpp`, `tests/ir/fakes.cpp`, `tests/ir/eval.cpp`, `tests/unit/CMakeLists.txt`
- Interface: `ir::Builtin` enumerators from step 1: `file_open`, `file_close`, `buffer_clear`, `buffer_try_push`, `buffer_try_reserve`, `buffer_push_reserved`, `get`, `expect_equal`, `expect_error`
- Reuse: `Lowerer::builtin`, `Callee::owner` and `Callee::name`
- Exclusive resources: build directory; `compiler/lower/`; `tests/ir/`; `tests/unit/CMakeLists.txt`
- Blocked by: 8
- Rating: medium, high failure cost
- Check: BUILD, then TEST(`^(Lower|IrEval)`). Covers IR-PARTS for Buffer, IR-TRAP `no_capacity`, and the test blocks of `payload_decoder.nex`

**10. `nex check --emit=ir`.** IR goes to stdout and `NX1001` to stderr. Status is 1 if anything was not lowered, and 70 on a compiler fault. The golden is hand-checked and holds a `maybe` flag, a `?` and a direct return.
- Files: Create `tests/e2e/fixtures/emit/ir_sample.nex`, `tests/e2e/fixtures/emit/ir_sample.ir.txt`; Modify `tools/nex/check.cpp`, `tools/nex/CMakeLists.txt`, `tests/unit/check_command_test.cpp`, `tests/e2e/CMakeLists.txt`, `docs/contracts/diagnostics-json.md`
- Interface: `Emit::ir`; `CheckRun emit_ir(const SourceMap&, const names::Package&, const names::Resolution&, const analysis::Analysis&, std::size_t max_errors)`; usage `[--emit=interface|deps|cfg|instances|ir]`
- Reuse: `finish`, `internal_error`, `run_nex_emit.cmake`
- Exclusive resources: build directory; `tools/nex/`
- Blocked by: 9
- Rating: easy, medium failure cost
- Check: BUILD, then TEST(`^CheckCommand|nex_emit`). Covers IR-PRINT (two equal runs; a package with a diagnostic prints no IR) and IR-SCOPE (span reported; plain `nex check` stays silent)

**11. Corpus.** Run the two `runs: slice 9` cases with no failure and with each push failing in turn. Lower every accepted corpus program: each one verifies, prints the same bytes twice and in any module order, and only `NX1001` is reported. No corpus file is added, so the counts stay 158 and 174.
- Files: Create `tests/unit/lower_corpus_test.cpp`; Modify `tests/unit/CMakeLists.txt` (links `nex_cli`, `nex_syntax_test_support`)
- Interface: none added
- Reuse: `accepted_programs::corpus()` and `checked_written()`; the `ModuleOrderDoesNotChangeTheGraphs` pattern in `flow_closure_test.cpp`
- Exclusive resources: build directory
- Blocked by: 9
- Rating: medium, high failure cost
- Check: BUILD, then TEST(`^LowerCorpus\.`), then `ctest --preset clang-cl-release -j 6 -R nex_corpus`

**12. ADRs, reference, docs, full gate.** In "Cleanup order", say that on an early exit temporaries and `match` or `catch` bindings of the statement drop in reverse creation order (a temporary made before an arm's binding drops after it). Add minimum / -1 to the trap table, decisions 4 and 5 to "Cleanup order", and the payload order for enums. The ADRs stay `proposed` until the owner accepts them.
- Files: Create `docs/decisions/0024-cleanup-plan.md`, `docs/decisions/0025-ir-form-and-interpreter.md`, `docs/decisions/0026-cleanup-and-division-rulings.md`; Modify `docs/language/reference.md`, `docs/language/features.md`, `docs/architecture.md`, `docs/roadmap.md`, `docs/backlog.md`, `docs/contracts/cpp-style.md`, `docs/changes/slice-9-lowering.md`. If `.claude/CLAUDE.md` needs a line on `--emit=ir`, propose it to the owner
- Interface: none
- Reuse: `docs/decisions/0001-template.md`
- Exclusive resources: build directory (full gate and tidy)
- Blocked by: 10, 11
- Rating: easy, medium failure cost
- Check: BUILD, then `ctest --preset clang-cl-release -j 6`, then once `cmake --build --preset clang-cl-release -j 6 --target tidy -- -k 0`

## Order and joint verification
- **Independent groups:** {1, 2}, {3} and {4} share no source. They do share the build directory and CMake files, so run them one after another, or in separate worktrees within the 6-job total.
- **Verify together:** 5 with 8, and 7 with 8 and 9. A plan that passes on graphs can still give wrong event orders when run. Step 8 is the real proof of step 5.

## Acceptance map

| ID | Step | ID | Step |
|---|---|---|---|
| IR-PRINT | 10 (order: 11) | IR-STORE | 8 |
| IR-SCOPE | 6, 10 | IR-EVAL | 7 |
| IR-DECODER | 7 | IR-ERROR | 8 |
| IR-TRAP | 6, 9 | IR-PARTS | 8, 9 |
| IR-DIV | 2, 6 | IR-RESULT | 7, 8 |
| IR-ORDER | 8 | IR-FAULT | 2 |
| IR-MOVED | 8 | IR-CORPUS | 11 |
| IR-TEMP | 5, 8 | | |

Unmapped: none.

## Likely failures the acceptance IDs miss
Add each as a test in the owning step.
1. **Step 8:** `for … { if c && pass(File.open(p)?) { … } }`, where the right operand runs on some passes only. A stale flag would drop twice.
2. **Step 6:** `v[^9]` and `v[..^9]` on a two-element view. Must trap `index` and `range`, not `overflow`.
3. **Step 7:** a view of a module constant array, returned and read after its statement. Must still point at the global.
4. **Step 8:** `x = pass(x)` with `x` a `var` File. The old value was moved into the call, so nothing is dropped at the store.
5. **Step 7:** a call with a void argument before a `take` argument. The argument positions must still match the parameters.

## Risks and back-out

| Risk | How it shows | Response |
|---|---|---|
| Step 3 changes ownership results | An unedited ownership test fails | Revert step 3 alone |
| Drop order wrong for nested joins | Steps 5 and 8 hand-written orders differ | Fix the key rule in `cleanup.cpp`; lowering is unaffected |
| Step 4 slows `nex check` or changes a diagnostic | `AnalysisConstants` timeouts, corpus | Export is linear in reachable values; revert step 4 alone |
| Lowering and interpreter share a mistake | Tests stay green, wrongly | Reviewer checks expected events against the reference, not the output |

**Whole change:** revert it. Plain `nex check` does not call lowering. Only steps 3 and 4 touch its path.

## ADRs
- **0024:** the cleanup plan, flags and shared scanner.
- **0025:** IR form, trap kinds, `NX1001`, the interpreter contract. From the step 2 review: the interpreter judges "held" by value, not by type, so a drop missing only where the active case owns nothing (`.err` of `Result<File, E>`) is not reported. Step 8 tests therefore need an owning value on each path that must drop. `expect_error` takes two references: lowering emits a `ref` for each argument and drops them by the cleanup plan.
- **0026:** owner's decisions 4, 5 and 6, plus the assumption on multi-payload cases, marked as an assumption.

Open for the owner before slice 10: the reference says `str` slices start and end on character boundaries, but its trap table has no row for it and lowering only checks the range.

## Missing evidence
- `sizeof(flow::Instruction) <= 64` should still hold after `Static` gains an `ExprId`. The static assert in `graph.hpp` will tell.
- I did not check that every conversion the checker accepts is widening. If one is not, the IR verifier fails in step 6 or 11 and the finding goes back to the owner, because the reference's trap table lists no conversion trap.
- The slice 8 status comes from the session hook, not from the change records.
