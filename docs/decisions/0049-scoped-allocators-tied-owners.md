# 0049. Scoped allocators: tied owners

- Status: accepted by the owner on 30 December 2026. The lifetime rule below is the replacement from an [adversarial review](../reviews/evaluations/allocator-b-attack.md), which found holes in the first one. Partly implemented: its three signature rules (ADR 0050), not the lifetime rule
- Date: 2026-12-30
- Design: [allocator options](../proposals/api/allocation/allocator-options.md), design B
- Keeps: [ADR 0034](0034-vec-and-stored-allocator.md)
- Amends: [ADR 0006](0006-origin-clause.md) (`from` on a result that holds an owner, and on an `edit` parameter), and [ADR 0019](0019-loan-rulings.md) to [0023](0023-call-loans.md) where they speak of views only

## Context

Every container stores its provider in the value ([ADR 0034](0034-vec-and-stored-allocator.md)). Slice 12 has only providers that live as long as the process. An arena does not, and `Allocator` is `Copy` with no origin, so nothing would stop a `Vec` from outliving one.

## Decision

A handle taken from a provider with a shorter life is **tied** to it, and so is every owner built with that handle. The type does not change: `Vec<u8>` is one type for every provider. The loan checker follows the ties.

### Public API of the first version

```text
Allocator                                        Copy. May be tied to a provider
    static fn heap() -> Allocator                tied to nothing

Arena                                            not Copy, has cleanup
    static fn new(mem: Allocator) -> Arena       no request. Its chunks come from mem
    fn allocator() -> Allocator from self
    edit fn reset()                              keeps the largest chunk, releases the others

TestAllocator                                    not Copy, has cleanup
    static fn new(fail_at: Option<usize> = .none) -> TestAllocator
    fn allocator() -> Allocator from self
    requests, live_blocks, live_bytes: usize     read only

Vec<T>
    static fn new_in(mem: Allocator) -> Vec<T>
    fn allocator() -> Allocator from self
    fn clone(mem: Allocator) -> Vec<T> throws(AllocError)

String
    static fn new_in(mem: Allocator) -> String   never allocates
    fn allocator() -> Allocator from self

Unique<T>
    static fn new(take value: T) -> Unique<T> throws(AllocError)     on the heap
    static fn new_in(mem: Allocator, take value: T) -> Unique<T> throws(AllocError)
```

An owner made with `new_in` is tied to what `mem` is tied to. So is the handle that `allocator()` returns: it is tied to the provider, not to the owner.

`Unique.new(value)` is `Unique.new_in(Allocator.heap(), value)`. Each makes one request. On failure the value is consumed and cleaned up, as with `Vec.insert` ([ADR 0048](0048-vec-operation-names.md)). It replaces the constructor sketch of [ADR 0047](0047-unique-heap-ownership.md). The rest of `Unique<T>` is not designed. `String.new_in` is already in the [String proposal](../proposals/api/text/string.md), and the rest of `String` stays a proposal.

### Lifetime rule

A **provider** is an `Arena` or a `TestAllocator`, and later any other type that owns an allocator's state. A place **holds a provider** if its type has one by value, in a field, payload, element or container. A type parameter counts as holding one. Locals, parameters and temporaries are all places.

A value with cleanup is **held** from its initialization until every path has moved it or cleaned it up. Any other value is held until its last use. Temporaries, operands that wait for the rest of their statement, and closure captures are held too.

1. **Ties follow values.** `x.allocator()` on a provider is tied to `x`. A value made with a handle, or taken, copied or borrowed out of another value, has the ties of that handle or value. Putting a value in a place adds its ties to that place. If the place is reached through a loan, the ties are added to everything the loan may be of. Where paths meet, ties add up. Only assigning a whole local or parameter by its own name replaces its ties, and never inside a closure that captured it.
2. **A provider waits.** While a value tied to it is held, a provider, and any place that holds it, cannot be moved, assigned or edited (NX0203, NX0201). One call cannot take a provider by `edit` or `take` together with another argument, receiver or capture that is tied to it (NX0204). Reading it is allowed.
3. **Nothing outlives its provider.** This holds on every exit, `?`, `throw` and `return` included. No value may be tied to a provider inside itself (NX0202).
4. **A signature says what flows.** With no clause, a result, an error and each `edit` argument may gain what the `take` and `edit` arguments held on entry. If there is exactly one parameter of type `Allocator`, the result and the error are also from it. A written `from` is the whole list and replaces this default. `from static` means nothing is gained. `from p` means what `p` held on entry and, if `p` holds a provider, that provider. A parameter's own provider never flows without `from p`, and never out of a `take` parameter. The mode decides, not the type: a `T`, a view and a `ViewMut` follow the same rule. A function-typed parameter counts as an `edit` argument. The body is checked against this at every exit (NX0205). A `drop` block is checked as an `edit fn` that gains nothing.
5. **What is shared is untied.** A value put into a channel, a `Mutex`, a `Shared` or a started thread has no ties (NX0202).
6. **Conformance.** An implementation has the same clauses as its interface. It may gain less, never more. It may not ask for `from static` on a `take` parameter unless the interface does. A function passed by name for a function type must fit the default.

