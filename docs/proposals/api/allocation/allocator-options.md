# Allocator: three designs

**Status:** proposed, not built. The owner chose B; [ADR 0049](../../../decisions/0049-scoped-allocators-tied-owners.md) records it with a smaller API, accepted. An [attack on B](../../../reviews/evaluations/allocator-b-attack.md) found that the lifetime rule below is unsound; the record has the replacement · **Rating:** P1 ([#124, explicit allocator parameters](../../feature-review.md#124-explicit-allocator-parameters-p1)). Nothing here binds the project unless an accepted decision record says so. [ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md) is accepted and binds: every container stores its provider in the value. Designs A and B keep that. Design C would replace it.

## What it is

An allocator says where a new owner's storage comes from. [Slice 12](../../../specs/2026-12-12-nex-master-plan.md#12-core-and-alloc-libraries-resources-and-buffers-stage-3) needs only the heap and test providers, which live as long as the process. Arenas, pools and allocators written by users do not, and today nothing stops a `Vec` from outliving one: `Allocator` is `Copy` and carries no origin ([allocators](allocator.md#where-allocators-come-from)). The three designs answer that question differently.

| | Design | What stops a dangling allocator | In one line |
|---|---|---|---|
| **A** | Counted providers | Run time | The provider stays alive until its last owner is gone |
| **B** | Tied owners | The loan checker | `Vec<u8>` stays one type. The checker knows which arena a value is tied to |
| **C** | Provider in the type | The type | `Vec<T, A = Heap>`. A `Vec` on an arena is another type, which borrows as a view does |

**Recommended: B**, built in stages. Slice 12 builds only what ADR 0034 already says, so choosing B delays nothing. The [comparison](#side-by-side) and the [reasons](#recommendation) are at the end.

How claims are marked: **measured** (C++ stand-ins, [below](#measurements)), **checked** (`nex check`, or `rustc` 1.97.1 with its nightly allocator feature on an equivalent program, said so on 30 December 2026), **modelled** (a [small model](#programs-that-try-to-break-b) of the rule, not the checker) and **read** (the linked source says it). Everything else is reasoned.

## The same task in three languages

Split a text in scratch memory that ends with the function, and return the last line in memory that the caller chose.

### Nex

Design B. In A, `Arena.new(mem)` can fail and takes a `?`. C adds a type parameter.

```text
fn last_line(text: View<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {
    var arena = Arena.new(mem)
    var starts: Vec<usize> = Vec.new_in(arena.allocator())
    starts.push(0)?
    for i in 0..text.len {
        if text[i] == 10 {
            starts.push(i + 1)?
        }
    }
    var line: Vec<u8> = Vec.new_in(mem)
    line.extend(text[starts[starts.len - 1]..])?
    return line            // tied to mem, so accepted. `return starts` would be NX0202
}
```

### Rust

```rust
// Third-party crate: bumpalo, with its `collections` feature. Not compiled here.
use bumpalo::{Bump, collections::Vec as BumpVec};
use std::alloc::Allocator;

fn last_line<A: Allocator>(text: &[u8], mem: A) -> Vec<u8, A> {
    let arena = Bump::new();
    let mut starts = BumpVec::new_in(&arena);
    starts.push(0);                              // aborts when memory runs out
    for (i, &b) in text.iter().enumerate() {
        if b == b'\n' {
            starts.push(i + 1);
        }
    }
    let mut line = Vec::new_in(mem);             // stable since Rust 1.100
    line.extend_from_slice(&text[starts[starts.len() - 1]..]);
    line
}
```

### C++23

```cpp
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

std::pmr::vector<std::uint8_t> last_line(std::span<const std::uint8_t> text,
                                         std::pmr::memory_resource* mem) {
    std::pmr::monotonic_buffer_resource arena{mem};
    std::pmr::vector<std::size_t> starts{&arena};
    starts.push_back(0);                         // throws std::bad_alloc
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') starts.push_back(i + 1);
    }
    const auto line = text.subspan(starts.back());
    return {line.begin(), line.end(), mem};      // nothing would stop returning `starts`
}
```

## What the three designs share

### The provider

Every design needs one interface behind the handle. A provider hands out raw memory, so writing one is unsafe in all three: a wrong size or an overlapping block breaks safe code, and no check can find it. `unsafe`, `PtrMut<T>` and `unsafe fn` are [decided](../../../decisions/0021-feature-audit-rulings.md) (ruling 18) and not built. The spelling `unsafe interface` and `unsafe impl` is new here.

```text
unsafe interface Provider
    fn max_bytes() -> usize                                      a constant for this provider
    edit fn allocate(bytes: usize, align: usize) -> Option<PtrMut<u8>>
    edit fn grow(block: PtrMut<u8>, live: usize, old: usize, new: usize, align: usize)
        -> Option<PtrMut<u8>>
    edit fn release(block: PtrMut<u8>, bytes: usize, align: usize)
```

| Operation | Contract |
|---|---|
| `max_bytes()` | The largest request it can ever serve. Containers check it before any request |
| `allocate(bytes, align)` | `bytes > 0` and `align` is a power of two. A block of at least `bytes`, aligned, uninitialized and apart from every live block. `.none` when it cannot |
| `grow(block, live, old, new, align)` | `new > old >= live`. In place or moved. The first `live` bytes are kept. `.none` leaves the old block as it was |
| `release(block, bytes, align)` | `bytes` is the size last requested, not a rounded size. Cannot fail |

A provider must not trap for lack of memory, must not call back into the container, and must keep every live block valid while it moves. Containers never ask for zero bytes. Failure becomes `AllocError` in the container, so `Provider` needs no error type.

`edit` receivers let a provider change its own state without any new language feature. Each design below says why no second access can happen during a call.

### Providers in the library

Most programs never write a provider. These are the names in all three designs:

| Name | What it does | Good for |
|---|---|---|
| `Allocator.heap()` | The process heap | The default |
| `Arena` | Hands out memory in order from growing chunks. Gives everything back at once | One request, one file, one compile phase |
| `Arena.over(storage)` | The same over the caller's bytes. Never asks for more | A fixed budget. No heap at all |
| `BlockPool` | Free lists by block size. Reuses what is released | Many small owners that come and go |
| `TestAllocator` | Counts, checks sizes, and can fail the nth request | Tests |

`BlockPool` is an allocator. It is not [`Pool<T>`](pool.md), the container with generational IDs. A `Pool<T>` takes its storage from any of these, as `Vec` does.

An arena reuses space only for its newest block: that block can grow in place, and releasing it gives the space back. For any other block, release does nothing and growth leaves the old copy behind. Zig's `ArenaAllocator` works this way ([read](https://github.com/ziglang/zig/blob/0.15.2/lib/std/heap/arena_allocator.zig)).

**An arena does not skip cleanup.** A `Vec<File>` in an arena still closes its files, in the usual order, before the arena ends. bumpalo skips `Drop` for plain arena values ([read](https://docs.rs/bumpalo/latest/bumpalo/)). Nex promises that cleanup runs once for every value ([ADR 0042](../../../decisions/0042-must-finish-types-and-the-drop-block.md)), so it cannot.

### Container calls

Same in all three, from [Vec](../collections/vec.md#public-api) and [ADR 0048](../../../decisions/0048-vec-operation-names.md). "Provider" is the one that the container was made with.

| Call | Requests to the provider | On failure |
|---|---|---|
| `Vec.new()`, `Vec.new_in(mem)` | None | Cannot fail |
| `push`, `extend`, `insert`, `reserve`, `reserve_exact` | At most one, `allocate` or `grow` | `AllocError`, container unchanged |
| `push_reserved`, `extend_reserved`, `pop`, `remove`, `truncate`, `clear` | None for the container. Destroyed elements release their own blocks | Traps on misuse, as documented |
| `clone(mem)` | At least one to `mem` if not empty, none to the source's | `AllocError`, partial clone released |
| `v.allocator()` | None | Cannot fail |
| Move, assignment, `return` | None. The provider goes with the block | |
| Cleanup | One `release` if it has a block | Cannot fail |

No container ever falls back to another provider.

## Design A: counted providers

Each provider lives in a small control block with a count. Every handle and every owner holds one share. The provider ends when the last share does.

### Signatures

```text
Allocator                                        not Copy, has cleanup. One share of a provider
    static fn heap() -> Allocator                never counted
    static fn of<P: Provider>(take provider: P) -> Allocator throws(AllocError)
    fn share() -> Allocator                      one more share

Arena                                            not Copy, has cleanup
    static fn new(mem: Allocator) -> Arena throws(AllocError)
    static fn over(take storage: Vec<u8>) -> Arena throws(AllocError)
    fn allocator() -> Allocator                  a share
    used: usize
    edit fn reserve(bytes: usize) throws(AllocError)
    edit fn reset() -> bool                      .false, and no change, while anyone else has a share

BlockPool                                        as Arena, without over, used, reserve and reset

Vec<T>
    static fn new_in(mem: Allocator) -> Vec<T>   takes a share of its own
    fn allocator() -> Allocator                  a share
```

`mem: Allocator` is a read parameter, so passing it on counts nothing. Building an owner does.

### Writing an allocator

```text
struct Counting { up: Allocator, live: usize }

unsafe impl Provider for Counting { ... }        // forwards to `up` and counts

let mem = Allocator.of(Counting { up: Allocator.heap(), live: 0 })?
```

`of` moves the provider into its control block, so the program can no longer reach it except through handles. That is why `edit` receivers are safe here. It is also why reading `live` afterwards needs an extra call, such as `take fn finish() -> Option<P>`.

### Lifetime rule

**A provider outlives everything that uses it, because everything that uses it keeps it alive.** The checker does nothing. `last_line` works as written, except that `Arena.new(mem)?` can fail. Returning `starts` would also be accepted, and would keep the whole arena alive with it.

`Arena.over` must own its storage: a view of a local array could end first, and nothing would notice.

### Operations

| Call | Work | Failure |
|---|---|---|
| `Allocator.of(p)`, `Arena.new(mem)` | One heap request for the control block | `AllocError`. The provider is cleaned up |
| `share`, `allocator()`, `Vec.new_in(mem)` | One count, atomic if values may change threads | Cannot fail |
| End of an owner | Release the block, then one count. The last one ends the provider and frees every chunk | Cannot fail. The end of an ordinary `Vec` can therefore free a whole arena |
| `arena.reserve(n)` | At most one request for a chunk | `AllocError`, arena unchanged |
| `arena.reset()` | Keep the largest chunk, free the others | `.false` if a share is out |
| End of `arena` | One count | Chunks stay while owners remain |

### Threads

A `Vec<u8>` looks the same whatever its provider, so the type cannot say whether it may move to a thread. Either every provider locks, or a request from the wrong thread traps, cleanup included. The count has to be atomic.

### Slice 12, later, and cost

- **Slice 12:** what [ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md) has, except that `Allocator` is not `Copy` from the start. Making it non-`Copy` later would break programs.
- **Later:** `of`, `Arena` and `BlockPool` need `unsafe` and nothing from the checker.
- **Checker:** no work. **Backend:** a count at every construction and cleanup of an owner, with a test that skips it for the heap.
- **Value size:** 32 bytes for `Vec`, as today.

### Programs that try to break it

| Program | Outcome |
|---|---|
| Return a `Vec` from its local arena | Accepted and safe. The arena's memory lives on, unseen |
| Reset while a `Vec` is alive | `reset` returns `.false`. A program that ignores the result keeps growing |
| Store a handle to an arena in a `Vec` that lives in that arena | Safe. The `Vec` belongs to a binding outside, and its end drops both |
| A provider that keeps a share of itself | Impossible: its state is moved in before the first handle exists. Shared ownership, if it is ever added, reopens this |
| Move an arena `Vec` to a thread | Not found while compiling |

**Good:** nothing to learn, nothing rejected, least compiler work. **Bad:** memory use depends on who still holds what, which is the question Nex wants the source to answer. It also brings in shared ownership, which [ADR 0047](../../../decisions/0047-unique-heap-ownership.md) keeps postponed.

## Design B: tied owners

A handle taken from an arena is **tied** to that arena. So is every owner built with it. The type does not change: the checker follows ties from value to value, as it already follows what a view borrows.

### Signatures

```text
Allocator                                        Copy. May be tied to a provider
    static fn heap() -> Allocator                tied to nothing
    static fn of<P: Provider>(edit provider: P) -> Allocator from provider

Arena                                            not Copy, has cleanup
    static fn new(mem: Allocator) -> Arena       no request. Its chunks come from mem
    static fn over(edit storage: ViewMut<u8>) -> Arena from storage
    fn allocator() -> Allocator from self
    used: usize
    edit fn reserve(bytes: usize) throws(AllocError)
    edit fn reset()

BlockPool                                        not Copy, has cleanup
    static fn new(mem: Allocator) -> BlockPool
    fn allocator() -> Allocator from self

TestAllocator                                    not Copy, has cleanup
    static fn new(fail_at: Option<usize> = .none) -> TestAllocator
    fn allocator() -> Allocator from self
    requests: usize
    live_blocks: usize
    live_bytes: usize

Vec<T>
    static fn new_in(mem: Allocator) -> Vec<T>   tied to what mem is tied to
    fn allocator() -> Allocator from self        tied to what the vector is tied to, not to the vector
```

These are exactly the signatures of ADR 0034 plus the scoped providers. `Allocator` stays `Copy`.

### Writing an allocator

```text
struct Counting { up: Allocator, live: usize }

unsafe impl Provider for Counting {
    fn max_bytes() -> usize { return up.max_bytes() }
    edit fn allocate(bytes: usize, align: usize) -> Option<PtrMut<u8>> { ... }   // forwards, counts
    edit fn grow(...) ...
    edit fn release(...) ...
}

var counting = Counting { up: Allocator.heap(), live: 0 }
{
    let mem = Allocator.of(edit counting)
    let packet = archive(input, mem)?
    inspect(packet)
}                                        // packet ends here, and so does the loan
expect(counting.live == 0)               // readable again
```

`of` borrows the provider **exclusively** until the last tied value is gone. Nobody else can touch its state meanwhile, which is why `edit` receivers are safe. The provider stays an ordinary local, so a test reads its fields afterwards. Forwarding needs raw calls on `Allocator` (`up.allocate(...)`), which are `unsafe fn` and left out of the list above.

### Lifetime rule

A **provider binding** is a local, field or parameter that holds an `Arena`, a `BlockPool`, a `TestAllocator` or anything passed to `of`. The heap is not one. An **owner** here is any value that can contain an allocator: a container, or a struct, enum, array, `Option` or `Result` with one inside.

1. **Ties follow values.** A handle has the ties of what it came from, and an owner has the ties of its handle. Putting an owner into another adds its ties to the outer one. Assigning a whole variable replaces its ties. Nothing else removes any.
2. **A provider waits.** While a value tied to it may still be held, it cannot be moved, reset or edited (NX0201, NX0203). The cleanup of an owner counts as a use.
3. **Nothing tied outlives its provider** (NX0202).
4. **In a signature, owners flow and handles are named.** After a call, the result and each `edit` owner may hold what any `take` or `edit` owner held. What comes from an `Allocator` parameter, or from an owner that was only read, reaches the result or an `edit` parameter only where the signature says `from`. With exactly one `Allocator` parameter, the result is `from` it without saying so. The body is checked against this (NX0205), and two `Allocator` parameters with none named is NX0206.

```text
fn archive(packet: View<u8>, mem: Allocator) -> Vec<u8> throws(AllocError)          // from mem, inferred
fn render(doc: Doc, out: Allocator, scratch: Allocator) -> String from out throws(AllocError)
fn add_all(edit names: Vec<String> from mem, text: str, mem: Allocator) throws(AllocError)
fn sibling(v: Vec<u8>) -> Vec<u8> from v
fn finish(take v: Vec<u8>) -> Vec<u8>                                               // v flows, nothing to say
```

`render` is the shape of `select_field(input, scratch)` in [ADR 0006](../../../decisions/0006-origin-clause.md): one clause, one meaning. `from` on an `edit` parameter is new syntax. `nex check` rejects both new uses today, the first as NX0206 and the second as NX0102 (checked).

**A program that never names `Allocator` never meets this rule.** It has no ties, its calls pass none on, and rule 4 allows every flow between owners. That covers everything written with `Vec.new()`, with one exception: [handing a parameter to a new thread](#threads-1).

What `from p` means depends on `p`. For a handle or an owner, the result is tied to what `p` is tied to. For a type that holds a provider by value, such as `Arena`, it is tied to `p` itself too, and nested arenas work the same way.

Two more limits. `Allocator`, and a `Copy` type that contains one, cannot be the argument of a user's generic (NX0602), because `T: Copy` could copy a handle out of a read parameter unseen. And an error thrown with an owner inside follows the rule for results.

### Operations

| Call | Work | Failure |
|---|---|---|
| `Allocator.heap()`, `allocator()`, `of` | None. A pointer | Cannot fail |
| `Arena.new(mem)`, `BlockPool.new(mem)`, `Arena.over(s)` | None | Cannot fail |
| First owner that needs memory | A chunk from `mem` if none has room, then a pointer moves | `AllocError`, nothing changed. `over` fails when the storage is full |
| `arena.reserve(n)` | At most one request, so the next `n` bytes need none, alignment padding aside | `AllocError`, arena unchanged. An edit, so it comes before the first owner |
| `arena.reset()` | Keep the largest chunk, release the others to `mem` | Cannot fail. Rejected while compiling if anything tied may be held |
| End of `arena` | Release every chunk | Cannot fail |
| End of an owner in an arena | Its elements' cleanup, and one call that usually does nothing | Cannot fail |

### Threads

- **A started thread** takes only captures that hold no loan ([ADR 0043](../../../decisions/0043-first-version-of-closures.md)). A tie is a loan, so a tied owner cannot leave its thread, and an untied one uses a provider that lives as long as the process and must accept any thread. A function cannot see what a caller's `take` owner is tied to, so to hand one on it says that it must be untied: `fn spawn(take job: Vec<u8> from static)`, with the word of [ADR 0038](../../../decisions/0038-static-origin-and-receiver-borrows.md). Heap-only code has to write this too. All of it is known while compiling.
- **Scoped threads** may borrow, so two of them could ask one arena at once. Each scoped provider remembers its thread and traps on a request from another. Reading a tied vector from any scoped thread stays fine. The check cost nothing measurable (`bound` [below](#measurements)). A provider that locks can lift it later.

### Slice 12, later, and cost

- **Slice 12:** exactly ADR 0034, with `Allocator` as a `Copy` pointer and `TestAllocator` made by the harness for the whole process. No new rule and no new diagnostic.
- **Later, in order:** the tie rule in the checker, then `Arena` and `BlockPool` written inside the library, then `of` with `unsafe`.
- **Checker:** the largest cost of the three designs. Owners become holders in the loan graph of [ADR 0020](../../../decisions/0020-loan-checking.md), which now holds only views. Structs with owners need it too, the code that [ADR 0022](../../../decisions/0022-view-cuts.md) deleted and [ADR 0045](../../../decisions/0045-returnable-view-structs.md) also asks for. A function with no `Allocator` value and no provider binding can skip the work.
- **Backend:** none beyond slice 12. Ties leave no trace in the program.
- **Value size:** 32 bytes for `Vec`.

### Programs that try to break B

| Program | Outcome |
|---|---|
| `return starts`, built on a local arena | NX0202 |
| `list.push(name)` in a loop, with `name` on an arena made in that loop and `list` outside | NX0202 at the end of the iteration |
| `arena.reset()` while a vector on it is held, even if it is never read again | NX0201: its cleanup still runs |
| A vector consumed on one branch only, then `arena.reset()` | NX0201. See below |
| `out = Vec.new_in(scratch)` with `edit out` | NX0205 in that function. Callers never pay for it |
| Hide the owner in a struct, an `Option`, a nested vector or through `replace` | Still tied: ties belong to the variable |
| `let h = v.allocator()`, then build from `h` | Tied as `v` is |
| `var v = Vec.new()` declared before the arena, then `v = Vec.new_in(arena.allocator())` | NX0202: `v` is cleaned up after the arena |
| Hand a `take` parameter to a new thread, and call that with an arena vector | NX0205 in the function until the parameter says `from static`. Then NX0202 at the call |
| Move the arena while a handle is still used | NX0203 |
| Copy a handle, reset, use the copy | NX0201. Call `arena.allocator()` again, which is free |

**The rule was modelled, and the model found a hole.** The first version followed the move checker, where a value moved on one branch counts as moved after it. Such a value may still be held, and then its cleanup touches the arena:

```text
if done {
    consume(v)            // v is moved here only
}
arena.reset()             // on the other path v still has its block
```

So ties must follow "may be held", the state that [ADR 0024](../../../decisions/0024-cleanup-plan.md) already computes for drop flags. With that fixed, the model ran 60,000 random programs of accepted functions with no use of a dead arena. As a control, each of eight parts of the rule was left out in turn, and each time some program used one: between 6 and 1,137 of 20,000. The low counts mean that the model exercises those parts only rarely. The [model](../../../../bench/buffer/allocator_rule_model.py) has handles, owners, scopes, branches, loops, resets and calls with `from`. It has no views, structs, closures, threads, errors, provider parameters or generics. It is evidence, not a proof.

**Safe programs that B rejects:**

- A struct that owns both an arena and vectors on it. This is a real loss for a parsed document or a syntax tree. Pass the arena in from outside, or keep the nodes in a `Vec` and refer to them by index.
- `list.clear()` followed by `arena.reset()`. The empty list still has its block. Write `list = Vec.new()`.
- A function that reads an arena-tied value and says `from` more broadly than it needs to.

How often real programs hit these is not known.

**Good:** one `Vec<u8>` for every provider, arenas with no count and no way to dangle, and the clause Nex already has. **Bad:** a real addition to the checker, a second use of `from` to learn, and self-contained arena structs are out.

## Design C: provider in the type

This is the question of `Vec<T, A>` with `A = Heap` as the default. `Vec<u8>` means `Vec<u8, Heap>`, so everyday code does not change.

### Signatures

```text
Heap                                             Copy, no bytes
ArenaRef                                         Copy. A view type: it borrows an Arena
AnyAllocator                                     Copy. A pointer, for providers that live as long as the process

Arena                                            not Copy, has cleanup
    static fn new() -> Arena
    static fn over(edit storage: ViewMut<u8>) -> Arena from storage
    fn allocator() -> ArenaRef from self
    edit fn reset()

Vec<T, A: Provider = Heap>
    static fn new() -> Vec<T>
    static fn new_in(mem: A) -> Vec<T, A>
    fn allocator() -> A
    ...                                          the rest as today

fn archive<A: Provider>(packet: View<u8>, mem: A) -> Vec<u8, A> throws(AllocError)
```

### Writing an allocator

`unsafe impl Provider for Counting`, as in B. The container needs a copyable reference to it, so each stateful provider also needs a reference type such as `CountingRef`, or a built-in `Ref<P>` that borrows like `ArenaRef`. The calls are direct and can be inlined.

### Lifetime rule

**A container whose provider is a view type is itself a view type.** `Vec<u8, ArenaRef>` shows in every signature that it borrows, and the rules for returned views apply: one origin is inferred, more need `from`, and escaping is NX0202.

The existing view rules then forbid more than they should. A view cannot be a `take` parameter or a field of a plain struct ([ADR 0022](../../../decisions/0022-view-cuts.md)), and a view-bearing type cannot be an element or a generic argument. So `Vec<Vec<u8, ArenaRef>, ArenaRef>` and a tree whose nodes own arena memory are rejected until those rules are widened for owners. Unlike a view, such a vector also runs cleanup, so its last use is the end of its scope. Rust gets both from lifetimes in types: a block stops being valid when a lifetime in the allocator's type ends ([read](https://doc.rust-lang.org/std/alloc/trait.Allocator.html)).

### Operations

As in B, with direct calls in place of a pointer to the provider. `Vec.new_in(arena.allocator())` copies one pointer, and `Vec.new()` stores none. `AnyAllocator` brings back the indirect call where one compiled function must serve several providers.

### Threads

The best of the three. `Send` follows from the type: `Heap` is, `ArenaRef` is not, and nothing is checked at run time.

### Slice 12, later, and cost

- **Slice 12:** `Vec<T>` on the heap only. `new_in`, default type parameters and functions over `A` need [specialization](../../../specs/2026-12-12-nex-master-plan.md#13-specialization-and-bounded-constant-evaluation), slice 13. Allocation failure would have to be injected under `Heap`, by the harness.
- **Decision:** replaces ADR 0034, and puts `A` back into the drafts for maps, sets, deques, pools and text.
- **Checker:** default type parameters, owners that borrow, and wider view rules. Less flow tracking than B, more type rules.
- **Backend:** one copy of each function for each provider it is used with. How much code that adds was not measured.
- **Value size:** 24 bytes on the heap, 32 on an arena.

### Programs that try to break it

| Program | Outcome |
|---|---|
| Return `Vec<usize, ArenaRef>` from its local arena | NX0202. `rustc` rejects the same program with E0515 (checked) |
| Reset while it is held | NX0201. `rustc`: E0502 (checked) |
| Push an arena `String` into a `Vec<String>` | NX0401: another type |
| Pass an arena vector to `fn f(edit v: Vec<u8>)` | NX0401. `f` has to become generic, and so do its callers |
| Erase an arena into `AnyAllocator` | Rejected: only process-lifetime providers convert |

**Good:** the fastest, the smallest on the heap, and lifetimes and threads show in the type. **Bad:** two worlds of functions. Every library function that takes a container chooses between heap only and `<A: Provider>`. C++ started with this model and later added `std::pmr`, one type with a stored pointer.

## Compared

| | Where the provider is | Dangling allocator | Allocation failure | Arena |
|---|---|---|---|---|
| **A** | In the value, counted | Cannot happen | `AllocError` | Freed with its last user |
| **B** | In the value | Compile error | `AllocError` | Freed at scope end |
| **C** | In the type | Compile error | `AllocError` | Freed at scope end |
| C++23 | In the type. `pmr` stores a raw pointer in the value | Not checked | Exception | `monotonic_buffer_resource` |
| Rust 1.100 | In the type, `Vec<T, A = Global>` | Compile error | Abort, or an error from `try_reserve` | Crates such as bumpalo |
| Zig 0.15.2 | Passed to each call. `ArrayList` stores none | Not checked | `error.OutOfMemory` | `ArenaAllocator` |
| Go | None: the runtime chooses | Not possible in normal code | Fatal | Experiment, on hold |
| Swift 6.2 | None in the standard containers | Not possible in safe code | Trap | None |
| Odin | In an implicit `context`. Dynamic arrays and maps store theirs | Not checked | Optional error result | `temp_allocator` |

Failure in Go, Swift and Odin, the absence of an allocator parameter in Swift, and the history of `pmr` are from memory.

- **C++.** [`polymorphic_allocator`](https://eel.is/c++draft/mem.res) keeps a pointer it does not own, and a copied container goes back to the default resource. B keeps the pointer, checks it, and makes `clone(mem)` name the destination.
- **Rust.** Custom allocators are [stable since 1.100](https://doc.rust-lang.org/releases.html), 12 November 2026: [`Allocator`](https://doc.rust-lang.org/std/alloc/trait.Allocator.html), `Vec::new_in` and `Box::new_in`. It is an `unsafe trait`, with failure as a result and `grow` that leaves the old block alone when it fails. Nex takes all three. The [allocators](allocator.md#rust) page still says this needs nightly.
- **Zig.** [`Allocator`](https://github.com/ziglang/zig/blob/0.15.2/lib/std/mem/Allocator.zig) is a pointer and a table of functions, as in A and B. The list that stores its allocator is [deprecated](https://github.com/ziglang/zig/blob/0.15.2/lib/std/array_list.zig) for one that takes it on every call. That saves a word and works because Zig code calls `deinit` itself. Nex cleans up on its own, so the owner has to know its provider.
- **Go.** Arenas are [on hold](https://github.com/golang/go/issues/51317) over API concerns: in the discussion, that they spread through every package that allocates. That applies to every explicit allocator, and most to C. The follow-up, [memory regions](https://go.googlesource.com/proposal/+/HEAD/design/70257-memory-regions.md), rescues escaping memory at run time, as A does, and pays with a write barrier.
- **Swift.** [Nonescapable types](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0446-non-escapable.md) put "cannot outlive" in the type, as C does. Returning one needs a [lifetime annotation](https://forums.swift.org/t/pitch-3-compile-time-lifetime-dependency-annotations/84968), which is still a pitch and looks much like `from`.
- **Odin.** An [implicit allocator](https://odin-lang.org/docs/overview/#allocators) reaches code that was never written for it. It also hides which allocator a call uses, and Nex wants that visible.

## Measurements

Sources are in [bench/buffer](../../../../bench/buffer): `allocator_bench.cpp`, `allocator_run.ps1`, and the raw rows in `allocator.csv`. They replace an older `allocator_bench.cpp` that had no written results. **No Nex compiler takes part**, and nothing here is a claim about Nex. The strategies and owners are C++ stand-ins.

Medians of 12 launches in clock cycles for each unit, lower is better. A cycle was about 0.48 ns.

| Pattern, unit | Way | Heap | Arena | Block pool |
|---|---|---:|---:|---:|
| Build, walk and free a tree of 4,095 nodes, per node | static (C) | 256 | 75.3 | 77.2 |
| | **handle (B)** | 294 | 82.2 | 84.6 |
| | handle with thread check (B) | | 83.5 | |
| | counted (A) | | 87.8 | |
| | counted, atomic (A) | 309 | 90.7 | 94.0 |
| | handle, nodes never freed one by one | | 47.0 | |
| Replace one of 1,024 live blocks of 16 to 512 bytes, per block | static (C) | 177 | | 15.2 |
| | **handle (B)** | 183 | | 22.4 |
| | counted, atomic (A) | 183 | | 22.3 |
| Make and end an empty vector, per vector | static (C) | 16.4 | 13.7 | 13.8 |
| | **handle (B)** | 13.7 | 13.7 | 13.7 |
| | counted (A) | | 21.4 | |
| | counted, atomic (A) | 17.0 | 46.7 | 46.7 |
| Grow two vectors in turn to 4,096 `u32`, per push | static (C) | 1.96 | 1.79 | 1.50 |
| | **handle (B)** | 2.46 | 1.79 | 2.01 |
| | counted, atomic (A) | 2.51 | 1.80 | 2.00 |

For the heap, "counted" only tests that the provider is not counted. A heap `Vec` is 24 bytes in the static way and 32 in the others. A heap `Unique` is 8 and 16.

**What holds,** in all 12 launches unless stated:

- **The strategy matters far more than the way to reach it.** Against the heap, both with a handle, the arena was 3.6 times faster on the tree and the block pool 8.2 times faster on replacement. All three designs get this.
- **The indirect call costs little where memory is used.** Against C's static calls: 9% on the arena tree and 4% on heap replacement. It costs most where the provider does almost nothing: 7 cycles, or 47%, on replacement in the pool. On the heap tree it was 15% in 11 of 12 launches, and the larger `Unique` is a likely part of that.
- **Counting costs owners, not bytes.** On the tree, the atomic count was 11% over the plain handle. An empty vector went from 14 to 47 cycles. (The 24-byte heap vector took longer to make than the 32-byte one, 16.4 against 13.7. That was not investigated.)
- **The thread check of B is almost free:** 0 to 2%.
- **Freeing one by one is almost half of the arena tree:** 82 cycles against 47 without it. An optimizer could skip it where cleanup only releases memory to an arena that is about to end. That is later work, for any design.
- **An arena wastes what it cannot extend.** Two vectors growing in turn used 2.0 bytes for each live byte, one alone 1.0, and 64 small vectors 1.33. These are exact counts. The pool used 1.34 for the small vectors, and 1.60 on the tree, where 40-byte nodes take 64-byte blocks.

**What does not hold.** A fifth pattern, 64 small vectors that live and die together, ranged up to 2.3 times between launches. The heap was slower than the arena in every launch, by 2.6 to 4.7 times, and no difference between the designs can be read from it. In a sixth, one vector growing alone, two ways with **identical machine code** in the push loop differed by one cycle a push (1.15 and 2.12). That is code placement, and it means that a difference of one cycle in the growth rows says nothing. All rows are in the file.

**Conditions.** 30 December 2026: AMD Ryzen 5 5500U, Windows x64, Clang 23.1.7, `-std=c++23 -O3 -march=x86-64-v3 -DNDEBUG`, one compile job, pinned to one logical CPU at high priority, order rotated each launch. **The machine was not idle:** two other sessions were compiling, and the total load before each launch was 29 to 46% (`allocator_load.csv`). The clock moved by a factor of two within a run, so times are divided by the length of a cycle, measured beside each sample. Apart from the 64-vector pattern, 40 of the other 54 rows then stayed within 10% across launches. The worst, block replacement in the static pool, spread by 69%. A first full run at 30 to 67% load gave the same order for every conclusion here and was not kept.

One thing was fixed on the way. The provider calls are `noexcept`, because C++ otherwise keeps a vector's fields in memory for unwinding, and Nex never unwinds. The lowering has to give LLVM the same promise.

**Not measured:** Nex itself, several threads, code size of C, another heap, maps and sets, and real programs.

## Side by side

| | A: counted | **B: tied** | C: in the type |
|---|---|---|---|
| Accepted decisions | Amends `Copy` in ADR 0034 | **Keeps ADR 0034** | Replaces ADR 0034 |
| `Vec<u8>` is one type | Yes | **Yes** | No |
| Dangling allocator | Cannot happen, by keeping memory | **Compile error** | Compile error |
| When arena memory is freed | When the last user ends | **At the end of the scope** | At the end of the scope |
| New to learn for heap-only code | Nothing | **`from static` to hand a parameter to a thread** | Nothing until a library is generic |
| New to learn for arena code | `reset` can refuse | **`from` on owners** | `<A: Provider>`, `ArenaRef`, `from` |
| Arena values inside arena values | Yes | **Yes** | Not until view rules widen |
| Struct with its own arena and vectors | Yes | **No** | No |
| Wrong thread | Lock, or trap | **Compile error, or trap in scoped threads** | Compile error |
| Cost of an arena owner, atomic where needed | +11% on the tree, 47 cycles when empty | **Baseline** | 9% faster on the tree |
| `Vec` header, heap | 32 bytes | **32 bytes** | 24 bytes |
| Slice 12 | ADR 0034, not `Copy` | **ADR 0034 as it is** | Heap only. Rest waits for slice 13 |
| Compiler work | Least | **Most in the checker** | Type system, generics, code size |

### Recommendation

**Choose B, and build it in stages.**

- It keeps the accepted decision, and slice 12 is the same work with or without it. If the tie rule fails when it is built, arenas wait and nothing already written breaks. A and C must both be chosen before slice 12.
- It answers "who owns the data" while compiling. A gives the answer at run time.
- It uses the clause Nex already has for the same question about views.
- The speed that it gives up to C is small next to what the strategy brings, in these stand-ins.

**What would change this:** real programs that keep needing a struct with its own arena, which only A allows; many `Allocator` signatures that need `from` on `edit` parameters; or generated Nex where indirect calls cost much more than here. C is the better choice if fast custom pools matter more than one `Vec` type. A is a fair fallback if the checker work proves too large: its counted provider could be added beside B's for the cases that B rejects.

## Left out

- **Arena values without an owner,** such as `arena.copy(bytes)?` returning a `View<u8> from self`. Useful for decoders, and it needs only [ADR 0038](../../../decisions/0038-static-origin-and-receiver-borrows.md). Add it with `Arena` if a program asks.
- **An implicit or replaceable global allocator.** It hides where memory comes from.
- **Shrinking and zeroed requests** in `Provider`. No container shrinks yet.
- **Reporting the real block size.** It brought [nothing](../collections/vec.md#further-speed) with the Microsoft heap.
- **Locking providers and per-thread pools.** They wait for threads.
- **A `Vec` without its own provider,** as in Zig. Automatic cleanup needs it.
- **The layout of the handle.** It stays private, and [the choice of a plain pointer](allocator.md#choice) stands. A packed 8-bit id allows 256 live providers in the whole process, and one arena for each request can pass that.

## Delivery

### Acceptance tests

For B. The rows marked * apply to every design.

| Case | Required observation |
|---|---|
| Every container call* | The exact requests, sizes and alignments of the [table above](#container-calls), counted by `TestAllocator`. Zero for the calls that say none |
| Failure at each request in turn* | `AllocError`, container unchanged, no leak, one cleanup for each owner |
| Mixed providers* | A child from A moved into a parent on B, grown and dropped. Each block goes back to its own provider with its last requested size |
| `grow` contract* | In place, moved and refused, for alignments up to 4,096. Live bytes kept |
| Oversize* | Above `max_bytes`: `AllocError` and no provider call |
| Arena | Growth of the newest block in place, a block larger than a chunk, `reset` that keeps one chunk, `over` at exactly full and one byte past it with no heap request |
| Resources in an arena | Files in an arena vector close once, last to first, before the chunks are released |
| Every row of [programs that try to break B](#programs-that-try-to-break-b) | Its code, at its line. Beside each, a corrected program that is accepted |
| Rule 4 | A body change alone never changes a caller's diagnostics. The clause is in `--emit=interface` and checked across modules |
| Heap-only programs | The whole corpus as it was: same result, no new diagnostic |
| Random programs | The model's generator, writing Nex: every accepted program runs in the interpreter with an arena that reports any use after its end |
| Wrong thread | A request from a second host thread traps. A read does not |
| Generated code | A reserved loop makes no provider load, as [Vec](../collections/vec.md#acceptance-tests) asks. The arena tree is timed again with real Nex before any performance claim |
| Check time | `nex check` on a large heap-only file, before and after the tie rule |

### Order

1. **Slice 12:** ADR 0034 as accepted. `Allocator`, the heap, and test providers from the harness.
2. **A decision record** for the chosen design. For B it amends [ADR 0006](../../../decisions/0006-origin-clause.md) (`from` on a result that holds an owner, and on an `edit` parameter) and [ADR 0019](../../../decisions/0019-loan-rulings.md) to [0023](../../../decisions/0023-call-loans.md) where they speak of views only.
3. **The tie rule,** with `TestAllocator` as its first scoped provider, since tests can use it at once.
4. **`Arena`** on the heap and over caller storage, then `BlockPool`, each when a program shows the need.
5. **`Provider` and `Allocator.of`,** last.

### Prerequisites

| For | Needs |
|---|---|
| Step 1 | The `Buffer` to `Vec` rename, and generic built-in statics ([Vec](../collections/vec.md#prerequisites)) |
| Step 3 | Slice 12, call-site `edit` and field moves (rulings 1 and 13), struct holders in the loan graph, "may be held" from the cleanup plan. Several names in one `from` also need [ADR 0046](../../../decisions/0046-several-origins-in-from.md), which is accepted and not built |
| Step 5 | `unsafe`, `PtrMut<T>` and an unsafe interface, which is not decided anywhere |
| Scoped threads | Closures and the [thread design](../system/threads.md) |

### Open for the owner

1. A, B or C. **Recommended: B.**
2. For B: `from` on an `edit` parameter as proposed, or forbid that flow and make such functions build with the target's own provider, `names.allocator()`. The second needs no new syntax. **Recommended: start with the second** if step 3 has to be smaller.
3. `BlockPool` as a name, next to `Pool<T>`.
