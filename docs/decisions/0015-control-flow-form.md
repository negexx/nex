# 0015 · Control-flow form

**Accepted** by the owner on 22 December 2026 · written 20 December 2026 · Slice 7, control-flow form. The [open points](#open-points) for ownership are settled in [ADR 0017](0017-slice-8-rulings.md) where it says so.

This record fixes the decisions that slice 7 took inside the approved [spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-20-slice-7-control-flow.md) and [plan](https://github.com/negexx/nex/blob/765a180/docs/plans/2026-12-20-slice-7-control-flow.md), and the rulings made while building it. It describes the code as it is now. The slice merged in PR #14. `clang-tidy` ran once over the whole tree, every finding was fixed and the files with findings, and those edited after, were checked again; the full gate passed on `clang-cl-debug` and `msvc-debug` (what was run is in the [backlog](../backlog.md)). A review after that run changed five things, which sections 3 and 4 and the open points describe: guard facts, parentheses, open array lengths, element places and the wording of two open points. The owner then ruled that parentheses are transparent, which changed the lowering of a parenthesized binding (section 3) and amended the spec. For it `clang-tidy` ran on the changed files only. Slice 7 added no ownership checker and no code generation, and nothing here is a benchmark. Slice 8 added a check of moves ([ADR 0018](0018-move-checking.md)). Where this record and the spec differ, the spec is the approved text.

## Context

`nex check` types a program but has no model of the order in which it runs. Slice 8 (ownership), the bounds proofs of the [safety plan](../plans/safety-and-effects.md) and slice 9 (cleanup and lowering) all need one.

| Option | Trade-off |
|---|---|
| 1. A graph over places and numbered temporaries | One order for ownership, proofs, cleanup and lowering. The most code in this slice |
| 2. Ownership events that point back into the syntax tree | Smaller, but slice 9 would walk the syntax again and the two walks would have to agree |
| 3. Slice 9's typed IR, built now | One form only, but it needs concrete types, traps and cleanup, and it puts lowering before checking |

The project owner chose option 1 on 20 December 2026.

## Decision

### 1. One graph for each body

There is one graph for each function and method with a body (a generic one once, not per instance), each `test` block and each struct field default. The code is in `compiler/analysis/flow/` (namespace `nex::analysis::flow`), part of `nex_analysis`. It lowers, verifies and prints. It reads the syntax trees, the finished resolution (through `names::Queries`) and the side tables of a package with no error diagnostic, and it types nothing again. The [evaluation order](../reference.md#evaluation-order) of the reference is what it implements. The later slices read the graph and do not walk the syntax tree again to find an order.

A graph holds locals, temporaries and blocks of instructions, each block with one terminator. A *place* is a local or a temporary with field, element and payload projections. An instruction that reads a place says how: `copy`, `move`, `transfer?`, `borrow read`, `borrow edit`, `view read`, `view edit` or `access?`. What the type tables do not give is marked with `?` and is never guessed, with the one exception under [open points](#open-points). `begin` and `end-scope` mark storage, and **`end-scope` never means destroy**. An early exit jumps into a shared chain of scope ends. A branch on an integer comparison has a fact on each edge, computed from the graph and not stored. Every block, instruction, terminator, local and temporary has a source span.

### 2. Decisions taken in the plan

| # | Decision, as built |
|---|---|
| F1 | `Analysis` gained three things the lowering needs: the `match` arms that no value reaches, the declared type of `self` and of a field, and the type of the value a function returns (`Result<T, E>` with `throws`). The spec named only the first |
| F2 | `$ret` exists for a function that returns a value or throws, and for a field default. A `test` block and a `void` function that does not throw have none |
| F3 | Markers are for `let`, `var`, pattern bindings, `catch` captures, the `for` binding, `take` parameters and a `take` receiver, owned temporaries, join locals and the hidden local of a `match` scrutinee (`$k`). `read` and `edit` parameters and receivers, the hidden loop counter and `$ret` have none. An owned temporary is begun just before the instruction that defines it, unless F5 moves it |
| F4 | A temporary and a join local live to the end of their statement and end in reverse order of creation. An `if`, `for` or `match` statement includes its header. An expression body and a field default are one statement each. An expression body ends its temporaries in the exit chain, a field default before its jump |
| F5 | Amended while building. While a `&&`, short-circuit disjunction, `match` or `catch` region of a statement is open, an item with statement lifetime made inside it is begun in the block where the outermost open region branched. One made after the region has closed is begun where it is defined. `?` does not rejoin, so it opens no region. The plan's wording also moved later items, which the verifier's scope rule rejects for a valid program |
| F6 | Every exit, the normal end included, jumps to the chain block of the innermost open item. A chain block ends one item and jumps to its parent's. The chain of nothing is the one block with `return`. Chain blocks are made on demand |
| F7 | A read site copies a value that is known to be `Copy` and holds no view, and borrows any other place. "Holds a view" means `View`, `ViewMut`, `str`, or an `Option`, `Result` or array of one. A temporary at a transfer site is used as it is, and consumed |
| F8 | `print` and `assert` take their arguments at a read site |
| F9 | The `expect` of `expect.equal` and `expect.error` is no operand |
| F10 | A call of a built-in method takes its receiver and parameter modes from the built-in table (`compiler/names/builtins.cpp`), and the lowering keeps no copy of it. The table lists no parameter of `expect.equal`, so `flow/modes.cpp` reads both, as their described signature marks neither. `.len` is the `len` instruction, and it reads its base whatever is done with the length |
| F11 | `Copy` has three answers, yes, no and open, computed in `flow/modes.cpp`. It mirrors the private rule of the type checker, which counts unknown as `Copy` |
| F12 | A local `const` and a `comptime assert` lower to nothing. A use of the name is `const <name>` |
| F13 | A fact comes from the instruction that defines the condition in the branch's own block. A condition defined elsewhere has no fact |

F1, F8 and F11 were flagged for the owner.

### 3. Decisions taken while building

| Subject | Decision |
|---|---|
| Owned temporary scrutinee | A `match` moves it into a hidden local of statement lifetime, and the arms test and bind through that local. Without it, an arm that binds the whole value would consume a temporary that its sibling arms use |
| Forming a `ViewMut` | A range of type `ViewMut<T>`, or a range or place converted to one, borrows the base to edit, although nothing is written. A range of an owner that is converted is a `subview` of type `ViewMut<T>`, with no `view edit` after it, as `view edit` forms a view from an owner |
| Case tests | A test is by name, because a built-in case has no symbol, and it is never marked `?` |
| `test` blocks | `fail-test` takes the error value, whose type it keeps, and the graph keeps the string that names the test |
| Operand with no value | A member or path read through a type parameter, or a `void` call beside an operand of open type, is defined by its own instruction, `%n: ? = value? <source>`, which the verifier rejects once types are resolved |
| `?` that cannot propagate | On an open operand, the checker accepts `?` in a function that neither throws nor returns a `Result`. With no `$ret` the error edge leaves without a write. In a function that returns another type it writes `.err` to `$ret` as written |
| `static` | A view of an array literal of literals has no owner. Number (negated too), string and `bool` literals count, with parentheses around them, and so do nested array literals of these. Named constants, cases and spreads do not. Since [ADR 0022](0022-view-cuts.md) the storage of a named constant is static too |
| Dependencies | `uses:` also lists a constant named only in a local `const` initializer or a `comptime assert` |
| The spec's third example | It wrote `copy path` for the `str` parameter of `File.open`. The graph has `borrow read path`, as the spec's own [Values](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-20-slice-7-control-flow.md#the-graph) rule gives for a value that holds a view. The spec text was corrected, with a note that says so |
| Guard facts | A fact needs both operands of the comparison to be integers, an untyped integer included. A type parameter, a type that was handed off or a float on either side gives none, so `1 < x` and `x > 1` agree. The verifier does not compute facts; the printer is their one reader |
| Parentheses | The owner ruled on 20 December 2026 that parentheses are transparent to ownership, access modes and place identity, and that adding or removing redundant ones keeps the meaning of a program. `(e)` lowers as `e` in every position: an argument, a receiver, a scrutinee, the base of a member, an index or a range, a value converted to a view (including a `ViewMut` reborrow), an arm value, a `catch` operand or fallback, and `?`. So `peek((x))` borrows `x`, `(x).clear()` borrows it to edit, `match (o)` does not move `o`, `fill((w))` reborrows, and `let c = (x)` moves because `let` is a transfer site, as `let c = x` does. Parentheses make no instruction and no temporary, and the checker records a conversion to a view on the outermost expression, so the lowering gives it to the expression inside. A read, a view or a value that the parentheses hold takes the span of the expression inside, so `copy h.r` for `match (h.r)`, `(h.r)?` and `_ = (h.r)` starts at the `h`, as does `static` for `see(([1, 2]))` and `value?` for `x == (nothing())`. What is the result of the whole expression, such as the case test of `(h.r)?`, or a block or closing of an arm, keeps the span that starts at the parenthesis, as the source of that expression does. `work: nodes` counts each parenthesis pair as a node, so it can differ between a parenthesized and an unparenthesized source while the graph does not. The spec's sentence that `peek((packet))` moves was amended by the owner, and the reference's [transfer sites](../reference.md#implicit-transfer-sites) no longer lists a parenthesized expression |
| An open type | A type is open, and printed `?`, when it is an error, or when a part of it, at any depth, is handed off or is an array whose length is left to slice 6. The printer, rule 6 of the verifier and the field projection use one function, `is_open_type` |

### 4. The verifier

It checks six rules: one entry, one terminator in each block, targets that exist and an index in each element of a place; one definition for each temporary, which dominates every use; `begin` and `end-scope` that nest; at most one consuming instruction for an owned temporary, and a payload move only behind the test for its case; a span on every node; and, in *resolved* mode, no `?` mark: no open access, name or type. Rules 2 to 4 apply to reached blocks. It does not check that a local is written before it is read. A graph that fails is an internal error of the compiler, status 70, not a diagnostic. Since slice 8 the driver verifies in *resolved* mode, for every check and for `--emit=cfg`; *built* mode, which allows the marks, is left to tests.

### 5. The printed form

`nex check --emit=cfg` prints every graph of a package that has no error, in module path order and then source order. The text is for people and is **not a stable format**, so nothing may parse it. It cannot be used with `--json`. After each graph, `work:` gives the syntax nodes lowered, blocks, instructions and temporaries, and `uses:` the functions, field defaults and constants that the graph refers to, for [INC1](../backlog.md#incremental-checking). Since slice 8 graphs are built for every check with no type error, one at a time.

## Open points

For slice 8, ownership:

- **Closed by slice 8** ([ADR 0018](0018-move-checking.md)): the move checks find these on every path, and the verifier keeps its rule. A payload can be moved twice and pass rule 4. So can a temporary that is defined outside a loop and consumed by one instruction inside it, and a use that dominates the consumption and is reached again by a back edge. Rule 4 as the spec words it, "at most one consuming instruction" and "every other use dominates that one", does not reject them, and a review confirmed with hand-built graphs that the verifier accepts them. Two rules would. A payload place is moved once: a move that an earlier move of the same place dominates is rejected. That is one more count in the walk of the dominator tree that the payload check makes already, O(n log n), and it misses a second move after a join. A temporary that is consumed in a loop is defined in the innermost loop that holds the consumer: that needs the loop nesting forest of the graph, a new analysis that is linear up to an inverse Ackermann factor, with a decision for loops that have several entries. A payload moved inside a loop is closed by neither rule: the first needs the two moves to dominate one another, and the second is about whole temporaries. Slice 8 follows moves along paths and has to find both anyway, so the graph does not check them first, unless the owner asks for it.
- **Closed by slice 8** ([ADR 0017](0017-slice-8-rulings.md)): a move of a loan is rejected with NX0210 or NX0211. A binding of a whole non-`Copy` scrutinee that is a place lowers to `borrow read` and then `move` of the loan temporary. `?` and `catch` on a place such as `s.r` with a payload that is not `Copy` do the same. The reference calls a scrutinee not a transfer site, and NX0210 speaks of payloads only. Slice 8 needs a rule, and a `move` of a loan temporary means moving what was borrowed.
- A spread is a loan on its source, and the elements are copied when the array is built. No rule says what `[..a, change(a)]` holds.
- A view of a named constant array, as in `let v: View<u8> = TABLE`, is a view of a statement temporary: `const TABLE`, then `view read`, and the temporary ends at the end of the statement. Slice 8 would reject a later use of `v` unless it is told that such a view outlives the statement. **Closed by [ADR 0022](0022-view-cuts.md)**: the graph is unchanged, and the loan checker treats the storage of a named constant as static.
- The checker accepts a `ViewMut` formed from a range of a `View`, of a `str`, or of a subview of an owner, as in `fill(v[1..])`, `fill(s[1..])` with `s: str`, and `fill(buf[1..][1..])`. The graph has a `subview` of type `ViewMut<T>` whose base has type `View<T>` in the first and the last, and `str` in the second, so a later rule must treat `str` like `View<T>`. The reference rejects the first two (NX0207): its wording speaks of a binding, an element or a subview of one. It says nothing of a subview of a subview of an owner, as in the last, so slice 8 needs a rule for that.
- The reference gives no rule or code for an index or a bound that edits or moves the base of a *read*, and no corpus case records one. The indexed *write* has its two codes.

For slice 6, what the checker accepted. **Closed by slice 8:** each form is now rejected or gives a graph that verifies in resolved mode (`AnalysisGenericBodies.NoOpenFormReachesTheGraphs`; `one.x` is NX0401):

- A `void` argument or part gives no operand, so a call or aggregate can have fewer operands than parameters, `let x = nothing()` never writes `x`, and `T.x = nothing()` stores nothing. A `void` `match` arm or `catch` fallback beside a value of open type leaves the join local unwritten on that path.
- A `void` operand beside an operand of open type, as in `x == nothing()`, and the same in an index, a loop bound or a compound assignment.
- `?` on an open operand in a function that cannot propagate the error.
- A member of a function name, `one.x`, which lowers as `value? one.x`.
- `T.x.go()` without parentheses lowers as `call? go()`: `T.x` is neither written nor marked.

Limits:

- The spec's [reviewed choices](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-20-slice-7-control-flow.md#reviewed-choices) approve copying a type parameter declared `Copy`. What is open is only the assumption that such a type holds no view: a read of it prints `copy`, although the argument may be a `str` or a `View`. The owner should decide it.
- "Holds a view" does not look into struct fields or `Buffer` elements. No access changes, because neither a struct nor a `Buffer` is `Copy`.
- The `Copy` rule exists twice, in `flow/modes.cpp` and in the type checker. Slice 6 adds constraints, and one shared rule should follow.
- `uses:` does not list a constant named only in a type, as the length in `[u8; size]`, or a field default used only in a local `const` initializer. An incremental checker would need both.
- Two `impl` blocks of one generic type with different arguments print the same graph heading.
- No test of the driver reaches status 70.

## Consequences

Slice 8 reads graphs, with every mark resolved, and verifies each in resolved mode before it analyzes it. Slice 9 inserts cleanup only where a value is still held, so a file that `close` consumed is not closed again. A new expression or statement form needs a lowering rule. Facts are only what a branch edge implies; joining and discarding them is for later slices.
