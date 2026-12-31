# Slice 7 refactor: the control-flow form

**Status** · Approved by the owner, 29 December 2026: the owner asked for the spec and plan to be accepted once ready, with the recommended answers to the plan's questions. Mode: critical (the graph is what the ownership checks and code generation read). Baseline: `main` at a0de373. Plan: [2026-12-29-slice-7-refactor](../plans/2026-12-29-slice-7-refactor.md). Decisions that stay: [ADR 0015](../decisions/0015-control-flow-form.md).

## Goal

Building and verifying graphs gets faster and allocates less, and the code of `compiler/analysis/flow/` gets clearer owners of state. What the compiler prints, and the graph that every later stage reads, do not change.

## Fixed behaviour

The same as the baseline for every input:

- text diagnostics, `check --json`, exit codes, `--max-errors`
- `--emit=interface|deps|cfg|instances|ir`
- every field of every `Graph`, the ones that `--emit=cfg` does not print too: the `read` and `edit` modes of arguments, `Temp::kind` and `owned`, `Local::marked`, `Read::pattern`, `CallInstr::receiver` and `origin`, the symbols of projections and case subjects, the order of blocks, temporaries, locals, callees, subjects and dependencies
- the list and order of `verify`'s problems, and the text of `fault_of`
- `work: nodes`

`--emit=cfg` alone cannot prove this, as it leaves those fields out. The plan adds a dump of the whole graph.

The headers that other directories read keep their declarations: `graph.hpp`, `flow.hpp`, `mentions.hpp`, `dominators.hpp`, `modes.hpp`. `ownership/` and `compiler/lower/` use them, `detail` names included. No file in those two directories changes.

[ADR 0010](../decisions/0010-syntax-tree-and-recovery.md) holds: no recursion over trees. The verifier still runs on every graph (ADR 0015, section 4). No new dependency and no thread.

## What is known about cost

Nothing was measured for this spec. The numbers are those of the [performance review](../reviews/nex-check-performance.md), on older code:

- Graph building was 20% and the verifier 17% of a mixed run before six rounds of tuning. After round 6 the verifier was about 14% of a sampled profile.
- The review says that fewer than 20 allocations for each line needs the working state of a graph, in lowering, verification and ownership, to be kept from graph to graph.

Step 0 of the plan measures lowering and verification on the baseline. A cause below that it does not confirm is dropped.

## Scope

In scope: the 19 files of `compiler/analysis/flow/`, its lines in `compiler/analysis/CMakeLists.txt`, the eleven `tests/unit/flow_*` test files and `flow_fixture.hpp`, new test files, and their lines in `tests/unit/CMakeLists.txt`. One addition outside `flow/`: `FlatMap::clear()` in `compiler/analysis/flat_map.hpp`, with its test, as the map only grows today.

Out of scope:

