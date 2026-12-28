---
title: Set<K>
module: Collections
status: proposed
summary: A hash set that keeps its items in one dense array and finds them through a position index.
order: 40
---
`Set<K>` is the hash set. It owns its items, is not `Copy` and has cleanup. It is [`Map<K, V>`](map.html) without values: the same `Key` constraint, hash, dense storage, order and removal rule.

The items can be indexed by position. `find_or_add` turns an item into a small number, which makes the set usable for interning. Set operations change one set in place. There are no lazy `union` or `difference` views, which wait for iterators.

A set of small integers is better served by a bit set, a separate collection. For items in order, use [`SortedSet<K>`](sorted-set.html). No Nex compiler implements `Set`.

## Keys and hashing

- `Key` is `==` plus hashing, built in. The first version allows integers, `bool`, payload-free enums and `String`. Floats are excluded. Structs come later with `@derive(Key)`.
- With `String` items, `contains`, `find` and `remove` accept a `str`, as the map does.
- The hash and its limits are those of the map: a seeded AES-based 64-bit hash with SipHash where AES is missing, and a seed read once per process.

## Ordering

- Items are in insertion order until a removal.
- A removal moves the last item into the gap.
- `keep_only` may change the positions of the items it keeps.
- A position held across a removal is memory-safe but may name another item.

## Complexity and allocation

| Operation | Behaviour |
|---|---|
| `contains`, `find` | Expected constant time, never allocates |
| `add`, `find_or_add` on a present item | No request to the allocator |
| `add`, `find_or_add` on a new item | May grow the set |
| `remove_all` | Walks whichever set is smaller, never allocates |
| `keep_only` | Never allocates |
| `add_all` | May reserve room once |
| Other operations | No bound is stated |

The layout is the map layout with no values. The owner kept `items`, positions and insertion order, although a flat table measured faster and smaller for integers. All measurements come from Rust stand-ins.

## Borrowing

```nex
let first: str = names.items[0]
_ = names.add(first)?              // rejected: first reads the storage of the set
names.items[0] = other             // rejected: an item is never writable
for name in names { print(name) }  // accepted: borrows the whole set
for name in names { _ = names.remove(name) }   // rejected
a.keep_only(a)                     // rejected: a is lent and changed in one call
a.remove_all(a)                    // rejected for the same reason: use clear()
```

## Failure

A failed `add` or `reserve` leaves the set unchanged and consumes the item. A failed `add_all` may have added some items.

## Set algebra

| Want | Write |
|---|---|
| Union, in place | `a.add_all(b.items)?` for `Copy` items |
| Difference, in place | `a.remove_all(b)` |
| Intersection, in place | `a.keep_only(b)` |
| Subset test | `a.contains_all(b.items)` |
| Remove the items of a list | `for id in list { _ = a.remove(id) }` |

## new {status=proposed group="Construction"}
```sig
static fn new() -> Set<K>
```
Creates an empty set that uses the default heap.

The call never allocates. It is for hosted programs.

### Returns
An empty set. The item type comes from the expected type.

### Cost
No allocation and no loan.