`Allocator` cannot be a type argument except in `Option` and `Result`, also inside a `Copy` type (NX0602). So there is no `Vec<Allocator>`.

A program that never names `Allocator`, `Arena` or `TestAllocator` meets this rule only when it hands a parameter to a new thread.

### Threads

A tie is a loan. A started thread takes only captures that hold no loan ([ADR 0043](0043-first-version-of-closures.md)), so a tied owner cannot leave its thread. A function that hands a `take` parameter to a new thread says that it must be untied: `from static`. A provider, or a type that holds one, cannot be captured by any thread closure. A scoped thread captures a tied value only to read it. A scoped provider also remembers the thread that made it and traps on a request from another, because a function can build from `v.allocator()` without showing it.

### Order of work

1. Slice 12: ADR 0034, plus three rules that read signatures only, so that the later rule breaks less code: `from` is accepted on a result that holds an owner, two `Allocator` parameters with none named is NX0206, and `Allocator` as a type argument is NX0602.
2. The tie rule, with `TestAllocator` as its first scoped provider. No `from` on parameters yet.
3. `Arena` on the heap, together with `from` on `edit` parameters.

`Unique.new`, `Unique.new_in` and `String.new_in` arrive with their types.

### Left out

None of these is decided. Adding one later breaks no program.

| Name | Add it when |
|---|---|
| `Arena.fixed(storage)`, over the caller's bytes | A program has no heap. It needs its own exclusive loan on the bytes |
| `arena.reserve`, `arena.used_bytes` | A program needs to tune or measure an arena |
| `BlockPool` | Real programs show that the heap is too slow for them |
| `Provider`, `Custom<P>` | `unsafe` is built. They let a user write an allocator. `Custom<P>` replaces the proposal's `Allocator.of`, which had nowhere to keep its descriptor |
| `from` on a struct field | A later record. It lets a struct own its arena and vectors, through `Unique<Arena>` |

`max_bytes` is not part of any public interface here. Whether a user's provider declares it is decided with `Provider`. Zeroed and shrinking requests, a replaceable global allocator and allocator comparison are not wanted by any container today.

## Reasons

- It keeps the accepted decision, and slice 12 is the same work with or without it.
- A dangling allocator is a compile error, not a run-time count.
- It uses the clause Nex already has for views.
- A heap-only program learns nothing new, apart from the thread case.

## Alternatives

| Alternative | Why not |
|---|---|
| A: counted providers | The provider's life is known only at run time, and it brings in shared ownership |
| C: the provider in the type, `Vec<T, A = Heap>` | Replaces ADR 0034, splits library functions in two, and arenas wait for slice 13 |

## Consequences

- The loan checker has to track owners, not only views. This is the largest checker cost of the three designs.
- A struct cannot yet own both an arena and vectors on it. Pass the arena in, or keep the nodes in a `Vec` and use indexes.
- `list.clear()` does not free the list's block, so it does not release its tie. Write `_ = list`.
- Nex code cannot write its own allocator in the first version.
- A function whose `from` needs two names waits for [ADR 0046](0046-several-origins-in-from.md), which is accepted and not implemented.
- It also amends [ADR 0042](0042-must-finish-types-and-the-drop-block.md) (the exit of a `drop` block) and [ADR 0043](0043-first-version-of-closures.md) (owners in closures).
- The rule was [modelled](../reviews/evaluations/allocator-b-model/model3.py), not proven. The model has no views, threads, generics, interfaces or per-field ties.

## Recommendations of the review

The owner confirmed these on 30 December 2026.

- The replacement lifetime rule.
- A written `from` is the whole list. So `fn encode(edit out: Vec<u8> from static, edit scratch: Vec<u8>)` can use scratch space on a short arena.
- `Custom<P>` in place of `Allocator.of`, when user allocators are built.
- The three signature rules go into slice 12.
- A struct that owns its arena is a later record.
