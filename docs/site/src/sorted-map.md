---
title: SortedMap<K, V>
module: Collections
status: proposed
summary: A map in key order, where each entry is also reachable by its rank from 0 to len - 1.
order: 50
---
`SortedMap<K, V>` is the ordered map. It owns its entries, is not `Copy` and has cleanup. It follows the design of [`Map<K, V>`](map.html).

It is a B-tree that counts the entries below each child. A position is therefore the rank of an entry in key order. First, last, next, previous and ranges are integer arithmetic on positions, so there is no cursor or iterator type.

The design is not approved until speed and memory have been measured and optimized. No Nex compiler implements it. For the same collection without values see [`SortedSet<K>`](sorted-set.html).

## Ordering and keys

- Entries are in ascending key order. Position 0 has the smallest key.
- `K` must be `Ordered`. Only `<` is needed.
- Today `Ordered` covers integers only. The design needs it for `str` and `String` too, comparing bytes. That is code-point order, not the alphabetical order of a language.
- User types become `Ordered` by `@derive(Ordered)`, which compares fields in order, or by a written `compare` ([ruling 15](../../decisions/0021-feature-audit-rulings.md), decided and not built).
- Floats are excluded.
- A lookup takes a `str` for `String` keys.

## Finding neighbours

| Job | Write |
|---|---|
| First, last | `m.keys[0]`, `m.keys[m.len - 1]`, after testing `len` |
| Next after `k` | `upper_bound(k)`, then test `< len` |
| Previous before `k` | `lower_bound(k)`, test `> 0`, subtract 1 |
| Pop first | Read `m.keys[0]`, then `m.remove_at(0)` |
| Count in a range | Subtract two bounds |

There is no descending loop. To go backwards, loop over positions and index, which descends the tree each time. A descending loop is an open decision.

## Complexity

| Operation | Time |
|---|---|
| Adding an entry | O(log n) |
| Entry by rank | O(log n) |
| Loop over entries | Walks nodes directly, without descending for each entry |
| Other operations | Not stated |

Removal never allocates. A hit never allocates.

## Layout

A starting point, not a measured result: 512-byte leaves, keys before values and no parent pointers. A B-tree stores each key once and makes few allocations. A red-black tree would allocate per entry, a sorted array makes adding linear, and a B+tree would copy keys into inner nodes, which allocates for `String`. The estimated bytes per `u64` to `u64` entry are about 17 after ascending inserts and 25 after random ones, not measured.

## Borrowing

A position borrows nothing, but positions are weaker than in the hash map: adding or removing an entry shifts every later one. A stale position is memory-safe but may name another entry.

```nex
let i = m.find_or_add(k, 0)?
m.values[i] += 1                  // accepted: a position borrows nothing
let name: str = m.keys[0]
m.set(other, 1)?                  // rejected: name is used below
for k, v in m { m.remove(k) }     // rejected: the loop borrows m
m.keys[0] = other                 // rejected: a key would break the order
```

## Failure

A miss allocates every node that the splits need before it changes the tree, so a failed call changes nothing.

## Open decisions

- Ranks as positions are recommended if counting costs at most 10% on insertion and `get` stays within 1.2 times Rust's `BTreeMap`. The fallback is a cursor type.
- The name `entry` is shared with `Map` and `Pool` and is not settled.

## new {status=proposed group="Construction"}
```sig
static fn new() -> SortedMap<K, V>
```
Creates an empty sorted map that uses the default heap.

It never allocates. It is for hosted programs.

### Returns
An empty map.

### Cost
No allocation and no loan.

### Example
```nex
fn record(samples: View<u64>) throws(AllocError) {
    var at: SortedMap<u64, u64> = SortedMap.new()
    for i in 0..samples.len {
        at.set(samples[i], u64(i))?
    }
    print(at.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeMap::new()` | `std::map<K, V> m;` | The Nex map can be indexed by rank. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> SortedMap<K, V>
