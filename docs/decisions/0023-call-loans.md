# 0023 · Origins of signatures and loans through calls

**Accepted** by the owner on 29 December 2026 · 23 December 2026 · Slice 8, part 3. Rows marked "owner" were answered by the owner on that date. The acceptance covers the rows marked "proposed" too.

This record covers part 3a, the origin of a signature, and part 3b, loans through calls. Rows of part 3b are marked (3b). The [spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-23-slice-8-part-3.md) is approved. It extends [ADR 0020](0020-loan-checking.md) and [ADR 0022](0022-view-cuts.md), both accepted.

## Context

A caller must learn what a returned view borrows from the signature alone. [ADR 0006](0006-origin-clause.md), clarification 1 of [ADR 0017](0017-slice-8-rulings.md) and decision 9 of [ADR 0021](0021-feature-audit-rulings.md) give the rules. They leave open where the origin is computed, how a return is checked against it, and what a caller learns of a view that a callee stores.

**Changed by [ADR 0038](0038-static-origin-and-receiver-borrows.md), not implemented.** Its rows "What `from` may name" and "The caller's side (3b)" are replaced once the receiver rule is built.

- A `read` or `edit` receiver is a possible origin whatever its type holds. This changes the rows "Visibly holds data" and "Nothing to infer from" for receivers, and the last bullet of [Consequences](#consequences).
- It adds `from static`. The "Conformance" row covers it: a method that borrows nothing conforms to any interface origin. Where the interface says `from static`, the implementation must say it too.

## Decision

| Subject | Decision | By |
|---|---|---|
| Inference | Decision 9 is implemented in part 3: an origin is inferred only from a `read` or `edit` parameter that visibly holds data, or the receiver | owner |
| Delivery | Two pull requests: 3a, then 3b | owner |
| Visibly holds data | A view, an array, a `Buffer`, a `String`, an `Option` of one or a `Result` with one as its success type, after aliases. A bare `T`, a struct and an enum do not | proposed |
| What `from` may name | Any `read` or `edit` parameter that contains borrowable storage, structs included, or `self`; since 3b also one that holds a type parameter by value. Anything else, and `from` on a result with no view, is NX0206 | proposed |
| Nothing to infer from, no `from` | The header is accepted, unless the result is a `ViewMut` (NX0206). The signature has no origin: its result is static data for every caller | proposed |
| A struct parameter that no `from` names | NX0205 at the `return` that borrows from it, not a header error, so a function that returns only static data stays valid | proposed |
| One computation | The header check records the origin in `Analysis::origins`. Conformance, the check of returns and `--emit=interface` read it there. No entry means no origin | proposed |
| Conformance | Origins are compared by parameter position, or as the receiver (NX0603). A method with no origin conforms to any interface origin. Two constraints that give one method must have equal origins | proposed |
| Returns | One forward pass over the holders of ADR 0020 finds the returns that hold a view of a lent parameter other than the origin. It is linear in holders and edges, whatever the number of parameters | proposed |
| A view stored through a `ViewMut` parameter | It is from then on what that parameter views, so it may be returned from that origin | proposed |
| NX0205 among the other codes | After NX0202 and before NX0209, in the order of ADR 0019. A return with an NX0202 has no NX0205 | proposed |
| Conservative counter | An NX0205 counts as "more than one origin" when `from` could name every parameter that the view is of and that is not the origin | proposed |
| `from` and type parameters (3b) | `from` may name a parameter or `self` that holds a type parameter by value, and it is never inferred. Without this, a generic function that forwards a view of a `T` could not be written at all | owner |
| Result of a call (3b) | It holds what the argument at the callee's origin holds or lends after the stores of the call: the storage of an owner, or what a view views. With no origin it holds nothing. It is exclusive where its type is a `ViewMut`, alone or in an `Option` or `Result`. A built-in method has its receiver as origin, and a call through a constraint has the origin of the interface | proposed |
| A `ViewMut` as origin argument (3b) | The result holds its binding too, as a reborrow, since the elements can be owners. An `Option` or `Result` of a view passes on only what it views | proposed |
| Results with no name (3b) | They are loans inside their expression, as `head(p)` in `append_view(p, head(p))` (NX0204) | proposed |
| Calls that may store a view (3b) | After a call, each `edit` argument that is a `ViewMut` of views may hold what every other `read` or `edit` argument, the receiver included, holds or lends. A `ViewMut` source gives its binding too. This comes from the signature alone | owner |
| The same call twice (3b) | `fill(out, scratch)`, with `out` a `ViewMut` of views and `scratch` a `ViewMut`, stays NX0201 the second time. The stored-view rule gets no exception | owner |
| A storing call among the codes (3b) | It is a store: a local, `take` or temporary source is NX0202 at the call, and what may be stored is used at the exit of the function (ADR 0019). The hold is exclusive only where the element type contains a `ViewMut` and the source is `edit`. It adds no cause to the counter | proposed |
| Cost of a storing call (3b) | Each source has one holder, or two where targets of both kinds exist, and prefix and suffix chains join all but the target. The edges are linear in the arguments | proposed |
| The caller's side (3b) | The result holds nothing where the type of the origin argument at that call has neither storage nor a type parameter held by value | proposed |
| A `ViewMut` that replaces itself (3b) | After `x = f(x)`, with `x` a `var` of type `ViewMut<T>`, the new value of `x` does not hold the reborrow of `x` that made it, through unnamed temporaries, `?`, `catch` and `match` values included. It holds all else: what the old value viewed, the reborrows of other bindings and what a call may have stored. The argument is [below](#why-x--fx-releases-x) | owner |

### Why x = f(x) releases x

A reborrow of `x` stops the program from using `x`'s old value while a view made through it lives. `x = f(x)` overwrites that value. A `ViewMut` is not `Copy`, a callee cannot assign its `ViewMut` parameter, and no view points at the binding's own slot, so afterwards no name reaches the old value. The new version of `x` therefore need not hold `x`'s reborrow. It keeps all that the old value viewed, so owners and parent views stay blocked. The store is still an edit of `x`, so any other live holder of the reborrow, the caller included, is NX0201.

Limits: this is an argument over the checker's rules, not a machine proof. It assumes that the holder graph is complete and that signatures describe every store. Revisit it if a `ViewMut` becomes `Copy` or gets a destructor, a view of a binding's slot becomes possible, a callee may replace a `ViewMut` parameter, or structs hold views. Assigning through a `match` binding stays NX0201. Today a body can give such a result only from another call, as a part of a `ViewMut` cannot be returned (NX0207).

### Known rejections

These programs can be safe and are rejected. The first follows from an owner decision (above).

| Program | Code | Why |
|---|---|---|
| `fill(out, scratch)` followed by any later edit through `scratch`, a second call included, with `edit out: ViewMut<View<u8>>` and `edit scratch: ViewMut<u8>`. Tokenizer and parser loops have this shape | NX0201 | The first call may have stored a view of `scratch` in `out` |
| A local array or `Buffer` as scratch beside a `ViewMut` of views | NX0202 | It is a store of a view of a local, even if the callee only reads |
| A source whose element type fits no element of the target, as a `Buffer<u32>` beside a `ViewMut<View<u8>>` | NX0201, NX0202 | Element types are not compared |
| A view from an `edit fn` of a `T: Copy`, or one such a call may store | NX0202, NX0205 | The receiver borrows the binding, though a `Copy` value owns no storage |
| `match maybe_rows(x) { .some(m) => { x = rows(m[..]) } .none => {} }`, then an edit through `x` | NX0201 | `m` is a name for a view through the old value, so the exception for `x = f(x)` does not apply. Binding `m` is NX0210 already, as a `ViewMut` is not `Copy` |

### What the exit protects

What is stored through a `ViewMut` stays with the caller, and the checker shows that as one use at the exit of the function. This relies on every function having an exit. In a body that never leaves, nothing would keep such a view alive after the last use of the `ViewMut`. Revisit it with `for { }` (ADR 0021), which can make such a body.

## Consequences

- A private field no longer changes what a signature means for parameters. A function that borrows from a struct parameter needs `from`. For receivers this holds only once [ADR 0038](0038-static-origin-and-receiver-borrows.md) is built: today a receiver's origin is inferred only if its type holds storage, private fields included.
- `return whole(scratch)` in a function with `from input` is NX0205, and the examples of the reference that clear a packet under `payload(packet)?` are rejected. No corpus case is pending, and the machinery for pending cases is gone.
- Only a signature decides what a caller may do, so changing a body changes no diagnostic of a caller, in this module or another.
- A function that keeps views in a `ViewMut` of views and also needs scratch space has to get that scratch from its caller, and can lend it for editing to one such call only.
- The second cause of the counter, always 0 in ADR 0020, now counts.
- A type with no storage cannot implement `fn f(v: View<u8>) -> View<u8> from self`: its method infers `v`, and may not write `from self`. ADR 0038 (not implemented) changes this: the receiver then counts, so the method has two possible origins. Without `from` it is NX0206, and `from self` may be written.

## Rejected

- Treating the result of a call as borrowing every argument: it rejects `select_field`.
- Forbidding a callee to store the view of one parameter in another: it makes such helpers impossible.
- Inferring origins from bodies: a caller would depend on a body, and a cycle of calls would need a fixed point.
- Computing the origin again at each use: the uses could disagree.
- One solver run for each parameter to find NX0205: one linear pass is enough.
