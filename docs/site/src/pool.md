---
title: Pool<T> and Id<T>
module: Allocation
status: proposed
summary: Values in stable slots, named by 8-byte IDs that cannot reach a newer entry.
order: 30
---
`Pool<T>` keeps values in slots that never change number. Each slot has a generation. `insert` returns an `Id<T>`, and a stale ID never reaches a newer entry of the same pool.

Use a pool when objects are removed while others still refer to them: connections, entities, graphs. Where nothing is removed, a [Vec](vec.html) and an index are enough. Where iteration dominates and nothing refers to entries, use `Vec` too.

Nothing is implemented. `nex check` rejects `Pool` with NX0301. The design is not approved until speed and memory have been measured and optimized. `Pool<T>` is not `Copy` and has cleanup.

## Guarantees

- An entry keeps its slot for its whole life. Entries may move in memory while IDs stay valid.
- A stale ID never reaches a newer entry of the same pool.
- An ID from another pool of the same type is not detected. It is memory-safe but may trap or name a wrong entry.
- A slot is retired after 2^31 lives, so a generation never wraps around.
- The pool never shrinks, because old generations would be lost.
- A new or empty pool never allocates.

## IDs

An `Id<T>` is typed by its element: an `Id<Conn>` cannot index a `Pool<File>`. It is a 32-bit slot and a 32-bit generation, odd when live. It is never zero, so `Option<Id<T>>` can also be 8 bytes. It stores no `T`, so a type can hold IDs of itself.

## Borrowing

The owner of a borrowed entry is the whole pool.

| Written | What it lends | Effect on the pool |
|---|---|---|
| `p[a].total += p[b].total` | Nothing, a `Copy` value is read out | Accepted |
| `let body: View<u8> = p[a].body` | A view into an entry | `p.remove(b)` is rejected while `body` is live |
| `let n = p[a]` for a non-`Copy` `T` | The entry | The pool cannot change while `n` is in use |
| `let edit m = p[b]` | The entry, for changes | The same |
| `match p.find(id)` | One entry, to read | Borrowed until the last use of the bound name |
| `match edit p.find(id)` | One entry, for changes | The same |

Borrowing by `let` is decided by ADR 0021 and not implemented. `find` is a language addition that is not yet decided.

## Two entries at once

Most linking needs only consecutive statements:

```nex
# struct Node { next: Option<Id<Node>>, prev: Option<Id<Node>> }
# fn link(edit p: Pool<Node>, a: Id<Node>, b: Id<Node>) {
p[a].next = .some(b)
p[b].prev = .some(a)
# }
```

For a function that edits two entries, the design proposes a language rule: arguments of one call that are elements of the same owner may be lent together if the compiler can see that they are different. They are known to differ only when they are different constants, or a `!=` (or an early exit on `==`) holds on every path and neither variable changed since. It does no arithmetic. The rule would cover arrays, `Vec` and `ViewMut` elements too. It changes the argument rules in the reference and needs a decision.

```nex
# struct Account { total: u64 }
# fn transfer(edit from: Account, edit to: Account, amount: u64) { }
# fn pay(edit p: Pool<Account>, a: Id<Account>, b: Id<Account>) {
if a == b {
    return
}
transfer(edit p[a], edit p[b], 10)
# }
```

## Layout and growth

A slot is the value (at least 4 bytes) and a 4-byte generation, rounded to alignment. Freed slots are reused, the last freed first. The growth factor is 2. No API exposes the arrangement.

The design's stand-in benchmarks are Rust, not Nex. With the known gap in the churn case fixed, no cell counted as a loss against a `slotmap` imitation. No measurement of generated Nex exists.

## Open questions

The two-element rule, `p[id]` trapping when stale, leaving other pools' IDs undetected, stable slots and the name `Pool` are recommended but open. Prerequisites include loans, default type parameters, a built-in `Id<T>`, indexing by it, the two-name `for`, `edit` at the call site and owning a matched temporary.

## slot {status=proposed group="Id"}
```sig
slot: usize
```
The slot number of an ID, for side arrays.

