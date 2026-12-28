---
title: SortedSet<K>
module: Collections
status: proposed
summary: A set in ascending order, where each item is also reachable by its rank from 0 to len - 1.
order: 60
---
`SortedSet<K>` is the ordered set. It owns its items, is not `Copy` and has cleanup. It is the sorted counterpart of [`Set<K>`](set.html) and the value-free counterpart of [`SortedMap<K, V>`](sorted-map.html).

It shares the B-tree design of the sorted map, so a position is the rank of an item. The array of items is called `keys`, not `items` as in the hash set.

The design is not approved until speed and memory have been measured. No Nex compiler implements it.

## Ordering

- Items are in ascending order. `K` must be `Ordered`, and only `<` is needed.
- Today `Ordered` covers integers only. The design needs `str` and `String` as well, compared by bytes. That is code-point order.
- User types become `Ordered` by `@derive(Ordered)` or a written `compare` ([ruling 15](../../decisions/0021-feature-audit-rulings.md), decided and not built).
- Floats are excluded.

## Not specified

The proposal lists no loop form, `find` or set operations for `SortedSet`. To visit items, loop over `0..s.len` and index `keys`, which descends the tree each time. Whether `for x in s` works is not specified. Union and the other set operations of the hash set are not part of this type.

## Finding neighbours

| Job | Write |
|---|---|
| Smallest, largest | `s.keys[0]`, `s.keys[s.len - 1]`, after testing `len` |
| Next after `k` | `upper_bound(k)`, then test `< len` |
| Previous before `k` | `lower_bound(k)`, test `> 0`, subtract 1 |
| Count in a range | Subtract two bounds |

## Complexity and failure

The design table gives O(log n) for adding and for access by rank. Other bounds are not stated. A hit never allocates. A miss allocates every node it needs before it changes the tree, so a failed call changes nothing. Removal never allocates.

## Borrowing

A position borrows nothing, and it shifts when a smaller item is added or removed. A borrowed item, such as a `str` read from `keys`, keeps the whole set borrowed, so it cannot be changed until the last use. An item is never writable.

## new {status=proposed group="Construction"}
```sig
static fn new() -> SortedSet<K>
```
Creates an empty sorted set that uses the default heap.

It never allocates. It is for hosted programs.

### Returns
An empty set.

### Cost
No allocation and no loan.

### Example
```nex
fn ordered(ids: View<u32>) throws(AllocError) {
    var s: SortedSet<u32> = SortedSet.new()
    for i in 0..ids.len {
        _ = s.add(ids[i])?
    }
    for r in 0..s.len {
        print(s.keys[r])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeSet::new()` | `std::set<K> s;` | The Nex set can be indexed by rank. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> SortedSet<K>
