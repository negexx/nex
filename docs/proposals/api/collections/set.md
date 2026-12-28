# Set

**Status:** proposed, not implemented · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so. The layout was measured with Rust stand-ins.

## What it is

`Set<K>` is the hash set. It is [`Map`](map.md) without values: the same `Key` constraint, hash, dense storage, order and removal rule.

## Nex

```nex
var seen: Set<u64> = Set.new()
for id in ids {
    if !seen.add(id)? {
        print(f"duplicate {id}")
    }
}
```

## Rust

```rust
let mut seen = std::collections::HashSet::new();
for &id in ids {
    if !seen.insert(id) {
        println!("duplicate {id}");
    }
}
```

## C++23

```cpp
std::unordered_set<std::uint64_t> seen;
for (auto id : ids) {
    if (!seen.insert(id).second) {
        std::println("duplicate {}", id);
    }
}
```

## Design

### API

```text
Set<K: Key>                                    not Copy, has cleanup
    static fn new() -> Set<K>                    never allocates. Hosted only
    static fn new_in(mem: Allocator) -> Set<K>   never allocates
    fn allocator() -> Allocator                  the one it uses

    len: usize                                   read-only
    items                                        len elements of K, never writable

    fn contains(item: K) -> bool
    fn find(item: K) -> Option<usize>
    fn contains_all(other: View<K>) -> bool

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn add(take item: K) throws(AllocError) -> bool              true when new
    edit fn find_or_add(take item: K) throws(AllocError) -> usize     its position
    edit fn remove(item: K) -> bool
    edit fn remove_at(i: usize) -> K
    edit fn add_all(other: View<K>) throws(AllocError)   K is Copy: union, in place
    edit fn remove_all(other: Set<K>)             difference in place
    edit fn keep_only(other: Set<K>)             intersection in place
    edit fn clear()
```

`add_all` takes `Copy` items only; for `String`, write a loop with `try_clone`, so that copying text stays visible. It may reserve room once. If it fails, some items of `other` may have been added.

| Operation | Behavior |
|---|---|
| `contains`, `find` | Expected constant time, never allocates |
| `add` | A present item is destroyed, the set is unchanged, and no request is made to the allocator |
| `find_or_add` | For interning: the position is a small number that stands for the item until a removal |
| `remove`, `remove_at` | The last item moves into the gap. `remove_at` traps when `i >= len` |
| `remove_all(other)` | Removes each item that `other` holds, walking whichever set is smaller. Never allocates |
| `keep_only(other)` | Removes the items that `other` lacks. Never allocates. Kept items may change position |

`String` items take a `str` in `contains`, `find` and `remove`, as `Map` keys do.

### Examples



```text
var active = load_active()?
active.keep_only(paid)              // intersection
active.remove_all(banned)           // difference
active.add_all(extra[..])?          // union
let subset = active.contains_all(required[..])
```

`extra[..]` needs `extra` to be an array or `Buffer`; for a set, pass `extra.items`. To remove the items of a list, loop: `for id in list { _ = active.remove(id) }`.

```text
// Interning: a word becomes a small number.
let id = names.find_or_add(word)?
let again: str = names.items[id]
```

### Ownership and borrowing

```text
let first: str = names.items[0]
_ = names.add(first)?            // rejected: first reads the set's storage
names.items[0] = other           // rejected: an item is never writable
for name in names { print(name) }        // borrows the whole set
for name in names { _ = names.remove(name) }   // rejected
a.keep_only(a)                   // rejected: a is lent and changed in one call
a.remove_all(a)                  // rejected for the same reason: use clear()
```

A failed `add` or `reserve` leaves the set unchanged and consumes the item.

### Compared with other languages

| | Membership | Set operations | Order |
|---|---|---|---|
| Nex (proposed) | `contains` | in place, five methods | insertion, until a removal |
| Rust `HashSet` | `contains` | lazy iterators | random |
| C++ `unordered_set` | `contains` | none for unordered sets | unspecified |
| Go | a `map[K]struct{}` | written by hand | random |

This table is from memory and not checked against current documentation.

### Left out

Lazy `union` and `difference` wait for iterators. A set of small integers is better served by a bit set, which is a separate collection. Ordered sets are [`SortedSet`](sorted-map.md).

### Benchmarks

**Decided by the owner:** `Set` keeps `items`, positions and insertion order, using the `Map` layout with no values. The flat table is not adopted.

Rust stand-ins only, on one Ryzen 5 5600; no Nex compiler took part. Sources and the decision rules written before timing are in [bench/set](../../../../bench/set). The raw rows are not committed; the programs write them again. Scores cover `u64` and `u32` over hit, miss, mixed, dedup, build, churn and drain, relative to the `Map` index without values. Lower is better.

| Layout | Time | Live memory |
|---|---:|---:|
| `Map` index without values | 1.00 | 1.00 |
| `Map<K, bool>` | 1.02 | 1.07 |
| Flat table with tags, items in the table | 0.81 | 0.61 |
| Flat table without tags (integers only) | 0.74 | 0.58 |
| Rust `hashbrown`, same AES hash | 0.73 | 0.75 |
| Rust `hashbrown`, SipHash (the standard default) | 1.19 | 0.75 |

- **By the rules, `Set` is `Map` with an empty value.** A separate layout is only 2% faster and 7% smaller, below the 10% bar.
- **A flat table is faster and smaller for integers,** but loses `items`, positions and insertion order, and iterates `u64` about 12 to 18 times slower.
- **Against `hashbrown` with the same hash,** the dense layout takes 1.38 times as long overall. It iterates 11 to 25 times faster.
- **`contains_all` and `add_all`** are about 1.3 to 1.6 times faster on large sets when 16 items are hashed and prefetched before probing.
- **`remove_all` takes a `Set`,** by the owner's choice: with a `View` it was 6 to 14 times slower when the set being changed is much smaller than the other side.

Not covered: set operations were timed for `u64` only, there are no 2M string timings, and growth in place was measured on Windows only.