- `ownership/` (slice 8's refactor), `compiler/lower/`, `tools/`, and every other file of `compiler/analysis/` outside `flow/` (slices 5 and 6).
- The six files `tests/unit/flow_{aggregate,control,handling,index,lower,print}_test.cpp` are the witnesses of behaviour. They are read and run, not edited.

## Audit

Found by reading the code.

| Problem | Where |
|---|---|
| Every graph builds its builder, maps, sets and stacks anew: `builder_ = GraphBuilder{graph_}` frees all of the builder's storage | `lower.cpp:141-163`, `builder.hpp:126-137` |
| `std::map` and `std::set` for the locals, the used symbols and the conversions of a body | `lowering.hpp:399-408` |
| Each step of a `match` arm copies its frame, which holds two vectors | `lower_control.cpp:377,440,470` (only an arm with bindings allocates) |
| Operand lists are made for each call and literal, most grow without a reserve, and a struct literal builds a `std::set` | `lower_values.cpp:136,522-550`, `lower_aggregates.cpp:126-130,168-169,256-258` |
| The verifier builds its lists, dominator tree and scope tries for each graph, some on the heap and not from the scratch buffer | `verify.cpp:196,651,688,1001-1029`, `dominators.cpp:190-237` |
| The members of the graph in hand are reset one by one for each graph, so a new one is easy to forget | `lower.cpp:141-163`, `lowering.hpp:392-408` |
| Chains of `get_if` over the instruction kinds pass over a new kind without an error | `facts.cpp:91-117`, `verify.cpp:217-235,937-962` |
| One 1,031-line file holds six rules | `verify.cpp` |

## Design

The graph, the single iterative walk over frames and the six rules stay.

- **Lowering.** One `Lowerer` lowers every body of a package, as now. What belongs to the graph in hand moves into one struct, `BodyState`, whose `clear` keeps the storage. `GraphBuilder` gets `reset(Graph&)` in place of being assigned. Maps by symbol become tables that keep their storage (`FlatMap` with `clear`). A frame is moved to its next step, not copied.
- **Verifier.** The lists that are private to `verify.cpp` and `dominators.cpp` and still come from the heap move to the scratch of their call. `Taken::temps_` stays a plain vector, as `consumed_into` of `flow.hpp` fills it; `pushed_` stays a `FlatMap`; the members of `Dominators` stay, as its declaration does. Signatures stay, so the storage is per call unless the owner allows the extension below.
- **Node kinds.** Every instruction kind is named at the three dispatch sites, as `mentions.cpp` does already.
- **Files.** `verify.cpp` splits into the entry with the shared lists, the structure and span rules, the scope rule, and the definition, consumption and payload rules. Code moves only.

**Extension, only if the owner asks.** Keeping the verifier's storage from graph to graph needs an object that outlives a call: a `flow::Checker` with `fault_of`, and one changed call in `ownership/ownership.cpp:151`. That file is slice 8's.

## Success

Against a0de373, measured by contract M of the plan on lowering plus verification alone. Step 0 lowered the allocation goal from 30% to 20%: steps 2 to 4 reach at most 26.3% of the 547,885 allocations of mixed code. The time goal was not confirmed then, as the step 0 timings were taken on a busy machine. What was reached is in the [performance review](../reviews/nex-check-performance.md#the-slice-7-refactor). The goals are not forecasts.

| Measure | Goal |
|---|---:|
| Time of lowering and verification, mixed code | 10% less |
| Allocations of lowering and verification, mixed code | 20% fewer |
| Peak working set of `nex check`, every shape | not higher |
| Time, any shape | no more than 5% worse |

A goal that is missed is reported with its number, and accepted steps stay.

## Not done, and why

- **The open marks** (`value?`, `case?`, `access?`, `transfer?`, `call?`, `handed_off_`, and `open_field`). [ADR 0014](../decisions/0014-generics.md#records-for-slice-7) records them as reachable only from invalid programs and leaves their removal to the slice 7 owner. They are enumerators and variants of `graph.hpp` and `modes.hpp` that `ownership/` reads, and rule 6 and its tests are built on them. It is a change of the graph, not a refactor of its code. It is proposed as a follow-up after both refactors.
- **The unused `open_length`** (`facts.cpp:147`, and about 20 sites elsewhere). One follow-up for all owners, as the slice 5 refactor decided.
- **One `Copy` rule** for `flow/modes.cpp` and `copy_types.cpp`. The two answer an unknown type differently, and `ownership/` reads `Modes`.
- **One dominator tree for the verifier and the holders.** Dominators were 1.0 to 1.9% of a run, and the change is in `ownership/`.
- **The parameter list of a callee** (`modes.cpp:122`), built twice for each call: 2.3% of lowering allocations on mixed code, 24.0% with long argument lists. `modes.hpp` is frozen and `ownership/` reads `Modes`. A follow-up after both refactors.
- **The printer.** It runs only for `--emit=cfg` and for a fault.
- **An arena for graphs.** `visit_graphs` gives each graph away by value, and no memory goal asks for it.