```
Creates an empty sorted set that takes its nodes from `mem`.

It never allocates.

### Parameters
- `mem`: the provider for later requests.

### Returns
An empty set.

### Cost
No allocation and no loan.

### Example
```nex
fn deadlines(mem: Allocator) -> SortedSet<u64> {
    return SortedSet.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeSet::new_in(alloc)` (unstable) | `std::pmr::set<K> s{resource};` | The provider is not part of the Nex type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the set uses.

[ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The sorted set is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation and no loan.

### Example
```nex
fn sibling(s: SortedSet<u32>) -> SortedSet<u32> {
    return SortedSet.new_in(s.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeSet` has no stable accessor | `s.get_allocator()` | Nex returns a `Copy` handle. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of items.

It is read like a field.

### Returns
The item count.

### Cost
No allocation and no loan.

### Example
```nex
fn size(s: SortedSet<u64>) -> usize {
    return s.len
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
Sets aside enough spare nodes for `additional` new items in the worst case.

The spare nodes can greatly exceed what is used in the end. The exact signature is inherited from the sorted map.

### Parameters
- `additional`: items beyond the current `len`.

### Errors
`AllocError`, with no change.

### Cost
It allocates. Time is not stated.

### Example
```nex
fn prepare(edit s: SortedSet<u64>, batch: usize) throws(AllocError) {
    s.reserve(batch)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| no equivalent on `BTreeSet` | no equivalent on `std::set` | Node containers cannot reserve in either language. |

## keys[i] {status=proposed group="Items"}
```sig
keys[i]
```
Reads the item at rank `i`, which can never be written.

`keys` can only be indexed.

### Parameters
- `i`: a rank below `len`.

### Returns
The item. A non-`Copy` item is borrowed.

### Traps
An index outside `len` traps.

### Cost
O(log n).

### Example
```nex
fn smallest(s: SortedSet<u32>) {
    if s.len > 0 {
        print(s.keys[0])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.iter().nth(i)` | `*std::next(s.begin(), i)` | Both are O(n). Nex is O(log n). |

## contains {status=proposed group="Lookup"}
```sig
fn contains(key: K) -> bool
```
Tells whether the set holds `key`.

A `str` argument for `String` items is described for sorted lookups.

### Parameters
- `key`: read, not consumed.

### Returns
`true` when present.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn is_blocked(blocked: SortedSet<u32>, address: u32) -> bool {
    return blocked.contains(address)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.contains(&key)` | `s.contains(key)` | The same operation. |

## lower_bound {status=proposed group="Order and ranges"}
```sig
fn lower_bound(key: K) -> usize
```
Returns the first rank whose item is greater than or equal to `key`, or `len`.

### Parameters
- `key`: need not be in the set.

### Returns
A rank from 0 to `len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn count_from(s: SortedSet<u64>, start: u64) -> usize {
    return s.len - s.lower_bound(start)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.range(key..).next()` | `s.lower_bound(key)` | Nex returns a number. |

## upper_bound {status=proposed group="Order and ranges"}
```sig
fn upper_bound(key: K) -> usize
```
Returns the first rank whose item is greater than `key`, or `len`.

### Parameters
- `key`: need not be in the set.

### Returns
A rank from 0 to `len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn next_after(s: SortedSet<u32>, k: u32) {
    let i = s.upper_bound(k)
    if i < s.len {
        print(s.keys[i])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.range((Excluded(key), Unbounded)).next()` | `s.upper_bound(key)` | The same boundary as a rank. |

## add {status=proposed group="Modifying"}
```sig
edit fn add(take key: K) throws(AllocError) -> bool
```
Adds `key` and returns `true` when it was new.

A new item shifts the ranks of all larger items.

### Parameters
- `key`: consumed.

### Returns
`true` when the set grew.

### Errors
`AllocError`. A failed call changes nothing.

### Cost
O(log n). A hit does not allocate.

### Example
```nex
fn track(edit seen: SortedSet<u64>, id: u64) throws(AllocError) {
    if seen.add(id)? {
        print("new id")
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.insert(key)` | `s.insert(key).second` | Nex returns an allocation failure as a value. |

## remove {status=proposed group="Modifying"}
```sig
edit fn remove(key: K) -> bool
```
Removes `key` and returns whether it was present.

### Parameters
- `key`: read, not consumed.

### Returns
`true` when an item was removed.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn release(edit ports: SortedSet<u16>, port: u16) {
    _ = ports.remove(port)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.remove(&key)` | `s.erase(key) == 1` | The same effect. |

## remove_at {status=proposed group="Modifying"}
```sig
edit fn remove_at(i: usize) -> K
```
Removes the item at rank `i` and returns it.

`remove_at(0)` pops the smallest item.

### Parameters
- `i`: a rank below `len`.

### Returns
The removed item, now owned by the caller.

### Traps
When `i >= len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn lowest_free(edit free: SortedSet<u32>) -> Option<u32> {
    if free.len == 0 { return .none }
    return .some(free.remove_at(0))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.pop_first()` for rank 0 | `s.extract(std::next(s.begin(), i))` | Nex removes by rank without a linear walk. |

## remove_range {status=proposed group="Order and ranges"}
```sig
edit fn remove_range(start: usize, end: usize)
```
Removes the items with ranks in `start..end`.

The range is half open and in ranks. Use `lower_bound` to turn a key into a rank.

### Parameters
- `start`: first rank removed.
- `end`: first rank kept after the range.

### Traps
The bounds rule stated for ranges of the sorted map is `start <= end <= len`. The proposal does not restate it for this method.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn expire(edit stamps: SortedSet<u64>, cutoff: u64) {
    stamps.remove_range(0, stamps.lower_bound(cutoff))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set = set.split_off(&cutoff)` | `s.erase(s.begin(), s.lower_bound(cutoff))` | Nex takes ranks. |

## clear {status=proposed group="Modifying"}
```sig
edit fn clear()
```
Removes and destroys every item.

Whether spare nodes are kept is not specified.

### Cost
It cannot fail and never allocates.

### Example
```nex
fn reset(edit s: SortedSet<u32>) {
    s.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `set.clear()` | `s.clear()` | The same effect. |
