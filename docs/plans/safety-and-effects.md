# Safety proofs, checked guarantees and `nex explain`

**Planned prototypes · 19 December 2026 · slices 7–15**

The first goal is to explain why the [decoder](../../tests/conformance/pass/payload_decoder.nex) can safely return a borrowed payload. Its two validation branches should suffice to protect three accesses. The same analysis should tell a caller whether the decoder can allocate or trap.

Slice 5 continues under its existing specification. Slice 7 will read the expression types, conversions, binding types and resolved targets that type checking already provides. Resolve constraint-dependent operations through slice 6 before relying on them. Leave the current grammar, diagnostics, type tables and acceptance tests alone.

The [roadmap](../roadmap.md#safety-proofs-checked-guarantees-and-nex-explain) places the work. The [master plan](../specs/2026-12-12-nex-master-plan.md#prototype-milestones-after-type-checking) tracks evidence. The following examples describe proposed behavior.

## Automatic safety proofs

Start with unsigned indices and half-open ranges over arrays and byte views. A proof here means the compiler can establish a condition from types and comparisons on **every path reaching that operation**. No proof language is required.

| Operation in `payload` | Required condition | Why it holds |
|---|---|---|
| `input[0]` | `0 < input.len` | The empty case already returned `.missing_length`. Lengths are unsigned |
| `input[1..]` | `1 <= input.len` | The same guard permits a suffix, including an empty one |
| `body[..count]` | `count <= body.len` | The larger case already returned `.truncated`. Equality is valid for a slice end |

Keep both typed error branches. A caller may still send any well-formed view, including an empty or truncated frame.

### Slices 7–8 · Derive facts

1. Build on the per-function control-flow graph. Give every evaluated value a stable identity within that graph. Record the base, bounds, target integer width and source span at the access. Reuse evaluated operands so an index with side effects runs once.
2. Record facts on the true and false edges of comparisons, including short-circuit conditions and early exits. Start with constant intervals and direct relations such as `i < v.len`. Distinguish an element index from an inclusive upper limit on a slice end.
3. Keep only facts true on all incoming paths at a join. Start loop analysis conservatively, include back edges and drop any facts that cannot be established within a bounded work budget. Never wrap an integer while deriving a bound.
4. Use ownership and call information to discard facts that depend on a reassigned, moved or possibly mutated value. Include aliases, buffer growth and calls with unknown effects. A fact about one view cannot justify access through another merely because both borrow the same owner.
5. Record each decision with its condition, operation span and supporting guard spans or reason for uncertainty. Make decisions only after the analysis has converged. Unsupported forms, including string boundary checks in this first pass, retain their runtime checks.

### Slices 9–11 · Lower and verify

Keep a test mode that lowers every dynamic check. In normal lowering omit only the redundant trap edge for a proven condition on the same operands. Preserve evaluation order, side effects, cleanup and the first observable failure. A missing or stale decision keeps the check. Never turn an annotation or a successful test run into an optimizer assumption.

Compare both versions in the IR interpreter against independently specified results. Exercise empty input and all 256 length bytes with exact, short where possible, and trailing data. Compare native debug and release output, inspect emitted code and run fatal cases in separate processes. Record the checks removed by Nex separately from later LLVM optimizations.

Negative controls must include a removed guard, a guard on only one incoming path, a changed index, an invalidated length and a loop where the first iteration alone is safe. Test `i == len` as both a valid slice end and an invalid element index. Keep the C host's allocation counts, view identity and copy checks independent of static analysis.

## Checked guarantees

**Slices 9–11** identify operations that can allocate or trap. **Slice 12** adds opt-in function declarations after the resource and cleanup rules are available. **Slice 13** checks concrete generic instances. The attributes below are proposed spellings. The [current attribute rules](../language/reference.md#attributes) reject both as unknown names.

| Promise | Must rule out on every reachable path | Still permitted |
|---|---|---|
| `@no_alloc` | Heap allocation or reallocation attempts, including failed attempts and implicit growth | Stack storage, borrowed views and writing into existing capacity |
| `@no_trap` | Nex-defined fatal traps, including failed bounds checks, checked arithmetic overflow and failed assertions | Returning a typed error, propagating it with `?` or handling it locally |

These are independent properties of Nex operations under valid inputs and declared target assumptions. Neither guarantees termination, bounded stack use, zero copies or freedom from hardware and operating system failures.

### How the checker decides

1. For each property, classify a body as **proven absent**, **possible** or **unknown**. Include normal exits, early returns, propagated errors, argument evaluation and implicit cleanup. Use one description of cleanup actions for checking and lowering. A retained bounds check or an unchecked possibility of arithmetic overflow counts as a possible trap.
2. Combine local operations with summaries from reachable callees. A possible effect takes precedence over unknown, and any unknown blocks a proof of absence. Iterate groups of mutually recursive functions to a fixed point. Unresolved dispatch, unavailable bodies without checked summaries, unsupported operations and exhausted analysis budgets stay unknown. A foreign declaration alone supplies no proof.
3. Check each declared promise in `nex check` and every build mode without requiring LLVM. Accept only proven absence. For an unannotated function keep runtime protection and make the result available to tooling. Never use a function's own promise as evidence for its body.
4. Report a failed promise at the attribute with related spans for the call chain and the first relevant operation or unknown dependency. Choose a deterministic witness. Register codes and add positive and negative corpus cases before enabling the attributes. Update the language reference and interface format in the same slice.
5. Export checked summaries with their dependencies. Recompute affected callers when a callee, cleanup action, target, type argument or analysis version changes. A concrete instance can establish a guarantee for that instance only. A generic declaration needs evidence for every allowed instantiation.

Start with the guarded decoder as a positive case for both attributes. Reject `@no_alloc` for a helper that grows a buffer only on error and for a destructor that allocates. Reject `@no_trap` for an unconstrained checked addition even when no heap operation occurs. Test a foreign call, a recursive call cycle with a trapping branch and a generic helper whose cleanup differs by type.

## Explaining a function

**Slice 14** adds a read-only driver command backed by the checker's records. Select a function by name in the current package, require qualification for ambiguous names and report missing names. A proposed invocation and illustrative output follow.

```text
$ nex explain payload
payload
  input[0]       proven    input.len > 0 after the empty-input guard
  input[1..]     proven    input.len >= 1 from the same guard
  body[..count]  proven    count <= body.len after the truncation guard
  heap allocation          proven absent
  Nex traps                proven absent
  typed errors             missing_length, truncated
  returned view            borrows input
```

Show source locations in the real report. Removing the truncation guard should change the third decision to `retained`, with the missing condition `count <= body.len`, and the trap summary to `possible`. An unknown callee should identify the call site. Distinguish inferred results from declared promises and mark any phase that did not run. Avoid reporting measured costs or machine instruction counts from static evidence.

Render text and `nex explain --json` from the same records, ordered by source location. Give the report its own versioned schema with target, source revision, function identity, completed phases, decisions, spans, reasons and effect summaries. Preserve the existing [`nex check --json` contract](../contracts.md#diagnostics-and-nex-check-output). Collect detailed explanation traces on demand and keep the ordinary checker LLVM-free.

**Slice 15** compares clean and cached reports after guard edits, callee changes, changed cleanup and specialization on Windows and Linux x86-64. Validate JSON fixtures against the schema, compare text with structured results and check stable ordering across repeated runs. Measure warm check time and peak memory with tracing off and on. Publish regressions alongside the number of proven and retained checks.
