# slice-9-lowering

Mode: critical. Status: spec approved by the owner on 24 December 2026. Roadmap: [slice 9](../roadmap.md). Master plan: [section 9](../specs/2026-12-12-nex-master-plan.md).

## Spec

**Goal.** Lower checked bodies to a typed Nex IR with explicit cleanup and traps, and run it in a test interpreter.

**Why.** It is the next step to the first end-to-end milestone (slice 11), and gives slice 10's native backend a reference to compare against.

**Non-goals.** Generics (slice 13). `drop` blocks and the rest of ADR 0021. Native code, hosted `main` and real files or memory (slices 10 to 12). Optimising the IR.

**Constraints.** The frontend stays independent of LLVM. Targets follow [architecture](../architecture.md): `nex_ir`, `nex_lower` in `compiler/lower/`, `nex_ir_eval` in `tests/ir/`. Graphs are temporary, so lowering visits them again after ownership succeeds. `nex check` results do not change.

**Approach (owner's choice).** A cleanup plan per graph in `nex_analysis` answers held, empty or maybe at each scope end and whole-value store. Lowering emits a drop, nothing, or a flag test and a drop. The plan and `check_moves` share one event scanner, which reports begin, initialise, move and end as separate events. `check_moves` treats begin and end alike as "not moved"; for cleanup both mean empty. On entry `take` and `edit` parameters are held and `read` parameters are never dropped. An `edit` parameter is dropped only when overwritten: the caller still owns it at return, so holding it then is not a fault. `self` follows the same modes. "Maybe" includes "never built on this path". Temporaries are cleaned in reverse creation order, which the plan tracks itself because the graph ends a `catch` or `match` join local in begin order. Rejected: cloning blocks per held set (code can double with each value moved on one branch); unconditional cleanup that the interpreter skips (cleanup is not explicit, slice 10 must redo the analysis, and double drops are hidden).

**Owner's decisions, 24 December 2026.**

1. Scope is what the payload decoder needs plus every cleanup path: scalars, control flow, structs, enums, `Result`, arrays, views.
2. `File`, `Buffer` and `String` are scripted in-memory fakes. A test chooses which open, close or allocation fails.
3. The Draft cleanup rules in the reference are implemented as written.
4. Parts of one value are cleaned in reverse: fields in reverse declaration order, elements last to first.
5. A reassigned `var` keeps the cleanup position of its first initialisation.

6. A signed minimum divided by `-1` traps; the remainder of that pair is `0`.

**Assumptions** (mine, not the owner's decisions).

- `nex check --emit=ir` prints the IR, as the backlog names it. Anything outside the scope is reported there as not lowered, with a new registered code.
- Stores to parameters, fields and elements (`files[i] = f`) drop the old value first.
- `close` and `try_push` consume their argument on failure too. An explicit `close` and an automatic cleanup are recorded as different events.
- For multi-payload enum cases, "reverse" also applies to the payloads.

**Scope.**

| In | Not lowered |
|---|---|
| Functions, methods, `test` blocks and struct field defaults without generics | Generic bodies, and any body that uses an instance of a user-declared generic type |
| Integers, `bool`, structs, enums, `Option`, `Result`, `?`, `catch`, `match`, arrays, views | Floating point |
| `len`, `get`, `clear`, `try_push`, `try_reserve`, `push_reserved`, `File.open`, `close`, `assert`, `expect` | `print` and other built-ins |

`--emit=ir` prints every function in scope, reports each one that is not with an error, and then exits with a non-zero status.

**Risks.**

| Risk | Mitigation |
|---|---|
| The plan's rules drift from `check_moves`: double drop or leak | One shared event scanner. The interpreter faults on either |
| Sharing the scanner changes ownership results | Land that refactor on its own, with ownership tests unchanged |
| A flag is not reset on a loop pass | Loop cases with a move on one branch |
| Lowering and interpreter share a mistake | Expected values and event orders are written by hand from the reference |

**Test seams.** The `nex` command (`--emit=ir`), the lowering entry point in `nex_lower`, the interpreter's run function and its recorded events.

**Back-out.** Revert the change; `nex check` without `--emit=ir` does not depend on lowering.

## Changed rules

| ID | Given / When / Then | Error case |
|---|---|---|
| IR-PRINT | Given a package in scope that passes the check / When `--emit=ir` runs twice / Then both outputs are identical typed IR | A package with a `nex check` diagnostic prints no IR |
| IR-SCOPE | Given a generic body or other construct outside the scope / When `--emit=ir` / Then it is reported as not lowered, with its span | Plain `nex check` on it reports nothing new |
| IR-DECODER | Given `payload` / When run on the four rows of the `Nex.md` table and on all 256 first bytes / Then each result matches, and the view points into the input | A short body returns `.truncated`, never a trap |
| IR-TRAP | Given overflow, zero divisor, bad index or range, false `assert`, or `push_reserved` with no spare capacity / When run / Then the run ends with that trap kind and span | No cleanup event follows a trap |
| IR-DIV | Given a signed minimum and `-1` / When `/` and `%` run / Then `/` traps and `%` yields `0` | A zero divisor traps for both |
| IR-ORDER | Given several held bindings and `take` parameters / When the scope ends, `return`, `throw` or a failing `?` / Then each is cleaned once, innermost first, in reverse initialisation order | A binding not yet initialised is not cleaned |
| IR-MOVED | Given a value moved on some paths, including by `?`, `catch` or `_ =` / When the paths rejoin / Then it is cleaned only where still held | A failing `close` consumes: no second cleanup |
| IR-TEMP | Given temporaries or a partly evaluated argument list or aggregate, including `touch(r catch pick(pass(a), b))` with `r` an error / When the statement ends or leaves early / Then those built are cleaned in reverse creation order (there, the joined result before the temporary of `pass(a)`), before bindings | Parts not built are not cleaned |
| IR-STORE | Given a held `var`, `edit` or `take` parameter, field or element / When assigned / Then new value, drop old, store | A moved-from `var` drops nothing |
| IR-EVAL | Given `p[i] = next()` with `i` out of range, and `make().a = next()` / When run / Then the first traps before `next` runs, and in the second `next` runs before `make` | Indexed expressions keep slice 7's order and first failure |
| IR-ERROR | Given a `catch` that converts one error type to another before throwing / When run on success and failure / Then a file opened transfers once and closes once | A failed open leaves nothing to close |
| IR-PARTS | Given a struct, array, `Buffer` or enum / When cleaned / Then its parts go in reverse, following the active case | `.err` of `Result<File, IoError>` drops no file |
| IR-RESULT | Given a function that returns a fresh value and one that returns a named local / When printed and run / Then the first, a call or aggregate written directly in `return` (also under `throws`), builds in the destination, the second relocates, and each value is cleaned once | A discarded result is cleaned once |
| IR-FAULT | Given hand-built IR that drops or moves an empty slot, overwrites a held one or returns holding one / When run / Then the interpreter reports a fault | It never skips silently |
| IR-CORPUS | Given the two `runs: slice 9` cases / When each push in turn is made to fail / Then no value leaks or is cleaned twice | All pushes succeeding is checked too |

## Order of work

1. IR, verifier, printer and interpreter, on hand-built IR.
2. Shared event scanner and cleanup plan, tested on graphs.
3. Lower scalars, control flow, views and traps; run the decoder cases.
4. Lower aggregates, `Result`, drops, flags and fakes.
5. Corpus cases, `--emit=ir` goldens, full gate.

ADRs to write: the cleanup plan and flags; the IR form and interpreter contract; decisions 4 to 6, with the reference updated (decision 6 adds a row to its trap table).

## Open questions

None.

## Results

Built on branch `claude/slice-9-lowering`, not merged. The [plan](../plans/slice-9-lowering.md) records what changed while building. The decisions are in ADRs [0024](../decisions/0024-cleanup-plan.md) (cleanup plan and flags), [0025](../decisions/0025-ir-form-and-interpreter.md) (IR, traps, NX1001 and the interpreter) and [0026](../decisions/0026-cleanup-and-division-rulings.md) (decisions 4 to 6), all proposed. The reference has the new cleanup rules and the trap of a signed minimum divided by `-1`. No native code is generated and nothing was measured.
