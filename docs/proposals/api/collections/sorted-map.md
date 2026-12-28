# SortedMap and SortedSet

**Status:** proposed, not implemented · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

, and it is not approved until speed and memory have been measured and optimized. It follows [maps](map.md).

**Recommendation.** A B-tree that counts the entries below each child, so a position is the entry's rank, `0..len` in key order. First, last, next, previous and ranges become integer arithmetic, with no cursor or iterator type.

## Nex

```nex
fn total(log: SortedMap<u64, u64>, from: u64, to: u64) -> u64 {
    var sum: u64 = 0
    for _, bytes in log[log.lower_bound(from)..log.lower_bound(to)] {
        sum += bytes
    }
    return sum
}

fn forget(edit log: SortedMap<u64, u64>, before: u64) {
    log.remove_range(0, log.lower_bound(before))
}
```

## Rust

```rust
fn total(log: &BTreeMap<u64, u64>, from: u64, to: u64) -> u64 {
    log.range(from..to).map(|(_, bytes)| *bytes).sum()
}

fn forget(log: &mut BTreeMap<u64, u64>, before: u64) {
    *log = log.split_off(&before);
}
```

## C++23

```cpp
std::uint64_t total(const std::map<std::uint64_t, std::uint64_t>& log,
                    std::uint64_t from, std::uint64_t to) {
    std::uint64_t sum = 0;
    for (auto it = log.lower_bound(from); it != log.lower_bound(to); ++it) sum += it->second;
    return sum;
}

void forget(std::map<std::uint64_t, std::uint64_t>& log, std::uint64_t before) {
    log.erase(log.begin(), log.lower_bound(before));
}
```

## Design

### API

```text
SortedMap<K: Ordered, V>                         not Copy, has cleanup
    static fn new() -> SortedMap<K, V>             never allocates. Hosted only
    static fn new_in(mem: Allocator) -> SortedMap<K, V>  never allocates
    fn allocator() -> Allocator                          the one it uses

    len: usize                                     read-only
    keys[i]                                        never writable
    values[i]                                      writable when the map is

    fn find(key: K) -> Option<usize>
    fn get(key: K) -> Option<V>                    V is Copy
    entry(key: K)                                  lends the value in match or match edit, or .none
    fn lower_bound(key: K) -> usize                first position with key >= this, or len
    fn upper_bound(key: K) -> usize                first position with key > this, or len

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn set(take key: K, take value: V) throws(AllocError)
    edit fn find_or_add(take key: K, take value: V) throws(AllocError) -> usize
    edit fn remove(key: K) -> Option<V>
    edit fn remove_at(i: usize) -> V
    edit fn remove_range(start: usize, end: usize)
    edit fn clear()

SortedSet<K: Ordered>
    new, new_in, allocator, len, keys[i], lower_bound, upper_bound, reserve, remove_range, clear
    fn contains(key: K) -> bool
    edit fn add(take key: K) throws(AllocError) -> bool      true when new
    edit fn remove(key: K) -> bool
    edit fn remove_at(i: usize) -> K
```

`keys` and `values` can only be indexed; nodes are not contiguous.

| Job | Write |
|---|---|
| First, last | `m.keys[0]`, `m.keys[m.len - 1]`, after testing `len` |
| Next after `k` | `upper_bound(k)`, then test `< len` |
| Previous before `k` | `lower_bound(k)`, test `> 0`, subtract 1 |
| Pop first | Read `m.keys[0]`, then `m.remove_at(0)` |
| Count in a range | Subtract two bounds |

### Loops

```text
for k, v in m { ... }               // key order
for k, v in edit m { ... }          // value writable, key never
for k, v in m[lo..hi] { ... }       // positions; traps unless lo <= hi <= len
```

These walk nodes directly. `for i in lo..hi` with `m.values[i]` descends the tree each time, and is the only way to go backwards today.

### Failure, ownership and borrowing

- A hit never allocates. A miss allocates every node the splits need before changing the tree, so failure changes nothing.
- `reserve(n)` keeps spare nodes for the worst case, which can greatly exceed what is used. Removal never allocates.

```text
let i = m.find_or_add(k, 0)?
m.values[i] += 1                  // accepted: a position borrows nothing
let name: str = m.keys[0]
m.set(other, 1)?                  // rejected: name is used below
for k, v in m { m.remove(k) }     // rejected: the loop borrows m
m.keys[0] = other                 // rejected: would break the order
```

Positions are weaker than in `Map`: adding or removing shifts every later one. A stale position is memory-safe but may name another entry.

`entry` is the single-entry borrow proposed in [pools](../allocation/pool.md#naming-one-entry), where it is called `find`. One name should serve `Pool`, `Map` and this.

### Keys

Only `<` is needed. `Ordered` must be extended to `str` and `String`, comparing bytes, which is code-point order rather than a language's alphabetical order. User types are `Ordered` by `@derive(Ordered)` or a written `compare` ([decision 15](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). Floats stay out. A lookup takes a `str` for `String` keys.

### Why a B-tree

| Candidate | Verdict |
|---|---|
| Red-black tree | One allocation per entry and a likely cache miss per level; its stable addresses are useless here |
| Sorted array | Adding is linear. For data built once, sort a `Buffer` |
| B+tree | Inner nodes copy keys, and copying a `String` allocates |
| **B-tree** | Each key stored once, few allocations |

Starting point: 512-byte leaves, keys before values, no parent pointers. Estimated bytes per `u64` to `u64` entry, not measured: about 17 after ascending inserts, 25 after random ones, against about 48 for `std::map`.

### Compared with other languages

From memory, not checked.

| | Nex | Rust `BTreeMap` | C++ `std::map` | C++23 `flat_map` |
|---|---|---|---|---|
| Layout | Counted B-tree | B-tree | Usually red-black | Sorted arrays |
| Add | O(log n) | O(log n) | O(log n) | O(n) |
| Entry by rank | O(log n) | O(n) | O(n) | O(1) |
| Growth failure | Must be handled | Aborts | Exception | Exception |
| Descending loop | Slow form only | Yes | Yes | Yes |

### Prerequisites

Loans; default type parameters; index-only places; collection loops; `Ordered` for text; the single-entry borrow. Integer keys with `Copy` values need only loans and loops.

### Open decisions

1. Ranks as positions. Recommended if counting costs at most 10% on insertion and `get` stays within 1.2 times `BTreeMap`; the fallback is a cursor type.
2. The name `entry`, shared with `Map` and `Pool`.
3. `add` and `contains` for sets, to be matched by the future hash `Set`.
4. A descending loop for ordered collections.

### To measure before approval

Against `BTreeMap`, `std::map`, `flat_map` and a sorted `Buffer`: the tree with and without counts first; node sizes of 256, 512 and 1,024 bytes; linear, binary and SIMD search; a cached leaf for `find_or_add`; a small first leaf; scans; bytes per entry and peak memory.
