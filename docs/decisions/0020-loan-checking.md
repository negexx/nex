# 0020 · Loan checking

**Accepted** by the owner on 29 December 2026 · 23 December 2026 · Slice 8, pull request 2b.

This record fixes the design of the loan checker as it was built, inside the approved [spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-22-slice-8-ownership.md), [ADR 0017](0017-slice-8-rulings.md) and [ADR 0019](0019-loan-rulings.md). The code is `roots`, `holders`, `loans` and `walk` in `compiler/analysis/ownership/`, and the merge in `ownership.cpp`. It reports NX0201, NX0202, NX0203 under a loan, NX0204 and NX0209 inside one function. In that pull request a call result carried no loan. Since part 3b it holds what its origin argument holds or lends, and a call may store a view ([ADR 0023](0023-call-loans.md)). At that time there was no code generation. Nothing here is a benchmark: the costs below come from reading the code.

[ADR 0022](0022-view-cuts.md) removed the structs that hold views, `take` view parameters and view field defaults; the table and the consequences describe the checker without them.

## Context

The [move checker](0018-move-checking.md) follows values, not what is borrowed of them. The loan rules need, at each access to an owner, whether a pending operand or a view that is used later depends on it, and whether a view lasts longer than what it views. A stored set of owners for each view, or a table of blocks by locals, grows with the square of an ordinary program.

## Decision

| Subject | Decision |
|---|---|
| Roots | Three kinds: the storage of a local, the storage of a temporary, and the opaque data of what a view parameter or binding views. The storage of a named constant is no root: a view of it holds nothing. A temporary holds a set of them, made in one pass over the reached blocks. Each hold says whether it is exclusive, whether a named view supplies it, whether the root only holds a `ViewMut`, and where it was formed. Sets are shared along chains of ranges |
| Call results | They held nothing in pull request 2b. ADR 0023 replaces this row: they hold loans now |
| Loans in one statement | An operand is lent from where it is made to the instruction that takes it with other operands: a call argument, the base of an index, range or write, and a spread source. The blocks of a loan are found by walking back from that instruction, 64 loans at a time, so an edit on a path that never reaches it is outside the loan. Two arguments of one call with one root, of which one edits, are compared directly |
| Holder versions | What may hold views is a temporary, a local that passes a value on (a `match` or `catch` value), or a version of a binding. A temporary that only borrows an element of a view, as `w[0]` in `put(w[0], n)`, is a holder too, so a named view is live while such an operand waits. A binding has a new version where it is given a value, where an element that a `ViewMut` in it leads to is given a view (that version has what the one before holds too), and where versions meet while it is live. This is pruned SSA over view-holding locals only, on `flow/dominators` |
| Edges | Each holder lists the holders whose views it has. The edges are fixed by one walk down the dominator tree, before anything is spread along them |
| Liveness | Backward, over the blocks, 64 holders at a time. Only holders that a view of an accessed root reaches are looked at |
| Which roots a holder has | Found for the same batch of 64 holders by walking the edges back, and dropped after the batch. Nothing is stored for each pair of holder and root |
| Blocked accesses | An edit, a move or the end of a block is blocked by a live holder that has the root. A read is blocked only where the root is held exclusively, by a `ViewMut` |
| Reads through a range of a `ViewMut` | The range borrows its base to edit, whatever is done with it. So the read is recorded where a read consumes the range, at the name of the binding, as in `w[1..].len` |
| Views stored through a `ViewMut` | `w[0] = v` is a store through `w`: it adds what `v` views and releases nothing. The caller has the view too, so one more holder for each graph collects all that is stored so. It has versions as a binding does, and its use is the function's exit (ADR 0019), whatever becomes of `w`. What is refused at such a store as too short (NX0202) is held by neither, so nothing is reported again for it |
| Views that outlive their owner | A value is judged where it is given to a binding, to the result (`$ret`) or through a view that the caller lends. 64 owners at a time are spread forward along the edges to those values. A temporary is too short for a binding that began before it. For what lasts longer than the function, so is everything that the function owns or was given to keep. A binding that is refused passes the view of the temporary on to nothing |
| Block ends | `EndScope` of a named local is an access. Where a holder of it is used later, the report is one NX0202 for the owner, at a next use found by a forward walk, 64 starts at a time. A `return` that has that use takes the report, and one after the block is not reported |
| One report for each access | Within the loan checker: NX0201, NX0203, NX0202, NX0205, NX0209, NX0204, then one for the accesses of one root in one operand |
| Merge | Across the checkers, the order of ADR 0019: NX0210 or NX0211, NX0208, NX0207, NX0201, NX0203 (of a loan, then of the move checker), NX0202, NX0205, NX0209, NX0204. An NX0202 is also dropped where the value has a use of the same owner after its move. The diagnostic limit and its note count what is left (with more than `max(limit, 256)` other findings the note can count a move that the merge would have dropped) |
| Explanations | The view start and last use of a report are found after the limit, for the kept reports only. Each takes time linear in the graph |
| Conservative rejections | `Classify::yes`, which only `count_rejections` passes, records the field path of each borrow. A conflict is conservative when the loan's path and the access's path split at different fields. `check` records no paths |

## Consequences

- With B blocks, E edges between holders and between blocks, and V holder versions, the liveness and root walks take on the order of (V / 64) x (B + E) in the worst case. The other walks are batched the same way over loans, owners and starts. A function with no view and no lent operand makes no holder and runs none of them.
- Stores through a `ViewMut` on many branches make V and B grow together, so the time is quadratic in the number of branches.
- The counter runs the holders once more for each distinct field path that is refused, so it is quadratic in the number of those. The compiler's check does not pay for this.
- The kept reports are explained one at a time, so an unlimited run of a program with many loan errors takes time that grows with errors times graph size.
- The counter counts too few: views of two fields that are united keep only the path that both are part of. Its second cause, a view with more than one origin, was always 0 here. It counts since NX0205 is checked ([ADR 0023](0023-call-loans.md)).
- Closed by part 3 (ADR 0023): the loan of a call result, which three corpus cases waited for, and a call that stores an argument, as `put(w, p[..])` where the body does `w[0] = v`.
- A view that is refused at a store as too short can still give a second report where it was taken through a local `ViewMut`: the root of that binding is kept.
- Every conflict is between whole owners, so disjoint fields are rejected ([ADR 0017](0017-slice-8-rulings.md)). [ADR 0021](0021-feature-audit-rulings.md) ruling 19 reverses this. It is not implemented.

## Rejected

- Roots that ignore the flow of control: a false NX0201 after a view binding is given another view.
- A stored set of roots for each holder: quadratic for a chain of views.
- A dense table of blocks by locals, and a walk of the syntax tree: ruled out by the spec.
- Treating a call result as borrowing every argument: it rejects valid programs.
