# Slice 7: control-flow form

**Status** · Draft, awaiting the project owner's approval. The approach, the evaluation order of indexed access and the eight requirements under Goals are the owner's, 20 December 2026. The rest is proposed, and the choices most worth checking are listed under [Calls to check](#calls-to-check). Slice 7 of the [master plan](2026-12-12-nex-master-plan.md), backlog item #8, mode standard.

## Intent

`nex check` types a program but has no model of the order in which it runs. Slice 8 (ownership), the bounds proofs of the [safety plan](../plans/safety-and-effects.md) and slice 9 (cleanup and lowering) all need one. After this slice every body lowers to a control-flow graph that fixes that order once. Those slices read the graph and do not walk the syntax tree again to find an order.

## Goals

1. The three boxes of the master plan: each function lowers to an explicit graph with branches, left-to-right initialization, implicit transfers, short-circuiting and early returns; the graph prints deterministically; source locations survive into every node.
2. The owner's requirements:
   - explicit places for locals, fields, indexed elements and other projections;
   - stable value identities for temporaries and evaluated operands;
   - explicit access modes for reads, edits, copies, moves and unresolved generic transfers;
   - explicit control flow for short-circuiting, `match`, loops, `?`, `catch` and early returns;
   - guard facts on edges, for later bounds-check elimination;
   - scope-exit markers on every exit, with cleanup insertion left to slice 9;
   - deterministic printing with a source span on every instruction and terminator;
   - a verifier that rejects a malformed graph before any analysis reads it.

## Non-goals

- Any ownership, borrow or move diagnostic (slice 8). The graph records what happens; it judges nothing.
- Cleanup, drop flags, overflow and other trap edges, IR and interpretation (slice 9).
- Deriving, joining or discarding facts, and removing a check (slices 8 to 11).
- Constraint checking, instance lists and resolving `transfer?` or `access?` (slices 6 and 8).
- Graphs for constants and `comptime assert`, which are evaluated at compile time.

## Anti-goals

- A second place that decides evaluation order.
- A scope marker read as "destroy this".
- A guessed access mode. What is not known is marked as open.
- Any change in what `nex check` accepts or reports.

## Constraints

- No walk recurses on the input ([ADR 0010](../decisions/0010-syntax-tree-and-recovery.md), topic 9). Lowering, verifying and printing are linear in the syntax and the graph, up to a logarithm.
- [C++ standard](../contracts/cpp-style.md). No new dependency. No change to `compiler/frontend/`.
- Slice 6 is being built at the same time. Edits to files it shares (`analysis.hpp`, the CMake files, `tools/nex/`, the docs) stay small. The unmerged `refactor/slice-4` branch touches `compiler/names/` and `tools/nex/check.*`.
- Builds, tidy and tests use at most 3 parallel jobs.

## Approaches

| Option | Trade-off |
|---|---|
| 1. A graph over places and numbered temporaries | One order for ownership, proofs, cleanup and lowering. The most code in this slice |
| 2. Ownership events that point back into the syntax tree | Smaller, but slice 9 would walk the syntax again for the computation and the two walks would have to agree |
| 3. Slice 9's typed IR, built now | One form only, but it needs concrete types, traps and cleanup, and it puts lowering before checking |

**Chosen: option 1**, by the project owner, 20 December 2026.

## Where it lives

The graph is part of `nex_analysis`, in `compiler/analysis/flow/` (namespace `nex::analysis::flow`). It reads the syntax trees, the `Resolution` and the `Analysis` of a package with no error diagnostic, and it looks nothing up again. It has three entry points: build the graphs of a package, verify one, print them. The driver gains `--emit=cfg`, which like the other forms prints only when there is no error and excludes `--json`. In this slice graphs are built only for `--emit=cfg` and in tests.

One addition to `Analysis`: the `match` arms that no value reaches, which the checker finds today and keeps to itself.

## The graph

There is one graph for each function and method with a body (expression bodies included, generic ones once and not per instance), for each `test` block and for each struct field default. A graph has parameters, locals, temporaries and blocks. A block is a list of instructions and one terminator.

**Storage.** A *local* is a parameter, a binding, a join result (`$1`, written on several paths), a loop counter, or the return value `$ret`. A *temporary* (`%n`) is defined by exactly one instruction. Locals and temporaries have a type from the tables.

**Places.** A root (a local or a temporary) and projections: a field, an element `[%i]`, or a payload of a case (`.ok`, `.err`, `.some`, or a position in a user case). A bare field name in a method is a field of `self`. Where the root is a borrow temporary, the place is inside what was borrowed.

**Values.** An instruction that reads a place says how:

| Access | Meaning |
|---|---|
| `copy P` | A `Copy` value is duplicated |
| `move P` | Ownership leaves the place |
| `transfer? P` | A transfer site where copy or move depends on a type parameter |
| `borrow read P` | A shared loan, held until the last use of the result |
| `borrow edit P` | An exclusive loan. It is *reserved* where it is made (reads of the root are still allowed, edits and moves are not) and exclusive at the call or write that uses it |
| `view read P`, `view edit P` | Forming a view from an owner |
| `access? P` | An operand of a generic member call, whose modes are not known |

The site decides the access. A transfer site of the [reference](../language/reference.md#implicit-transfer-sites) gives `copy`, `move` or `transfer?`. A read site gives `copy` for a `Copy` value that holds no view and `borrow read` otherwise. An `edit` site gives `borrow edit`. So an operator or a `read` argument does not move, with one exception that the reference makes: a bare binding inside parentheses, a `match` arm or a `catch` operand or fallback is a transfer site wherever the whole expression stands, so `peek((packet))` moves a non-`Copy` `packet`.

`Copy` has three answers: yes, no, and open. A type parameter declared `Copy` is yes. A type that otherwise depends on a type parameter, or that was handed off, is open.

**Open names.** Where the checker handed a construct to slice 6, the tables hold no target or no type for it. The graph then names it as written and marks it with `?`: a field (`.v?`), a case construction (`case? .name`), a call (`call?`, with `access?` operands). A case test or a payload is by name already. A type that the tables do not give prints as `?`. This happens in accepted code that is not generic too, such as a field of a `Box<u8>`. Slice 6's draft substitutes inside the checker, so once it is merged the tables should leave no target or type open in an accepted program. This slice builds on slice 5's tables and keeps the marks.

**Other instructions.** `const` (a literal or a named constant), `static` (a view of an array literal of literals, `[]` included, which has no owner), unary and binary operators, `convert`, `len`, `check-index`, `check-range`, `subview`, `call` (function, method, built-in), `aggregate` (struct, array with spreads, case), `default S.field`, `init L = v`, `store P = v` (a write that may replace a value, which slice 9 has to drop), `begin x` and `end-scope x`.

**Terminators.** `jump`, `branch %c` (two edges), `case P .name` (two edges: it is that case, or it is not), `return`, `unreachable`.

**Guard facts.** Each edge of a `branch` carries the relations that hold on it, such as `%1 < %2`, the false edge carrying the negation. Only comparisons of integers give facts: the negation of a float comparison does not hold for NaN. A passed `check-index` or `check-range` implies its own condition for what follows, with no edge.

**Spans.** Every block, instruction, terminator, local and temporary has a source span.

## Lowering rules

**Order.** Operands, arguments (the receiver first), array elements and field initializers are evaluated left to right, each into its own temporary before the instruction that uses them. A `take` argument moves when it is evaluated. A struct literal evaluates its written fields in written order, then the omitted defaults in declaration order, as `default S.field`. A default has its own graph and is never inlined, so a default that constructs its own struct cannot make lowering loop.

**Indexed access** (owner). Base, index, bounds check, right side, write. The base is borrowed first and that loan covers the whole pending access. A compound assignment reads the old value after the bounds check and before the right side. Range bounds are evaluated left to right, once each. A from-end bound subtracts from the `len` of the borrowed base. A failing `?` skips all that follows. The rejections that follow from the loan (NX0204 for a nested edit, NX0203 for a nested move) are slice 8's.

**Other assignment.** A place with no index takes no loan: the right side is evaluated and then stored. A compound assignment reads the old value first.

**Conditions.** In a condition, `&&`, `||` and `!` become branches with no intermediate value, so each edge keeps its facts. Where the value is used, the branches write a join local.

**`match`.** Arms are tested in source order with `case` tests, nested patterns one level after another. A failed test goes to the next arm, and after the last one is `unreachable`. A pattern binding is begun and initialized from the payload place. An arm that no value reaches is lowered with no incoming edge.

**Loops.** `for i in a..b` evaluates `a`, then `b`, once. A hidden counter is tested `< b` at the head, with that fact on the body edge. Each pass begins a new `i`, ends it, and adds one to the counter.

**`?` and `catch`.** Both test `case .ok` on the result. A bare binding operand is transferred first, as the reference says. The error edge of `?` writes `.err` to `$ret` and leaves. In a `test` block, where `?` takes any error type, `$ret` has no single type: the edge writes `.err` there, and the test fails after the same cleanup. The error edge of `catch` binds the capture, evaluates the handler and joins, unless the handler returns or throws.

**Returns.** `throws(E)` is normalized: `return v` writes `.ok(v)` to `$ret` and `throw e` writes `.err(e)`. A written `Result` type is stored as it is. A function has one `return` terminator.

**Code that cannot run**, such as a statement after `return`, is lowered into blocks with no incoming edge, so every node of the source is in the graph and a forward analysis passes over it.

## Scopes and exits

`begin x` and `end-scope x` mark the start and end of storage, for bindings, pattern bindings, `take` parameters, owned temporaries and join results. `read` and `edit` parameters are lent and have no marker.

A *value temporary* is the result of an instruction that produces or takes a value: a call, an aggregate, `move`, `transfer?` or `access?`. It is *owned*, and has markers, when its type is not known to be `Copy`. A *loan temporary*, the result of `borrow`, `view` or `subview`, owns nothing and has no marker, and neither does a `static` view.

**`end-scope` never means destroy.** At that point the value may be live, moved, consumed or never written. Slice 8 finds out which, and slice 9 inserts cleanup only where a value is still held. A file that `close` consumed is not closed again.

Markers nest like a stack, in the [cleanup order](../language/reference.md#cleanup-order) of the reference: temporaries end at the end of their statement, in reverse order of creation, and bindings end in reverse order of initialization, `take` parameters last. A temporary that only one branch creates is begun before the branch, so both sides of a join have the same stack. A `let` or `var` begins its binding before the initializer is evaluated and initializes it after, so the initializer's temporaries nest inside the binding and end before it. A join result is begun before the branches that write it. A binding that was begun and never initialized holds nothing, one more reason why `end-scope` never means destroy.

**Exit chains.** An early exit writes `$ret` and jumps into a chain of blocks, each ending one item and jumping to the next, down to the `return`. Exits with the same items open share the chain. A list of markers at every exit would be quadratic in a function with many bindings and many `?`.

## Examples

```text
// fn save(take file: File, n: usize) throws(IoError) {
//     if n == 0 { return }
//     file.close()?
// }
b0: begin file
    %1 = copy n
    %2 = const 0
    %3 = eq %1, %2
    branch %3 -> b1 [%1 == %2], b2 [%1 != %2]
b1: init $ret = .ok
    jump c2
b2: begin %4
    %4 = move file
    %5 = call File.close(%4)
    case %5 .ok -> b3, b4
b3: end-scope %4
    init $ret = .ok
    jump c2
b4: %6 = copy %5.err
    init $ret = .err(%6)
    jump c1
c1: end-scope %4
    jump c2
c2: end-scope file
    return
```

```text
// p[0] += first(p)          edit p: Buffer<u8>, fn first(p: Buffer<u8>) -> u8
%1 = borrow edit p           // reserved: the loan of the pending access
%2 = const 0
%3 = len %1
check-index %2, %3
%4 = copy %1[%2]
%5 = borrow read p           // allowed beside a reserved edit
%6 = call first(%5)
%7 = add %4, %6
store %1[%2] = %7
```

The spans and the exact spelling are left out here.

## Printing

Text for people, not a stable format, as for the interface. Graphs come in module path order, then source order. Blocks and temporaries are numbered in the order lowering makes them. A local is printed by its name, with `#2` and so on where a graph has the name twice. Each instruction and terminator ends with `@line:column`, with the file where it is not the graph's own. A block with no incoming edge is marked as unreached. The same input gives the same bytes.

## Verifier

It checks, in time linear in the graph up to a logarithm, and reports each problem with its block:

1. There is an entry block, every block has one terminator and every target exists.
2. Every temporary is defined once, and its definition dominates each use. `end-scope` is not a use.
3. `begin` and `end-scope` nest, every predecessor of a block arrives with the same stack of open items, a local or temporary that has markers is used only while open, and `return` has nothing open.
4. Every fact names integer values that are defined on that edge.
5. Every node has a span that is not empty.
6. In *resolved* mode, no `?` mark remains: no open access, name or type.

Rules 2 and 3 apply to the blocks reachable from the entry, and they ignore edges from unreached blocks. It does not check that a local is written before it is read; slice 8 tracks that. A problem found in a built graph is an internal error of the compiler (status 70), not a diagnostic. Slice 8 must resolve every open mark using slice 6's results and verify in resolved mode before it analyzes.

## Testing

- Golden output for each construct and lowering rule above, written before the code.
- Hand-built malformed graphs, one for each verifier rule.
- Every body of every accepted corpus program and unit-test program lowers and verifies, and prints the same bytes twice.
- The order of the owner's cases: in `p[0] = clear_and_byte(p)` and `p[empty_index(p)] = 1` the base loan precedes the conflicting borrow.
- Deep nesting, and 10,000 bindings each made with `?`, stay linear.

Three corpus cases record the ownership verdicts for slice 8: `p[0] = clear_and_byte(p)` and `p[empty_index(p)] = 1` expect NX0204, and `p[0] = p[1]` with `p[0] = p.len` on a `Buffer<usize>` passes. Today's harness shows only that they are clean of syntax, name, type and result errors.

## Documentation

ADR 0015 (proposed), a Draft subsection of the reference on evaluation order, the corpus files, and the architecture, roadmap, backlog and command notes.

## Left to the builder

File layout inside `flow/`, the data structures, the exact spelling of the printed form, and how the lowering keeps its work stack.

## Calls to check

These were not discussed, and each changes what gets built.

- A type parameter declared `Copy` is copied, not left open.
- Evaluation order outside indexed access: left to right; a plain assignment evaluates the right side first and takes no loan; omitted field defaults come after the written fields.
- Graphs are built only for `--emit=cfg` and in tests. Slice 8 turns them on for every check.
- Facts come from integer comparisons only.
- Unreached arms and dead statements are in the graph with no incoming edge.
- Early exits share exit chains.
- The receiver and parameter modes of built-in methods (`clear`, `try_push`, `close` and the rest) come from the built-in table, where slice 6's draft adds them. This slice uses that change and keeps no second copy, so it needs that one part of slice 6 first.
- The three new corpus cases.
