# 0024. The cleanup plan, drop flags and the shared event scanner

- Status: accepted (by the owner on 26 December 2026)
- Date: 2026-12-26
- Amended by [ADR 0055](0055-field-moves-and-replace.md): a store to a part, [ADR 0056](0056-match-payload-modes.md): unbound payloads, and [ADR 0057](0057-drop-block.md): which types have cleanup. All three are implemented.

## Context

Slice 9 lowers checked bodies to an IR in which cleanup is explicit ([spec](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-9-lowering.md#spec)). The reference gives the order of cleanup ([Cleanup order](../reference.md#cleanup-order)), but the control-flow graph does not: its `EndScope` instructions end a `catch` or `match` join local in the order in which its storage begins, not in the order in which its value was made. A value may also be held on some paths to a point and not on others.

## Decision

**A plan for each graph.** `analysis::ownership::plan_cleanup` answers, for each scope end, which values are dropped and in which order, and for each store to the whole of a local, whether the old value is held. Each answer is `held`, `empty` or `maybe`. It comes from a forward analysis with two bits for each value, "may be held" and "may be empty". Lowering emits a drop for `held`, nothing for `empty`, and a test of a flag and a drop for `maybe`. A type has cleanup where it is a `Buffer`, a `String` or a `File`, or holds one by value.

**What is held.** A `take` parameter is held once its storage begins. An `edit` parameter is held, and is dropped only where it is stored to, as the caller still owns it at return. A `read` parameter and the result are never dropped. `self` follows its mode. Everything else is empty until it is initialized. A move, the beginning and end of storage and a planned drop leave a value empty. "Maybe" includes a value that was never built on the path.

**Order.**

- Bindings drop in the order of their `EndScope`.
- The temporaries of a statement drop in descending order of creation. A `match` or `catch` join local and a scrutinee count as made just after the last temporary that initializes them.
- A run of scope ends holds only items whose storage begins in the same block. Items of different blocks are already in order, and without this condition many exits inside one statement cost quadratic work.
- On an exit path, the end of a `match` or `catch` binding first drops the temporaries of its statement that were made after it. On the normal path the binding ends with its arm, before those temporaries.

**Flags.** Only a value that some drop or store finds `maybe` has a flag, a `bool` slot. It is set false where the body starts, false where the storage begins or the value is moved or dropped, and true where it is initialized (for a `take` parameter, where its storage begins).

**One event scanner.** `check_moves` and the plan read the same `ValueEvents` (`ownership/events.hpp`), which report use, move, initialization, begin and end as separate events. `check_moves` treats initialization, begin and end alike, as a write; for cleanup, begin and end leave the value empty. Lowering sets flags from the same events. `nex check` makes no plan.

Rejected:

- Cloning blocks for each set of held values: code can double with each value that is moved on one branch.
- Unconditional cleanup that the backend or interpreter skips: cleanup is not explicit, a backend must repeat the analysis, and a double drop is hidden.
- Ordering drops by `EndScope` order alone: it is wrong for join locals.

## Consequences

The order of drops is decided in one place, apart from lowering. A change to what counts as a move reaches the checker, the plan and the flags together, so a fault in the scanner is shared by all three: the interpreter's faults ([ADR 0025](0025-ir-form-and-interpreter.md)) and event orders written by hand from the reference are the independent check. The analysis takes 64 values at a time. No running time or size has been measured.
