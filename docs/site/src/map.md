---
title: Map<K, V>
module: Collections
status: proposed
summary: A hash map that keeps keys and values in two dense arrays and finds them through a position index.
order: 30
---
`Map<K, V>` is the hash map. It owns its keys and values, is not `Copy` and has cleanup. It follows the design of the growable vector and of views.

It is a dense map. All keys sit in one array, all values in another, and a hash index maps a key to a position. A lookup gives a position or a copy of a value, not a borrow of one entry, so the map needs no entry type and no new borrowing rule. `keys[i]` and `values[i]` are one entry.

Use [`Set<K>`](set.html) when there is no value, and [`SortedMap<K, V>`](sorted-map.html) when the program needs key order, ranges or the nearest key.

No Nex compiler implements the map or hashing. [ADR 0021](../../decisions/0021-feature-audit-rulings.md), which the owner accepted, decides the layout (ruling 44) and `@derive(Key)` (ruling 37). The rest of the interface is a proposal.

## Keys and hashing

`Key` means `==` plus hashing. The two are built in together, so they cannot disagree.

- The first version allows integers, `bool`, payload-free enums and `String` as keys. Floats are excluded.
- Structs come later with `@derive(Key)`.
- With `String` keys, `find`, `get` and `remove` accept a `str`. `set` and `find_or_add` accept a `str` too and copy it into a `String` only when they add an entry. In generic code only a `K` is accepted.
- A map cannot be keyed by borrowed text, so it allocates one `String` for each distinct key.
- The default hash is a seeded 64-bit hash built on AES rounds, with SipHash where AES is missing. Three AES rounds have no formal proof against chosen keys, so the promise is weaker than SipHash alone.
- The seed is read once per process. This limits `Map` to hosted programs for now.
- A program cannot choose a hasher. Whether it may later choose a faster, unprotected hash is open.

## Ordering

- Entries are in insertion order until the first removal.
- A removal moves the last entry into the gap, so it takes the removed position and every other position stays.
- The order is the same on every run.
- `set`, `find_or_add` and `reserve` keep every position.

A position held across a removal is memory-safe but can name another entry, with no warning.

## Layout and growth

The layout is private to the library. The decided design has these properties.

- `keys` and `values` are separate dense arrays. An index of 64-byte groups, each with 12 one-byte tags, 12 32-bit positions and 4 bytes of overflow counters, finds a position. One SIMD compare tests a group.
- A group takes 10 entries on average before the index grows. A map holds fewer than 2^32 entries.
- No hash is stored for integer keys, so growth and removal hash them again. Where `String` keys keep a hash, it has 64 bits.
- There are no tombstones.
- Up to 8 entries there is no index and no hashing, only a scan of the keys.
- A small map lives in one block that is copied to grow. In the Rust stand-in, past 256 KiB it reserves address space and grows in place. That in-place growth is written for Windows only.
- A fallback without SIMD is not designed.

## Complexity and allocation

| Operation | Time | Allocates |
|---|---|---|
| `new`, `new_in` | Not stated | Never |
| `find`, `get` | Expected constant | Never |
| `set`, `find_or_add` on a hit | Not stated beyond the lookup | Never |
| `set`, `find_or_add` on a new key | Not stated | May grow the map |
| `reserve` | Not stated | One request |
| `remove`, `remove_at` | Not stated | Not stated |

The only measurements come from Rust stand-ins, not from Nex. In them, the dense layout iterates much faster than Rust's `HashMap` and is slower to find present keys in large maps than Rust with the same hash.

## Borrowing

A position borrows nothing. A view of `keys` or `values`, a `str` read from a key, or a borrowed non-`Copy` value borrows the whole map until its last use. A `for` loop over the map also borrows the whole map.

```nex
let i = m.find_or_add(word, 0)?
m.values[i] += 1                      // accepted: a position borrows nothing

for i in 0..m.len {
    print(m.keys[i])
    m.values[i] = 0                   // accepted: no loan lasts across passes
}

let name: str = m.keys[0]
m.set(name, 1)?                       // rejected: name reads the storage of the map

let ks: View<String> = m.keys
m.values[0] = 1                       // rejected: ks is used below
inspect(ks)

m.keys[0] = other                     // rejected: a key is never writable
m.values[m.find_or_add(k, 0)?] += 1   // rejected: the index edits its own base
```

## Failure

A failed `set`, `find_or_add` or `reserve` leaves the entries, their order and their positions unchanged. An owned key and value passed to the call are consumed and cleaned up once. To keep them on failure, call `reserve(1)` first.

## Not included

