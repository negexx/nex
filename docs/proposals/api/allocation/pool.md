# Pool

**Status:** proposed, not implemented · **Rating:** not rated ([#29, generational handles](../../../language/feature-review.md#29-generational-handles-p2), is P2). It is not approved until speed and memory have been measured and optimized; stand-ins have been [measured](#benchmarks), with one loss still to explain. Nothing here binds the project unless an accepted decision record says so.

## What it is

`Pool<T>` keeps values in slots that never change number, each with a generation. `insert` returns an 8-byte `Id<T>`. A stale ID never reaches a newer entry of the same pool. It follows [Vec](../collections/vec.md) and [maps](../collections/map.md).

A pool is needed when objects are removed while others still refer to them: connections, entities, graphs. Where nothing is removed, a `Vec` and an index are enough.

## Nex

```nex
struct Node { value: u64 }

fn demo() -> u64 throws(AllocError) {
    var pool: Pool<Node> = Pool.new()
    let id = pool.insert(Node { value: 7 })?
    pool.remove(id)
    return match pool.find(id) {
        .some(node) => node.value,
        .none       => 0,
    }
}
```

## Rust

```rust
// Third-party crate: slotmap
use slotmap::{DefaultKey, SlotMap};

struct Node { value: u64 }

fn demo() -> u64 {
    let mut pool: SlotMap<DefaultKey, Node> = SlotMap::new();
    let id = pool.insert(Node { value: 7 });
    pool.remove(id);
    pool.get(id).map_or(0, |node| node.value)
}
```

## C++23

```cpp
// The standard library has no generational pool: this keeps the generation by hand.
#include <cstdint>
#include <vector>

struct Slot { std::uint32_t generation = 0; std::uint64_t value = 0; };
struct Id { std::uint32_t slot, generation; };

std::uint64_t demo() {
    std::vector<Slot> pool{{1, 7}};
    const Id id{0, 1};
    ++pool[id.slot].generation;  // remove
    const Slot& s = pool[id.slot];
    return s.generation == id.generation ? s.value : 0;
}
```

## Design

### API

```text
Id<T>                                          Copy for every T, 8 bytes, has == and is a Key
    slot: usize                                read-only, for side arrays

Pool<T>                                      not Copy, has cleanup
    static fn new() -> Pool<T>                 never allocates. Hosted only
    static fn new_in(mem: Allocator) -> Pool<T>  never allocates
    fn allocator() -> Allocator                  the one it uses

    len: usize                                 live entries, read-only
    capacity: usize                            read-only
    slots: usize                               slots ever used, holes included
    p[id],  p[id] = x                          a place. Traps when id is stale
    fn get(id: Id<T>) -> Option<T>             T is Copy
    fn contains(id: Id<T>) -> bool
    find(id: Id<T>)                            borrows one entry in a match or match edit, or .none
    for id in p.ids                            every live ID, without borrowing the pool
    fn id_at(slot: usize) -> Option<Id<T>>     .none for a hole

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn insert(take value: T) throws(AllocError) -> Id<T>
    edit fn insert_reserved(take value: T) -> Id<T>
    edit fn remove(id: Id<T>) -> Option<T>
    edit fn clear()
```

| Not included | Write |
|---|---|
| `get_mut` | `match edit p.find(id)`, or `let edit x = p[id]` when the ID is known to be live |
| Replace | `replace(p[id], v)`; the ID stays valid |
| `retain` | `for id in p.ids` with `remove` |
| Shrinking | Never: old generations would be lost |

### IDs

- Typed by element: an `Id<Conn>` cannot index a `Pool<File>`.
- A 32-bit slot and a 32-bit generation, odd when live. Never zero, so `Option<Id<T>>` can also be 8 bytes.
- No wraparound: a slot is retired after 2^31 lives.
- An ID from another pool of the same type is not detected. It is memory-safe but may trap or name a wrong entry.
- An `Id<T>` stores no `T`, so a type can hold IDs of itself.

### Two entries at once

Most linking needs only consecutive statements:

```text
p[a].next = .some(b)
p[b].prev = .some(a)
```

For a function that edits two entries, a **proposed language rule**, checked entirely at compile time:

> Arguments of one call that are elements of the same owner, or places inside them, may be lent together if the compiler can see that they are different elements.

```text
transfer(edit p[a], edit p[b], 10)        // error: a and b might be equal. Add `if a == b { return }`

if a == b { return }
transfer(edit p[a], edit p[b], 10)        // accepted

transfer(edit arr[0], edit arr[1], 10)    // accepted: different constants
```

The compiler knows two indexes or IDs differ only when they are different constants, or a `!=` (or an early exit on `==`) holds on every path and neither variable changed since. It does no arithmetic, so what is accepted stays predictable. Two different IDs that are both live always name different slots; a stale one traps as any `p[id]` does.

The rule should cover arrays, `Vec` and `ViewMut` elements too. It changes the argument table in the reference, so it needs a decision. Nex cannot return two borrowed results and has no closures, which rules out the other shapes.

### Borrowing

```text
p[a].total += p[b].total        // accepted: a Copy value is read out
let body: View<u8> = p[a].body
p.remove(b)                     // rejected: the owner is the whole pool
inspect(body)
let n = p[a]                    // for non-Copy T: borrows the entry. The pool cannot change while n is in use
let edit m = p[b]               // the same, for changes
```

### Naming one entry

```text
match edit conns.find(id) {
    .none => return,              // a stale ID must be handled
    .some(conn) => {
        conn.idle = 0
        conn.bytes += n
    }
}
```

`match conns.find(id)` lends the entry to read; `match edit` lends it for changes, as for any `match` ([decision 12](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). The pool is borrowed until the last use of `conn`, as for a view. One check replaces one per `p[id]`, and the code must say what a stale ID does instead of trapping.

`let conn = p[id]` and `let edit conn = p[id]` also borrow one entry ([decision 21](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)), and trap when the ID is stale. Neither is implemented yet ([ADR 0021](../../../decisions/0021-feature-audit-rulings.md), accepted). `find` remains a **language addition**: it is a call that lends one entry only inside a `match`, and an `Option` cannot hold a borrow. It should also serve `Map` and `Vec`.

### Iteration

```text
for id, node in p { ... }          // live entries, read
for id, node in edit p { ... }     // node writable; p cannot be used inside

for id in p.ids {                  // borrows nothing: the pool may be edited
    if p[id].done { p.remove(id) }
}
```

`for id in p.ids` walks the slots and hands out each live ID. Removing is safe because entries never change slot. An entry inserted during the loop may or may not be visited, and no ID is visited twice.

### Layout and growth

A slot is the value (at least 4 bytes) and a 4-byte generation, rounded to alignment. Freed slots are reused, last first. Growth factor 2; entries may move in memory while IDs stay valid. No API exposes the arrangement.

Stable slots rather than dense storage: following IDs is the reason to use a pool. Where iteration dominates and nothing refers to entries, use `Vec`.

## Compared

From memory except `slotmap`'s API.

| | Handle | Stale handle | Two entries mutably |
|---|---|---|---|
| Nex proposal | 8 bytes, typed | Trap or `.none` | One checked call |
| Rust `slotmap` | 8 bytes, typed by key | Panic or `None` | `get_disjoint_mut` |
| Rust `slab` | `usize` | May name a new entry | `get2_mut` |
| C++26 `std::hive` | Pointer or iterator | Undefined behavior | Unchecked |

## Measurements

### Benchmarks

Source is in [bench/pool](../../../../bench/pool). The raw rows are not committed; the programs write them again. **No Nex compiler takes part:** every variant is a Rust stand-in, and `slotmap_like` and `slab_like` are imitations written from the designs, not the crates. Medians of three launches, one pinned logical CPU of an AMD Ryzen 5 5600 on Windows, a machine in normal use. The decision rules are at the top of `pool_bench.rs` and were written before timing; their output is in `decisions.txt`.

Nanoseconds per live entry or per operation, 1,024 slots, 16-byte values:

| Case | This design | `slotmap_like` | Dense | One box each | `HashMap`, fast hash |
|---|---:|---:|---:|---:|---:|
| Get at random | 0.45 | 0.43 | 0.55 | 0.33 | 1.75 |
| Follow a chain of IDs | 1.47 | 1.41 | 2.27 | 1.47 | 7.27 |
| Iterate, no holes | 0.33 | 0.34 | 0.17 | 0.44 | 0.70 |
| Iterate, half removed | 4.30 | 4.51 | 0.18 | 0.60 | 1.10 |
| Remove and insert (4-byte values) | 2.04 | 1.86 | 3.64 | 29.18 | 6.88 |
| Fill | 1.97 | 3.14 | 4.20 | 21.43 | 17.35 |

**Against `slotmap_like`,** as the geometric mean of this design's time over its time, over all sizes (rows whose launches differed by more than 30% are left out):

| Case | Ratio | Rows used, noisy | |
|---|---:|---:|---|
| Get | 1.02 | 13, 3 | Even |
| Follow a chain | 1.03 | 9, 3 | Even |
| Iterate | 1.02 | 44, 4 | Even |
| Remove and insert | 1.09 | 14, 2 | **Loss: about 9% slower** |
| Fill | 0.58 | 9, 5 | Faster, but too noisy to count |

The rules say a loss against the baseline blocks approval until it is explained or fixed. The 9% on removal and insertion is neither yet.

- **The layout stays "generation beside the value":** one block, per-slot test, last freed first, 8-byte IDs. No alternative passed the rules (generations apart or in groups, a bitmap or SIMD over holes, chunks that never move, lowest slot first, 4-byte IDs), mostly because too many rows were noisy. That is not proof that none is better.
- **Some would gain at a price.** A bitmap iterates in about a third of the time but lost 15% on removal and insertion. Lowest-slot reuse made that 3.8 times slower.
- **Borrowing one entry once pays.** One checked lookup took 0.68 times as long as looking up twice where the compiler cannot merge them, and 1.4 times as long as no check.
- **Where iteration dominates,** dense storage is about 7 times faster on average, and 1.5 times slower to follow IDs on average (`decisions.txt`, Q6).
- **Memory** equals `slotmap_like` in live bytes. With no holes, a 16-byte value costs 27 to 38 bytes per entry as capacity is used fully or barely, and 41 to 58 at the peak of growth. For `u64`, generations apart would take 16 bytes per entry on average instead of 22.
- **Slowest insert** at 2 million slots was 3.8 ms, against 8.0 ms for `slotmap_like`.
- **Not measured:** elements that need cleanup, hole patterns other than random, raw pointers, and a second machine.

### The churn gap, investigated

Rust stand-ins only (rustc 1.100.1, one CPU). The cause was in the stand-in's code generation, not in the layout: the insert loop reloaded the free-list head from the pool on every insert, because the cold growth path never assigned it. Setting the head to "none" on that path, which changes no behaviour, gave these medians of 3 launches for one remove and insert, in ns. Sources are in [bench/pool/churn](../../../../bench/pool/churn).

| Value bytes, entries, % holes | As before | Fixed | `slotmap` imitation |
|---|---:|---:|---:|
| 4, 8, 50 | 3.39 | 2.83 | 2.48 |
| 64, 8, 50 | 4.97 | 3.10 | 3.64 |
| 4, 1,024, 0 | 2.07 | 1.99 | 1.87 |
| 4, 32,768, 0 | 2.22 | 2.21 | 2.10 |

With the fix no cell counts as a loss under the churn rule. The remaining 5 to 14% at 4 bytes matches the cost of retiring generations, which the imitation does not do; that is an inference from a variant that adds retirement to it. The full suite and the decision program were not run again, so the tables above are from before the fix. A real Nex `Pool` should make the free head known on the growth path and check the emitted code.

## Open

### Prerequisites

Loans; default type parameters; built-in `Id<T>`; indexing by it; two-name `for` and `for id in p.ids`; the two-element rule; `edit` at the call site; borrowing one entry by `let` and in a `match`; owning a matched temporary, to keep a removed value.

### Open decisions

1. The two-element rule, checked at compile time. Recommended, and the most important, since it changes the language.
2. `p[id]` traps when stale. Recommended.
3. Leave other pools' IDs undetected. Recommended.
4. Stable slots. Recommended until measured.
5. The name `Pool`.