```
Creates an empty sorted map that takes its nodes from `mem`.

It never allocates. The provider is stored in the value ([ADR 0034](../../decisions/0034-vec-and-stored-allocator.md)).

### Parameters
- `mem`: the provider for later requests.

### Returns
An empty map.

### Cost
No allocation and no loan.

### Example
```nex
fn timeline(mem: Allocator) -> SortedMap<u64, u64> {
    return SortedMap.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeMap::new_in(alloc)` (unstable) | `std::pmr::map<K, V> m{resource};` | The provider is not part of the Nex type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the map uses.

[ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The sorted map is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation and no loan.

### Example
```nex
fn sibling(m: SortedMap<u32, u32>) -> SortedMap<u32, u32> {
    return SortedMap.new_in(m.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BTreeMap` has no stable accessor | `m.get_allocator()` | Nex returns a `Copy` handle. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of entries.

It is read like a field. Ranks run from 0 to `len - 1`.

### Returns
The entry count.

### Cost
No allocation and no loan.

### Example
```nex
fn newest(log: SortedMap<u64, u64>) {
    if log.len > 0 {
        print(log.keys[log.len - 1])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.len()` | `m.size()` | `len` is read without a call. |

## reserve {status=proposed group="Capacity"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Sets aside enough spare nodes for `additional` new entries in the worst case.

The spare nodes can greatly exceed what is used in the end.

### Parameters
- `additional`: entries beyond the current `len`.

### Errors
`AllocError`. A failed call changes nothing.

### Cost
It allocates. Time is not stated.

### Example
```nex
fn prepare(edit log: SortedMap<u64, u64>, batch: usize) throws(AllocError) {
    log.reserve(batch)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| no equivalent on `BTreeMap` | no equivalent on `std::map` | Node containers of both languages cannot reserve. |

## keys[i] {status=proposed group="Entries"}
```sig
keys[i]
```
Reads the key at rank `i`, which can never be written.

`keys` can only be indexed. Nodes are not contiguous, so it has no views.

### Parameters
- `i`: a rank below `len`.

### Returns
The key. A non-`Copy` key is borrowed.

### Traps
An index outside `len` traps, as other indexing does.

### Cost
O(log n). A borrowed key is a loan on the whole map.

### Example
```nex
fn print_in_order(m: SortedMap<u32, u32>) {
    for i in 0..m.len {
        print(m.keys[i])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.keys().nth(i)` | `std::next(m.begin(), i)->first` | Both are O(n). Nex is O(log n). |

## values[i] {status=proposed group="Entries"}
```sig
values[i]
```
Reads or writes the value at rank `i`, writable when the map is writable.

`values` can only be indexed.

### Parameters
- `i`: a rank below `len`.

### Returns
The value of the entry. A non-`Copy` value is borrowed.

### Traps
An index outside `len` traps.

### Cost
O(log n). A borrow of a value is a loan on the whole map.

### Example
```nex
fn add_last(edit m: SortedMap<u64, u64>, bytes: u64) {
    if m.len > 0 {
        m.values[m.len - 1] += bytes
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.values_mut().nth(i)` | `std::next(m.begin(), i)->second` | Nex reaches a rank without a linear walk. |

## find {status=proposed group="Lookup"}
```sig
fn find(key: K) -> Option<usize>
```
Returns the rank of the entry with `key`, or `.none`.

### Parameters
- `key`: read, not consumed. A `str` is accepted for `String` keys.

### Returns
`.some(rank)` or `.none`.

### Cost
Never allocates. The time bound is not stated. The result borrows nothing and is shifted by later insertions or removals of smaller keys.

### Example
```nex
fn position(m: SortedMap<u64, u64>, stamp: u64) {
    match m.find(stamp) {
        .some(rank) => print(rank),
        .none => print("absent"),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.get_key_value(key)` | `m.find(key)` | Nex returns a rank and not a borrow or an iterator. |

## get {status=proposed group="Lookup"}
```sig
fn get(key: K) -> Option<V>
```
Copies the value stored for `key`, when `V` is `Copy`.

### Parameters
- `key`: read, not consumed.

### Returns
`.some(value)` or `.none`.

### Cost
Never allocates. The time bound is not stated. The result is a copy.

### Example
```nex
fn bytes_at(m: SortedMap<u64, u64>, stamp: u64) -> u64 {
    return match m.get(stamp) {
        .some(n) => n,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.get(&key).copied()` | `m.find(key)` then copy | `m[key]` in C++ inserts on a miss. Nex never does. |

## entry {status=proposed group="Lookup"}
```sig
entry(key: K)
```
Lends the value for `key` inside `match` or `match edit`, or gives `.none`.

This is the single-entry borrow proposed for pools, where it is called `find`. The map stays borrowed until the last use of the bound value. Its exact signature, and the name itself, are not settled.

### Parameters
- `key`: the key to look up.

### Returns
`.some` with the lent value, or `.none`. `match` lends it to read and `match edit` for changes.

### Cost
One lookup, replacing a check and an index. The map is lent while the binding is used.

### Example
```nex
fn add(edit m: SortedMap<u64, u64>, key: u64, bytes: u64) {
    match edit m.entry(key) {
        .some(total) => total += bytes,
        .none => return,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `if let Some(v) = map.get_mut(&key)` | `if (auto it = m.find(key); it != m.end())` | The Rust `entry` method also inserts. The Nex one does not. |

## lower_bound {status=proposed group="Order and ranges"}
```sig
fn lower_bound(key: K) -> usize
```
Returns the first rank whose key is greater than or equal to `key`, or `len` when there is none.

With `upper_bound` it gives ranges, counts and neighbours.

### Parameters
- `key`: need not be in the map.

### Returns
A rank from 0 to `len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn count_between(m: SortedMap<u64, u64>, from: u64, to: u64) -> usize {
    return m.lower_bound(to) - m.lower_bound(from)   // traps if to < from and keys lie between
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.range(key..).next()` | `m.lower_bound(key)` | Nex returns a number, so a range length is a subtraction. |

## upper_bound {status=proposed group="Order and ranges"}
```sig
fn upper_bound(key: K) -> usize
```
Returns the first rank whose key is greater than `key`, or `len` when there is none.

### Parameters
- `key`: need not be in the map.

### Returns
A rank from 0 to `len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn next_after(m: SortedMap<u64, u64>, key: u64) {
    let i = m.upper_bound(key)
    if i < m.len {
        print(m.keys[i])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.range((Excluded(key), Unbounded)).next()` | `m.upper_bound(key)` | The same boundary, expressed as a rank. |

## set {status=proposed group="Modifying"}
```sig
edit fn set(take key: K, take value: V) throws(AllocError)
```
Adds an entry, or replaces the value of an existing key.

A hit does not allocate. A new entry shifts the ranks of all larger keys.

### Parameters
- `key`: consumed.
- `value`: consumed.

### Errors
`AllocError` on a miss that needs a node. The tree is unchanged, and the key and value are cleaned up.

### Cost
O(log n).

### Example
```nex
fn note(edit log: SortedMap<u64, u64>, stamp: u64, bytes: u64) throws(AllocError) {
    log.set(stamp, bytes)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.insert(key, value)` | `m.insert_or_assign(key, value)` | Nex reports allocation failure as a value and does not return the old one. |

## find_or_add {status=proposed group="Modifying"}
```sig
edit fn find_or_add(take key: K, take value: V) throws(AllocError) -> usize
```
Returns the rank of the entry for `key`, adding it with `value` when absent.

### Parameters
- `key`: consumed.
- `value`: consumed. On a hit it is not stored.

### Returns
The rank of the entry after the call.

### Errors
`AllocError`, with the tree unchanged.

### Cost
A hit does not allocate. A new entry is O(log n).

### Example
```nex
fn tally(edit m: SortedMap<u32, u32>, code: u32) throws(AllocError) {
    let i = m.find_or_add(code, 0)?
    m.values[i] += 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.entry(key).or_insert(v)` | `m.try_emplace(key, v)` | Nex returns a rank. |

## remove {status=proposed group="Modifying"}
```sig
edit fn remove(key: K) -> Option<V>
```
Removes the entry for `key` and returns its value.

Later entries move down one rank. Order is kept.

### Parameters
- `key`: read, not consumed.

### Returns
`.some(value)` or `.none` with no change.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn cancel(edit timers: SortedMap<u64, u32>, due: u64) {
    match timers.remove(due) {
        .some(job) => print(job),
        .none => {},
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.remove(&key)` | `m.extract(key)` | The same, but Nex ranks of larger keys shift. |

## remove_at {status=proposed group="Modifying"}
```sig
edit fn remove_at(i: usize) -> V
```
Removes the entry at rank `i` and returns its value.

The key is destroyed. `remove_at(0)` pops the smallest key.

### Parameters
- `i`: a rank below `len`.

### Returns
The removed value.

### Traps
When `i >= len`.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn pop_first(edit timers: SortedMap<u64, u32>) {
    if timers.len > 0 {
        let due = timers.keys[0]
        let job = timers.remove_at(0)
        print(f"{due} {job}")
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.pop_first()` for rank 0 | `m.erase(std::next(m.begin(), i))` | Nex can remove any rank without walking to it. |

## remove_range {status=proposed group="Order and ranges"}
```sig
edit fn remove_range(start: usize, end: usize)
```
Removes every entry with a rank in `start..end`.

The range is half open and is given in ranks, so keys are converted with `lower_bound`. The removed keys and values are destroyed.

### Parameters
- `start`: first rank removed.
- `end`: first rank kept after the range.

### Traps
The range rule of loops over ranges is `lo <= hi <= len`. The proposal states it for `m[lo..hi]` loops and does not restate it for this method.

### Cost
Never allocates. The time bound is not stated.

### Example
```nex
fn forget(edit log: SortedMap<u64, u64>, before: u64) {
    log.remove_range(0, log.lower_bound(before))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map = map.split_off(&before)` | `m.erase(m.begin(), m.lower_bound(before))` | Nex takes ranks, not keys or iterators. |

## clear {status=proposed group="Modifying"}
```sig
edit fn clear()
```
Removes and destroys every entry.

Whether spare nodes are kept is not specified.

### Cost
It cannot fail. It never allocates.

### Example
```nex
fn rotate(edit log: SortedMap<u64, u64>) {
    log.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.clear()` | `m.clear()` | The same effect. |

## for k, v in m {status=proposed group="Iteration"}
```sig
for k, v in m { ... }
```
Visits every entry in ascending key order.

The loop walks the nodes directly and borrows the whole map.

### Cost
No allocation, and no descent per entry.

### Example
```nex
fn dump(m: SortedMap<u64, u64>) {
    for k, v in m {
        print(f"{k} {v}")
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (k, v) in &map` | `for (const auto& [k, v] : m)` | The same order. |

## for k, v in edit m {status=proposed group="Iteration"}
```sig
for k, v in edit m { ... }
```
Visits every entry in key order with a writable value and a read-only key.

The loop borrows the map exclusively.

### Cost
No allocation.

### Example
```nex
fn to_kib(edit m: SortedMap<u64, u64>) {
    for _, bytes in edit m {
        bytes /= 1024
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (k, v) in &mut map` | `for (auto& [k, v] : m)` | Keys stay read-only in all three. |

## for k, v in m[lo..hi] {status=proposed group="Iteration"}
```sig
for k, v in m[lo..hi] { ... }
```
Visits the entries with ranks in `lo..hi`, in key order.

The bounds are positions, not keys. It walks nodes directly.

### Traps
Unless `lo <= hi <= len`.

### Cost
No allocation. The whole map is borrowed for the loop.

### Example
```nex
fn total(log: SortedMap<u64, u64>, from: u64, to: u64) -> u64 {
    var sum: u64 = 0
    for _, bytes in log[log.lower_bound(from)..log.lower_bound(to)] {
        sum += bytes
    }
    return sum
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (k, v) in map.range(from..to)` | an iterator loop from `lower_bound(from)` | Nex ranges are written as ranks. A `from` greater than `to` traps when the ranks cross. |