| Not there | Write |
|---|---|
| Entry type, closures | `find_or_add`, or `find` then `set` |
| `m[key]` | With integer keys it would read like a position |
| `contains`, `get_mut` | `find`, then `m.values[i]` |
| Old value from `set` | `find`, then `replace(m.values[i], v)` |
| Iterator type, `retain` | `for key, value in m`, or walk positions from the last one down with `remove_at` |
| Removal that keeps order, `capacity`, choosing a hasher | They wait for a use |

## new {status=proposed group="Construction"}
```sig
static fn new() -> Map<K, V>
```
Creates an empty map that uses the default heap.

The call never allocates. It is for hosted programs, and every program is hosted for now. The key and value types come from the expected type.

### Returns
An empty map with `len` equal to 0.

### Cost
No allocation and no loan.

### Example
```nex
fn count_ports(ports: View<u16>) throws(AllocError) {
    var hits: Map<u16, u32> = Map.new()
    for i in 0..ports.len {
        let slot = hits.find_or_add(ports[i], 0)?
        hits.values[slot] += 1
    }
    print(hits.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashMap::new()` | `std::unordered_map<K, V> m;` | Rust also does not allocate here. C++ does not promise whether it does. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> Map<K, V>
```
Creates an empty map that takes its memory from `mem`.

The call never allocates. The map stores the provider and uses it for every later request and release. The allocator is part of the value and not of the type ([ADR 0034](../../decisions/0034-vec-and-stored-allocator.md)). In the first allocator slice, only the runtime or the test harness creates providers.

### Parameters
- `mem`: the provider the map uses. `Allocator` is `Copy` and holds no view.

### Returns
An empty map.

### Cost
No allocation, and no loan on `mem`.

### Example
```nex
fn index_of(ids: View<u64>, mem: Allocator) -> Map<u64, usize> throws(AllocError) {
    var at: Map<u64, usize> = Map.new_in(mem)
    for i in 0..ids.len {
        at.set(ids[i], i)?
    }
    return at
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashMap::new_in(alloc)` (unstable) | `std::pmr::unordered_map<K, V> m{resource};` | In Nex the provider is not part of the type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the map uses.

It lets a function that holds only the map build another container on the same provider. [ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The map itself is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation. The result holds no loan on the map.

### Example
```nex
fn empty_like(source: Map<u32, u32>) -> Map<u32, u32> {
    return Map.new_in(source.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `HashMap::allocator()` (unstable) | `m.get_allocator()` | Nex returns a small `Copy` handle by value. |

## try_clone {status=decided group="Construction"}
```sig
fn try_clone(mem: Allocator) -> Map<K, V> throws(AllocError)
```
Builds an independent copy of the map when its elements can be cloned.

[Ruling 37](../../decisions/0021-feature-audit-rulings.md) says that `try_clone` stays on `Map`. The map proposal does not list the method. The signature shown here follows the one proposed for `Vec` and is not specified for `Map`. What makes an element cloneable is open. A first rule proposed for `Vec` counts `Copy` types, `String` and vectors of cloneable elements.

### Parameters
- `mem`: the provider of the new map.

### Returns
A new map that owns its own keys and values. Whether it keeps the entry order is not specified.

### Errors
`AllocError` when a request fails. The partial copy is discarded and the source is unchanged, as proposed for `Vec`.

### Cost
It allocates. Time and request count are not specified for `Map`.

### Example
```nex
fn snapshot(live: Map<String, u32>) -> Map<String, u32> throws(AllocError) {
    return live.try_clone(live.allocator())?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.clone()` | `auto copy = m;` | The Nex call names the provider and returns the failure as a value. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of entries in the map.

It is read like a field and cannot be assigned. Positions run from 0 to `len - 1`. There is no `is_empty` or `capacity`.

### Returns
The entry count.

### Cost
A stored value, with no allocation and no loan.

### Example
```nex
fn report(seen: Map<u64, u32>) {
    if seen.len == 0 {
        print("nothing seen")
    } else {
        print(seen.len)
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
Makes room for `additional` more entries in one request.

After it succeeds, that many new entries can be added without a request to the allocator. It keeps every position. Use it before a loop, or before `set` when the key and value must survive a failure.

### Parameters
- `additional`: entries beyond the current `len`, not the total.

### Errors
`AllocError` when memory cannot be provided. The entries, their order and their positions are unchanged.

### Cost
At most one request. It takes exclusive access to the map, even when no growth is needed.

### Example
```nex
fn load(ids: View<u64>, edit table: Map<u64, u32>) throws(AllocError) {
    table.reserve(ids.len)?
    for i in 0..ids.len {
        table.set(ids[i], 0)?         // makes no request
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.try_reserve(n)?` | `m.reserve(m.size() + n)` | C++ takes a total and reports failure by exception. |

## keys {status=proposed group="Entries"}
```sig
keys
```
The keys of the map as `len` dense elements that can be read and never written.

`keys` is a place, not a method. It indexes, slices and converts to a `View<K>` like an array field. `keys[i]` belongs to the same entry as `values[i]`. It cannot be assigned or moved as a whole, and no element of it can be assigned.

### Returns
`keys[i]` is the key at position `i`. A `Copy` key is copied. A non-`Copy` key, such as a `String`, is borrowed.

### Traps
An index outside `len`, or a range with `a > b` or `b > len`, traps, as for arrays and views.

### Cost
No allocation. A view or a borrowed key is a loan on the whole map until its last use.

### Example
```nex
fn print_keys(routes: Map<String, u32>) {
    for i in 0..routes.len {
        print(routes.keys[i])
    }
    let first_three: View<String> = routes.keys[..3]   // traps when len < 3
    print(first_three.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.keys()` | `std::views::keys(m)` | Nex keys are contiguous and can be indexed. Rust and C++ give an iteration in an unspecified order. |

## values {status=proposed group="Entries"}
```sig
values
```
The values of the map as `len` dense elements that are writable when the map is writable.

`values` is a place like `keys`. `m.values[i] += 1` changes one value in place. The whole array cannot be assigned or moved.

### Returns
`values[i]` is the value of the entry at position `i`. A `Copy` value is copied by a plain `let`. A non-`Copy` value is borrowed, and `let edit` borrows it for changes ([ruling 21](../../decisions/0021-feature-audit-rulings.md)).

### Traps
An index outside `len`, or an invalid range, traps.

### Cost
No allocation. A view or a borrow of a value is a loan on the whole map.

### Example
```nex
fn reset_counters(edit hits: Map<u16, u32>) {
    for i in 0..hits.len {
        hits.values[i] = 0
    }
}

fn close_first(edit files: Map<u32, File>) throws(IoError) {
    if files.len == 0 { return }
    let file = files.remove_at(0)     // take the value out to consume it
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.values_mut()` | `std::views::values(m)` | Nex values are indexed by the same position as their keys. |

## find {status=proposed group="Lookup"}
```sig
fn find(key: K) -> Option<usize>
```
Returns the position of the entry with `key`, or `.none` when there is none.

The position stays valid across `set`, `find_or_add` and `reserve`. A removal can give it to another entry. With `String` keys the argument may be a `str`.

### Parameters
- `key`: the key to look for. It is read, not consumed.

### Returns
`.some(i)` with `i < len`, or `.none`.

### Cost
Expected constant time. Never allocates. The result borrows nothing.

### Example
```nex
fn bump(edit hits: Map<String, u32>, path: str) {
    match hits.find(path) {
        .some(i) => hits.values[i] += 1,
        .none => {},
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.get_mut(key)` | `m.find(key)` | Nex gives a position that borrows nothing. Rust gives a borrow of the value and C++ an iterator. |

## get {status=proposed group="Lookup"}
```sig
fn get(key: K) -> Option<V>
```
Copies the value stored for `key`, when `V` is `Copy`.

For a value that is not `Copy`, use `find` and then `values[i]`. With `String` keys the argument may be a `str`.

### Parameters
- `key`: the key to look for.

### Returns
`.some(value)` or `.none` when the key is absent.

### Cost
Expected constant time. Never allocates. The result is a copy.

### Example
```nex
fn port_of(services: Map<String, u16>, name: str) -> u16 {
    return match services.get(name) {
        .some(port) => port,
        .none => 80,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.get(key).copied()` | `auto it = m.find(key);` then test and copy | `operator[]` in C++ inserts a default value when the key is absent. Nex never does. |

## set {status=proposed group="Modifying"}
```sig
edit fn set(take key: K, take value: V) throws(AllocError)
```
Adds an entry, or replaces the value of an existing key.

A new entry goes to the end. On a hit the entry keeps its position and the call makes no request to the allocator. The old value is not returned. With `String` keys a `str` is accepted and is copied only when an entry is added.

### Parameters
- `key`: consumed by the call.
- `value`: consumed by the call.

### Errors
`AllocError` when growth fails. The map is unchanged, and the key and value are cleaned up.

### Cost
A hit does not allocate. A new entry may grow the map. Every position is kept.

### Example
```nex
fn defaults(edit limits: Map<String, u32>) throws(AllocError) {
    limits.set("connections", 1024)?
    limits.set("connections", 4096)?  // replaces, no allocation
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.insert(key, value)` | `m.insert_or_assign(key, value)` | Rust returns the old value and aborts when memory runs out. Nex returns neither the old value nor an abort. |

## find_or_add {status=proposed group="Modifying"}
```sig
edit fn find_or_add(take key: K, take value: V) throws(AllocError) -> usize
```
Returns the position of the entry for `key`, adding it with `value` when it is absent.

On a hit the stored value stays, the supplied value is destroyed and no request is made. It is the way to write count, group and intern loops with one lookup.

### Parameters
- `key`: consumed. A `str` is copied into a `String` only when an entry is added.
- `value`: the value of a new entry, consumed in both cases.

### Returns
The position of the existing or the new entry.

### Errors
`AllocError` when a new entry cannot be stored. The map is unchanged, and the arguments are cleaned up.

### Cost
A hit does not allocate. The value argument is built before the call, so an expensive value costs that much even on a hit. There is no factory form yet.

### Example
```nex
fn count(words: Vec<String>, edit counts: Map<String, u32>) throws(AllocError) {
    for w in 0..words.len {
        let word: str = words[w]
        let i = counts.find_or_add(word, 0)?   // copies only a new word
        counts.values[i] += 1
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `*map.entry(key).or_insert(v)` | `m.try_emplace(key, v)` | Nex returns a position. `entry` in Rust takes an owned key even when it is present. |

## remove {status=proposed group="Modifying"}
```sig
edit fn remove(key: K) -> Option<V>
```
Removes the entry for `key` and returns its value.

The last entry moves into the gap. The stored key is destroyed. With `String` keys the argument may be a `str`.

### Parameters
- `key`: read, not consumed.

### Returns
`.some(value)`, or `.none` when the key is absent and nothing changed.

### Cost
The time bound is not stated. The call cannot fail. Positions of the removed and last entries change, and the order is no longer insertion order.

### Example
```nex
fn end_session(edit sessions: Map<u64, u32>, id: u64) {
    match sessions.remove(id) {
        .some(bytes) => print(bytes),
        .none => print("unknown session"),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.remove(key)` | `m.extract(key)` or `m.erase(key)` | A Nex removal moves another entry, so positions are not stable. Removal in C++ does not move other elements. |

## remove_at {status=proposed group="Modifying"}
```sig
edit fn remove_at(i: usize) -> V
```
Removes the entry at position `i` and returns its value.

The key is destroyed and the last entry moves to position `i`. To filter while walking, go from the last position down, so that the moved entry has already been visited.

### Parameters
- `i`: a position below `len`.

### Returns
The value of the removed entry.

### Traps
When `i >= len`, before any change.

### Cost
The time bound is not stated, and no loan remains after the call.

### Example
```nex
fn drop_idle(edit idle_ms: Map<u64, u32>) {
    var i = idle_ms.len
    for i > 0 {
        i -= 1
        if idle_ms.values[i] > 30_000 {
            _ = idle_ms.remove_at(i)
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IndexMap::swap_remove_index(i)` (crate) | `m.erase(it)` | The standard maps of both languages have no positions. |

## clear {status=proposed group="Modifying"}
```sig
edit fn clear()
```
Removes every entry and destroys all keys and values.

Whether the storage is kept and in which order elements are destroyed is not specified for `Map`.

### Cost
It visits the entries that own resources. It cannot fail. All positions become stale.

### Example
```nex
fn next_window(edit counts: Map<u16, u32>) {
    print(counts.len)
    counts.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `map.clear()` | `m.clear()` | Rust documents that the capacity is kept. Nex does not specify it yet. |

## for key, value in m {status=proposed group="Iteration"}
```sig
for key, value in m { ... }
```
Visits every entry in position order, reading the key and the value.

The two names are built into `for`, so no tuple type is needed. The loop borrows the whole map, so nothing can be added or removed inside it. When the position is needed, loop over `0..m.len` instead. There is no iterator type.

### Cost
No allocation. The map is lent for the whole loop.

### Example
```nex
fn total_hits(routes: Map<String, u64>) -> u64 {
    var sum: u64 = 0
    for path, hits in routes {
        print(path)
        sum += hits
    }
    return sum
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (key, value) in &map` | `for (const auto& [key, value] : m)` | Nex has a defined order. Rust and C++ do not. |

## for key, value in edit m {status=proposed group="Iteration"}
```sig
for key, value in edit m { ... }
```
Visits every entry in position order with a writable value and a read-only key.

The loop borrows the map exclusively. Entries cannot be added or removed inside it.

### Cost
No allocation. The map is lent exclusively for the whole loop.

### Example
```nex
fn decay(edit scores: Map<u32, u32>) {
    for _, score in edit scores {
        score /= 2
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for (key, value) in &mut map` | `for (auto& [key, value] : m)` | In all three the key stays read-only. |