It is a read-only member of `Id<T>`. A slot is stable for the life of an entry, so an array indexed by it can hold extra data per entry. A later entry in the same slot has a different ID.

### Returns
The slot as a `usize`.

### Cost
Not specified. It reads part of the 8-byte ID.

### Example
```nex
fn mark(edit seen: ViewMut<bool>, id: Id<Node>) {
    seen[id.slot] = true
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `slotmap` has a `SecondaryMap` instead | A hand-written `id.slot` field | C++ has no standard generational ID. |

## == {status=proposed group="Id"}
```sig
a == b
```
Compares two IDs of the same element type.

`Id<T>` is `Copy` for every `T`, has `==` and is a `Key`, so it can be a map key. Two different IDs that are both live always name different slots.

### Parameters
- `a`, `b`: two `Id<T>`.

### Returns
`true` when the IDs are the same.

### Cost
Not specified.

### Example
```nex
fn same(a: Id<Node>, b: Id<Node>) -> bool {
    return a == b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `key_a == key_b` | A defaulted `operator==` on an ID struct | Nex has it built in. |

## new {status=proposed group="Construction"}
```sig
static fn new() -> Pool<T>
```
Creates an empty pool without allocating.

It is for hosted programs and uses the heap provider.

### Returns
An empty pool.

### Cost
No allocation. It cannot fail.

### Example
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

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `SlotMap::new()` (`slotmap` crate) | None in C++23 | C++26 `std::hive` hands out pointers, not typed IDs. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> Pool<T>
```
Creates an empty pool that takes its storage from `mem`, without allocating.

The pool stores the handle and uses it to grow and to release.

### Parameters
- `mem`: the [allocator](allocator.html).

### Returns
An empty pool.

### Cost
No allocation. It cannot fail.

### Example
```nex
fn table(mem: Allocator) -> Pool<u64> {
    return Pool.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| No allocator parameter in `slotmap` as far as the design states | None | Nex stores the provider in the value. |

## allocator {status=decided group="Reading"}
```sig
fn allocator() -> Allocator
```
Returns the provider the pool uses.

ADR 0034 accepts this member for every growable container.

### Returns
The stored handle.

### Cost
A read. The handle holds no view, so it leaves no loan.

### Example
```nex
fn sibling(p: Pool<u64>) -> Pool<u64> {
    return Pool.new_in(p.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| No equivalent in `slotmap` as far as the design states | None | Built into every Nex container. |

## len {status=proposed group="Reading"}
```sig
len: usize
```
The number of live entries.

It is read-only. Holes left by removal are not counted.

### Returns
The live count.

### Cost
Not specified.

### Example
```nex
fn busy(p: Pool<u64>) -> bool {
    return p.len > 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.len()` | None | Same meaning as `slotmap`. |

## capacity {status=proposed group="Reading"}
```sig
capacity: usize
```
The capacity of the pool, read-only.

The design names it without saying whether it counts slots or free room. Call `reserve` before `insert_reserved` to guarantee room.

### Returns
A `usize`.

### Cost
Not specified.

### Example
```nex
fn size(p: Pool<u64>) -> usize {
    return p.capacity
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.capacity()` | None | The exact meaning in Nex is open. |

## slots {status=proposed group="Reading"}
```sig
slots: usize
```
The number of slots ever used, holes included.

It bounds the `slot` of any ID the pool has produced, and the range for `id_at`.

### Returns
The slot count.

### Cost
Not specified.

### Example
```nex
fn live_slots(p: Pool<u64>) -> usize {
    var n: usize = 0
    for s in 0..p.slots {
        match p.id_at(s) {
            .some(_) => n += 1,
            .none => {},
        }
    }
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Not exposed by `slotmap` | None | Useful for sizing side arrays. |

## p[id] {status=proposed group="Access"}
```sig
p[id]
```
Names the entry of a live ID, and traps when the ID is stale.

It is a place: it can be read, edited or borrowed. A `Copy` value is read out. Borrowing a non-`Copy` entry borrows the whole pool.

### Parameters
- `id`: an `Id<T>` from this pool.

### Returns
The entry as a place.

### Traps
Traps when `id` is stale. An ID from another pool may trap or name a wrong entry.

### Cost
A generation check per use. Two uses are two checks unless the compiler merges them. `find` checks once.

### Example
```nex
fn add(edit p: Pool<Account>, id: Id<Account>, n: u64) {
    p[id].total += n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map[key]` | None | Rust panics on a stale key. |

## p[id] = x {status=proposed group="Access"}
```sig
p[id] = x
```
Replaces the value of a live entry.

The ID stays valid. To get the old value, use `replace(p[id], x)`.

### Parameters
- `id`: a live ID.
- `x`: the new value.

### Traps
Traps when `id` is stale.

### Cost
No growth, so no allocation by the pool. It is an edit use of the pool.

### Example
```nex
fn reset(edit p: Pool<u64>, id: Id<u64>) {
    p[id] = 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map[key] = x` | None | Nex traps on a stale ID. |

## get {status=proposed group="Access"}
```sig
fn get(id: Id<T>) -> Option<T>
```
Copies the entry of `id`, or returns `.none` when the ID is stale.

`T` must be `Copy`.

### Parameters
- `id`: an ID.

### Returns
`.some(value)` for a live ID, `.none` for a stale one.

### Cost
One check and one copy, and no loan is held.

### Example
```nex
fn value_or_zero(p: Pool<u64>, id: Id<u64>) -> u64 {
    return match p.get(id) {
        .some(v) => v,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.get(key).copied()` | None | Same shape. |

## contains {status=proposed group="Access"}
```sig
fn contains(id: Id<T>) -> bool
```
Says whether `id` names a live entry.

It works for any `T`.

### Parameters
- `id`: an ID.

### Returns
`true` for a live entry.

### Cost
Not specified.

### Example
```nex
fn alive(p: Pool<u64>, id: Id<u64>) -> bool {
    return p.contains(id)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.contains_key(key)` | None | Same meaning. |

## find {status=proposed group="Access"}
```sig
find(id: Id<T>)
```
Borrows one entry inside a `match`, or gives `.none` for a stale ID.

It is a call that lends one entry only as a `match` scrutinee, because an `Option` cannot hold a borrow. `match` lends to read and `match edit` lends for changes. The pool stays borrowed until the last use of the bound name. It needs a language addition that is not yet decided, and it should also serve `Map` and `Vec`.

One check replaces one per `p[id]`, and the code must say what a stale ID does instead of trapping.

### Parameters
- `id`: an ID.

### Returns
`.some(entry)` or `.none`, only within a `match`.

### Cost
One generation check. The stand-in benchmark found one checked lookup took 0.68 times as long as two where they could not be merged.

### Example
```nex
fn touch(edit conns: Pool<Conn>, id: Id<Conn>, n: u64) {
    match edit conns.find(id) {
        .none => return,
        .some(conn) => {
            conn.idle = 0
            conn.bytes += n
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `if let Some(c) = map.get_mut(key)` | None | Rust can return the borrow as a value. |

## for id, node in p {status=proposed group="Iteration"}
```sig
for id, node in p
```
Visits the live entries to read.

The loop borrows the pool.

### Returns
Each live ID with its entry.

### Cost
The stand-in benchmark found iteration over a half-removed pool far slower than over dense storage, because every slot is tested.

### Example
```nex
fn total(p: Pool<Account>) -> u64 {
    var sum: u64 = 0
    for id, node in p {
        sum += node.total
    }
    return sum
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (k, v) in &map` | None | Visit order is not specified in either. |

## for id, node in edit p {status=proposed group="Iteration"}
```sig
for id, node in edit p
```
Visits the live entries with write access to each.

`node` is writable, and `p` cannot be used inside the loop.

### Cost
As for reading iteration.

### Example
```nex
fn clear_totals(edit p: Pool<Account>) {
    for id, node in edit p {
        node.total = 0
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (k, v) in &mut map` | None | Same restriction on the container. |

## ids {status=proposed group="Iteration"}
```sig
for id in p.ids
```
Visits every live ID without borrowing the pool, so the loop may edit it.

It walks the slots and hands out each live ID. Removing is safe because entries never change slot. An entry inserted during the loop may or may not be visited, and no ID is visited twice.

### Returns
Each ID in turn.

### Cost
It tests every slot. It takes no loan.

### Example
```nex
fn sweep(edit p: Pool<Job>) {
    for id in p.ids {
        if p[id].done {
            p.remove(id)
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.retain(\|_, v\| !v.done)` | None | Nex has no `retain`. |

## id_at {status=proposed group="Iteration"}
```sig
fn id_at(slot: usize) -> Option<Id<T>>
```
Returns the ID of the entry in a slot, or `.none` for a hole.

### Parameters
- `slot`: a slot number.

### Returns
`.some(id)` when the slot holds a live entry, else `.none`. The design does not say what a slot at or past `slots` gives.

### Cost
Not specified.

### Example
```nex
fn first(p: Pool<u64>) -> Option<Id<u64>> {
    return p.id_at(0)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Not exposed by `slotmap` | None | Lets code address entries by position. |

## reserve {status=proposed group="Capacity"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Makes room for `additional` more entries.

It is the step before `insert_reserved`. The design does not say whether holes count towards the room.

### Parameters
- `additional`: further entries that must fit.

### Errors
`AllocError`. The design states no further guarantee for this call.

### Cost
It may allocate and move entries in memory. IDs stay valid. An edit use.

### Example
```nex
fn prepare(edit p: Pool<u64>) throws(AllocError) {
    p.reserve(8)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.reserve(n)` | None | `slotmap` `reserve` aborts on failure. |

## insert {status=proposed group="Adding"}
```sig
edit fn insert(take value: T) throws(AllocError) -> Id<T>
```
Adds a value and returns its new ID.

A freed slot is reused first, the last freed first. The value is taken. The design does not say what happens to it when the call fails.

### Parameters
- `value`: the entry. A non-`Copy` value moves.

### Returns
The ID of the new entry.

### Errors
`AllocError`.

### Cost
No allocation while a slot is free or spare. Growth doubles. An edit use, so no borrow of the pool may be live.

### Example
```nex
fn add(edit p: Pool<u64>) throws(AllocError) -> Id<u64> {
    return p.insert(7)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.insert(value)` | None | Nex returns the allocation error. |

## insert_reserved {status=proposed group="Adding"}
```sig
edit fn insert_reserved(take value: T) -> Id<T>
```
Adds a value into reserved room and returns its ID.

Call `reserve` first. It never asks for storage.

### Parameters
- `value`: the entry. It moves.

### Returns
The new ID.

### Traps
The design does not say what happens without room. The same suffix on `Vec` traps.

### Cost
No allocation. An edit use.

### Example
```nex
fn add(edit p: Pool<u64>) throws(AllocError) -> Id<u64> {
    p.reserve(1)?
    return p.insert_reserved(7)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.insert(v)` after `reserve` | None | `slotmap` has no checked reserved insert. |

## remove {status=proposed group="Removing"}
```sig
edit fn remove(id: Id<T>) -> Option<T>
```
Takes an entry out and makes its ID stale.

A stale ID gives `.none`. The slot is reused later with a new generation. Keeping the removed value needs the rule for owning a matched temporary, which is a prerequisite.

### Parameters
- `id`: the entry to remove.

### Returns
`.some(value)` with ownership, or `.none` when the ID is stale.

### Cost
No allocation. An edit use, so it is rejected while any entry is borrowed.

### Example
```nex
fn close(edit p: Pool<Conn>, id: Id<Conn>) {
    p.remove(id)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.remove(key)` | None | Same shape. |

## clear {status=proposed group="Removing"}
```sig
edit fn clear()
```
Removes all entries.

The pool does not shrink, so old IDs stay stale. The order of cleanup is not specified in this design.

### Cost
Not specified. An edit use.

### Example
```nex
fn reset(edit p: Pool<u64>) {
    p.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.clear()` | None | Same meaning. |