### Example
```nex
fn duplicates(ids: View<u64>) throws(AllocError) {
    var seen: Set<u64> = Set.new()
    for i in 0..ids.len {
        let id = ids[i]
        if !seen.add(id)? {
            print(f"duplicate {id}")
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashSet::new()` | `std::unordered_set<K> s;` | The Nex set keeps insertion order until a removal. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> Set<K>
```
Creates an empty set that takes its memory from `mem`.

The call never allocates. The set stores the provider in the value, not in its type ([ADR 0034](../../decisions/0034-vec-and-stored-allocator.md)).

### Parameters
- `mem`: the provider used for later requests and releases.

### Returns
An empty set.

### Cost
No allocation and no loan.

### Example
```nex
fn unique(ports: View<u16>, mem: Allocator) -> Set<u16> throws(AllocError) {
    var out: Set<u16> = Set.new_in(mem)
    out.add_all(ports)?
    return out
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashSet::new_in(alloc)` (unstable) | `std::pmr::unordered_set<K> s{resource};` | The provider is not part of the Nex type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the set uses.

[ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The set is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation and no loan on the set.

### Example
```nex
fn empty_like(source: Set<u32>) -> Set<u32> {
    return Set.new_in(source.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashSet::allocator()` (unstable) | `s.get_allocator()` | Nex returns a `Copy` handle by value. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of items in the set.

It is read like a field. Positions run from 0 to `len - 1`.

### Returns
The item count.

### Cost
A stored value, with no allocation and no loan.

### Example
```nex
fn distinct(a: Set<u64>) {
    print(f"{a.len} distinct ids")
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.len()` | `s.size()` | `len` is read without a call. |

## reserve {status=proposed group="Capacity"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Makes room for `additional` more items.

It keeps every position. The set proposal does not describe the number of requests, but it uses the map layout, where `reserve` makes one.

### Parameters
- `additional`: items beyond the current `len`.

### Errors
`AllocError`. The set is unchanged.

### Cost
Time is not stated.

### Example
```nex
fn fill(ids: View<u64>, edit seen: Set<u64>) throws(AllocError) {
    seen.reserve(ids.len)?
    for i in 0..ids.len {
        _ = seen.add(ids[i])?
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.try_reserve(n)?` | `s.reserve(s.size() + n)` | C++ takes a total and reports failure by exception. |

## items {status=proposed group="Items"}
```sig
items
```
The items of the set as `len` dense elements that can be read and never written.

`items` is the set form of the map's `keys`: index it, slice it or lend it as a `View<K>`. An item cannot be assigned.

### Returns
`items[i]` is the item at position `i`. A non-`Copy` item is borrowed.

### Traps
An index outside `len`, or an invalid range, traps.

### Cost
No allocation. A view or borrow of an item is a loan on the whole set.

### Example
```nex
fn union_into(edit total: Set<u32>, part: Set<u32>) throws(AllocError) {
    total.add_all(part.items)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.iter()` | `s.begin()`, `s.end()` | Nex items are contiguous and indexed by position. |

## contains {status=proposed group="Lookup"}
```sig
fn contains(item: K) -> bool
```
Tells whether the set holds `item`.

With `String` items the argument may be a `str`.

### Parameters
- `item`: read, not consumed.

### Returns
`true` when present.

### Cost
Expected constant time. Never allocates.

### Example
```nex
fn allowed(banned: Set<String>, user: str) -> bool {
    return !banned.contains(user)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.contains(item)` | `s.contains(item)` | The same operation. Nex needs no allocation to test a `str` against `String` items. |

## find {status=proposed group="Lookup"}
```sig
fn find(item: K) -> Option<usize>
```
Returns the position of `item`, or `.none` when it is absent.

With `String` items the argument may be a `str`.

### Parameters
- `item`: read, not consumed.

### Returns
`.some(i)` with `i < len`, or `.none`.

### Cost
Expected constant time. Never allocates. The result borrows nothing.

### Example
```nex
fn id_of(names: Set<String>, word: str) -> usize {
    return match names.find(word) {
        .some(i) => i,
        .none => names.len,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.get(item)` | `s.find(item)` | Rust returns a borrow and C++ an iterator. Nex returns a position. |

## contains_all {status=proposed group="Lookup"}
```sig
fn contains_all(other: View<K>) -> bool
```
Tells whether every element of `other` is in the set.

It is the subset test. To test against another set, pass its `items`.

### Parameters
- `other`: the elements to look up.

### Returns
`true` when all are present. What an empty `other` returns is not stated.

### Cost
Never changes the set. The time bound is not stated.

### Example
```nex
fn ready(done: Set<u32>, required: View<u32>) -> bool {
    return done.contains_all(required)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `other.iter().all(\|x\| set.contains(x))` or `is_subset` | `std::ranges::all_of` with `s.contains` | The unordered containers of C++ have no set operations. |

## add {status=proposed group="Modifying"}
```sig
edit fn add(take item: K) throws(AllocError) -> bool
```
Adds `item` and returns `true` when it was not already present.

A present item is destroyed, the set is unchanged and no request is made to the allocator. A new item goes to the end.

### Parameters
- `item`: consumed by the call.

### Returns
`true` when the set grew.

### Errors
`AllocError` when a new item cannot be stored. The set is unchanged and the item is consumed.

### Cost
A hit does not allocate.

### Example
```nex
fn visit(edit visited: Set<u64>, node: u64) -> bool throws(AllocError) {
    return visited.add(node)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.insert(item)` | `s.insert(item).second` | The Nex call returns an allocation failure as a value. |

## find_or_add {status=proposed group="Modifying"}
```sig
edit fn find_or_add(take item: K) throws(AllocError) -> usize
```
Returns the position of `item`, adding it first when it is absent.

It is meant for interning: the position is a small number that stands for the item until a removal.

### Parameters
- `item`: consumed by the call.

### Returns
The position of the existing or new item.

### Errors
`AllocError`, with the set unchanged.

### Cost
No request on a hit.

### Example
```nex
fn intern(edit names: Set<String>, word: str) throws(AllocError) {
    let id = names.find_or_add(word)?
    let again: str = names.items[id]
    print(again)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IndexSet::insert_full` (crate) | no direct form | The standard sets have no positions. |

## remove {status=proposed group="Modifying"}
```sig
edit fn remove(item: K) -> bool
```
Removes `item` and returns whether it was present.

The last item moves into the gap. With `String` items the argument may be a `str`.

### Parameters
- `item`: read, not consumed.

### Returns
`true` when an item was removed.

### Cost
The time bound is not stated. It cannot fail.

### Example
```nex
fn disconnect(edit online: Set<u64>, id: u64) {
    if !online.remove(id) {
        print("was not online")
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.remove(item)` | `s.erase(item) == 1` | Removal in Nex moves the last item. |

## remove_at {status=proposed group="Modifying"}
```sig
edit fn remove_at(i: usize) -> K
```
Removes the item at position `i` and returns it.

The last item moves to position `i`. Unlike `remove`, the item is given back.

### Parameters
- `i`: a position below `len`.

### Returns
The removed item, now owned by the caller.

### Traps
When `i >= len`.

### Cost
The time bound is not stated.

### Example
```nex
fn drain(edit pending: Set<u32>) {
    for pending.len > 0 {
        let job = pending.remove_at(pending.len - 1)
        print(job)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IndexSet::swap_remove_index` (crate) | `s.extract(it)` | The standard sets have no positions. |

## add_all {status=proposed group="Set operations"}
```sig
edit fn add_all(other: View<K>) throws(AllocError)
```
Adds every element of `other` to the set, which is a union in place, for `Copy` items.

It takes `Copy` items only. For `String`, write a loop with `try_clone`, so that copying text stays visible. It may reserve room once.

### Parameters
- `other`: elements to add. For another set pass `other.items`.

### Errors
`AllocError`. Some items of `other` may already have been added.

### Cost
May allocate. Time is not stated.

### Example
```nex
fn merge(edit active: Set<u64>, extra: View<u64>) throws(AllocError) {
    active.add_all(extra)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.extend(other.iter().copied())` | `s.insert_range(other)` | The Nex failure is a value, and a partial result is possible. |

## remove_all {status=proposed group="Set operations"}
```sig
edit fn remove_all(other: Set<K>)
```
Removes from this set every item that `other` holds, which is a difference in place.

It walks whichever set is smaller. It takes a `Set` and not a `View`, because a `View` form measured 6 to 14 times slower when this set is much smaller than the other side.

### Parameters
- `other`: a different set. Passing the set itself is rejected.

### Cost
Never allocates. It cannot fail.

### Example
```nex
fn apply_bans(edit active: Set<u64>, banned: Set<u64>) {
    active.remove_all(banned)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.retain(\|x\| !other.contains(x))` | `std::erase_if(s, pred)` | Nex has one named method that picks the smaller side. |

## keep_only {status=proposed group="Set operations"}
```sig
edit fn keep_only(other: Set<K>)
```
Removes every item that `other` lacks, which is an intersection in place.

Kept items may change position.

### Parameters
- `other`: a different set. Passing the set itself is rejected.

### Cost
Never allocates. It cannot fail. The time bound is not stated.

### Example
```nex
fn only_paid(edit active: Set<u64>, paid: Set<u64>) {
    active.keep_only(paid)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.retain(\|x\| other.contains(x))` | `std::erase_if(s, pred)` | Positions after the call are not the old ones. |

## clear {status=proposed group="Modifying"}
```sig
edit fn clear()
```
Removes and destroys every item.

Whether the storage is kept is not specified.

### Cost
It cannot fail.

### Example
```nex
fn new_round(edit seen: Set<u32>) {
    seen.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.clear()` | `s.clear()` | Rust documents that the capacity is kept. Nex does not say. |

## for item in s {status=proposed group="Iteration"}
```sig
for item in s { ... }
```
Visits every item in position order.

The loop borrows the whole set, so nothing can be added or removed inside it. There is no writable form, because an item is never writable.

### Cost
No allocation.

### Example
```nex
fn show(names: Set<String>) {
    for name in names {
        print(name)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for item in &set` | `for (const auto& item : s)` | Nex has a defined order. |
