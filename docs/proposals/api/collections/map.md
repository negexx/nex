# Map

**Status:** proposed, not implemented · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

`Map<K, V>` is the hash map. It follows [Vec](vec.md) and [views](views.md).

**Recommendation.** A *dense* map: keys in one array, values in another, and a hash index of positions. It hands out positions and views, never a borrow of one entry, so it needs no entry type and no new borrowing rule. It iterates far faster than Rust's `HashMap`, and [looks up more slowly](#benchmarks) once it is large than Rust does with the same hash. Two [redesigns of the layout](#two-redesigns) were measured since, and the owner chose the still-split one ([ADR 0021](../../../decisions/0021-feature-audit-rulings.md), proposed, ruling 44). [Layout](#layout-order-and-growth) describes it.

## Nex

```nex
fn count(words: Buffer<String>, edit counts: Map<String, u32>) throws(AllocError) {
    for w in 0..words.len {
        let word: str = words[w]
        let i = counts.find_or_add(word, 0)?   // copies only a new word
        counts.values[i] += 1
    }
}
```

## Rust

```rust
fn count(words: &[String], counts: &mut HashMap<String, u32>) {
    for word in words {
        if let Some(n) = counts.get_mut(word.as_str()) {
            *n += 1;
        } else {
            counts.insert(word.clone(), 1);    // aborts when memory runs out
        }
    }
}
```

## C++23

```cpp
void count(std::span<const std::string> words,
           std::unordered_map<std::string, std::uint32_t>& counts) {
    for (const auto& word : words) ++counts[word];
}
```

## Design

### What exists today

| Status | Fact |
|---|---|
| In the compiler | No map and no hashing. The constraints are `Copy` and `Ordered` |
| Blocks keys | No constraint gives `==`, and `==` works on scalars only, not on `str` |
| Blocks `String` keys | `String` has no members yet and does not lend itself as `str` |
| Checked | Loans through the results of calls, which a view into a `Map` needs. There is no `Map` to check them on |

### API

```text
Map<K: Key, V>                               not Copy, has cleanup
    static fn new() -> Map<K, V>               never allocates. Hosted only
    static fn new_in(mem: Allocator) -> Map<K, V>  never allocates
    fn allocator() -> Allocator                    the one it uses

    len: usize                                 read-only
    keys                                       len elements of K, never writable
    values                                     len elements of V, writable when the map is

    fn find(key: K) -> Option<usize>
    fn get(key: K) -> Option<V>                V is Copy

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn set(take key: K, take value: V) throws(AllocError)
    edit fn find_or_add(take key: K, take value: V) throws(AllocError) -> usize
    edit fn remove(key: K) -> Option<V>
    edit fn remove_at(i: usize) -> V
    edit fn clear()
```

`keys[i]` and `values[i]` are one entry. `keys` and `values` are **places, not methods**: they index, slice and convert to views like array fields, so `m.values[i] += 1` is one line. Neither can be assigned or moved as a whole.

| Operation | Behavior |
|---|---|
| `find`, `get` | Expected constant time, never allocates. `.none` when absent |
| `set` | Adds, or replaces the value. A hit makes no request to the allocator |
| `find_or_add` | The position of the existing or new entry. A hit destroys the supplied value and makes no request |
| `remove` | The last entry moves into the gap. `.none` when absent |
| `remove_at(i)` | The same by position, and destroys the key. Traps when `i >= len`, before any change |
| `reserve(n)` | Room for `n` more entries, in one request |

#### Left out

| Not included | Write |
|---|---|
| Entry type, closures | `find_or_add`, or `find` then `set` |
| `m[key]` | With integer keys it reads like a position |
| `contains`, `get_mut` | `find`, then `m.values[i]` |
| Old value from `set` | `find`, then `replace(m.values[i], v)` |
| Iterator, `retain` | `for key, value in m`. Filter by walking positions from the last one down with `remove_at` |
| Order-keeping removal, `capacity`, choosing a hasher | Wait for a use |
| `Set<K>` | The next collection. `Map<K, bool>` until then |

#### Looping over entries

```text
for path, stats in routes { ... }         // key and value, both read
for path, stats in edit routes { ... }    // value writable, key never
```

Two names before `in` bind the key and the value of one entry. It is built into `for`, so it needs no tuple type. The loop borrows the whole map, so nothing can be added or removed inside it. Entries come in position order. When the position itself is needed, loop over `0..m.len`.

### Failure, ownership and borrowing

A failed `set`, `find_or_add` or `reserve` leaves the entries, their order and positions unchanged. An owned key and value are consumed and cleaned up once. To keep them, `reserve(1)` first.

```text
let i = m.find_or_add(word, 0)?
m.values[i] += 1                 // accepted: a position borrows nothing

for i in 0..m.len {
    print(m.keys[i])
    m.values[i] = 0              // accepted: no loan lasts across passes
}

let name: str = m.keys[0]
m.set(name, 1)?                  // rejected: name reads the map's storage

let ks: View<String> = m.keys
m.values[0] = 1                  // rejected: ks is used below, and the owner is the whole map
inspect(ks)

m.keys[0] = other                // rejected: a key is never writable
let v = files.values[0]          // borrows the value (ADR 0021, ruling 21)
let v = files.remove_at(0)       // accepted
m.values[m.find_or_add(k, 0)?] += 1   // rejected: the index edits its own base
```

`set`, `find_or_add` and `reserve` keep every position. A removal gives the last entry the removed position. A stale position is memory-safe but can name another entry without any warning.

### Keys and hashing

- **`Key` means `==` plus hashing**, built in, so the two cannot disagree. First version: integers, `bool`, payload-free enums and `String`. Floats are excluded. Structs come later with `@derive(Key)`.
- **`String` keys take a `str`.** `find`, `get` and `remove` accept it. `set` and `find_or_add` copy it into a `String` only when they add an entry. In generic code only a `K` is accepted.
- **The default hash is a seeded, AES-based 64-bit hash**, with SipHash where AES is missing. Three AES rounds have no formal proof against chosen keys, so this is a weaker promise than SipHash alone. The seed is read once per process, which limits `Map` to hosted programs for now.
- Nex cannot key a map by borrowed text, as `HashMap<&str, _>` can: it allocates one `String` per distinct word.

### Layout, order and growth

The chosen design is the "still split" variant in [bench/map/v2](../../../../bench/map/v2) (`dense.rs`, a Rust stand-in). Nothing is implemented in Nex.

- Entries stay dense: `keys` and `values` are separate arrays in insertion order, and a position index finds them.
- The index is an array of 64-byte groups: 12 one-byte tags, 12 32-bit positions and 4 bytes of overflow counters. One SIMD compare tests a whole group. A group takes 10 entries on average before the index grows, and a map holds fewer than 2^32 entries.
- The hash is 64 bits, keyed and AES-based, with SipHash where AES is missing. The number of groups need not be a power of two.
- No hash is stored for integer keys, so growth and removal hash those keys again. Where `String` keys keep a hash it has 64 bits.
- There are no tombstones.
- Up to 8 entries there is no index and no hashing, only a scan of the keys.
- Order is insertion order until the first removal, and the same on every run.
- Removal moves the last entry into the gap and repairs its index slot.
- A small map lives in one block that is copied to grow. In the stand-in, past 256 KiB it reserves address space, so entries do not move when it grows: it commits more and rebuilds the index in place.
- SIMD and unchecked indexing make this trusted library code. A fallback without SIMD is not designed.

The layout measured as "as proposed" below is the earlier one: it stored a 32-bit hash per entry, used SipHash and copied one block to grow.

### Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust `HashMap` | Go `map` | C++23 `unordered_map` |
|---|---|---|---|---|
| Layout | Dense arrays and an index | Open table | Open table in groups | Nodes |
| Order | Insertion until a removal | Unspecified | Randomized | Unspecified |
| Growth failure | Must be handled | Aborts, unless `try_reserve` first | Fatal | Exception |
| Edit a value | `m.values[i]` | `get_mut`, entry | `m[k] += 1` | `m[k]` |

### Benchmarks

Source is in [bench/map](../../../../bench/map). The raw rows are not committed; the programs write them again. **No Nex compiler takes part.** "Recommended" is a Rust stand-in for the earlier layout; "first design" is safe Rust with a one-slot-at-a-time index. All use `u64` keys and values and SipHash. Medians of three launches, nanoseconds per operation, lower is better. AMD Ryzen 5 5600, Windows, rustc 1.100.1, one pinned logical CPU on a machine in normal use.

| Case | Entries | Rust `HashMap` | First design | Recommended |
|---|---:|---:|---:|---:|
| Find a present key | 8 | 6.3 | 6.2 | 2.0 |
| | 1,024 | 6.4 | 6.3 | 7.4 |
| | 65,536 | 11.2 | 17.3 | 15.9 |
| | 2,097,152 | 42.2 | 82.9 | 74.6 |
| Find an absent key | 8 | 5.9 | 5.4 | 2.0 |
| | 65,536 | 6.7 | 16.9 | 8.4 |
| | 2,097,152 | 12.0 | 35.8 | 15.9 |
| Sum all values, per entry | 65,536 | 1.12 | 0.06 | 0.06 |
| Build by inserting | 65,536 | 51.4 | 40.3 | 34.8 |
| Remove a key and add it back | 65,536 | 27.0 | 81.2 | 54.6 |

- **Large maps still find present keys more slowly:** 1.4 times as long at 65,536 entries and 1.8 times at 2 million. A hit reads index, key and value; Rust reads index and entry.
- **Absent keys are now close:** 1.25 to 1.35 times as long, against 2.5 to 3.
- **Small maps** are fastest up to 8 entries. From 9 to 1,024 a lookup costs about 1 ns more than in the first design.
- **Iteration is 10 to 20 times faster** than Rust's.
- **Removal is still about twice as slow as Rust's.**
- **Memory is worse than first reported.** An earlier row (34 bytes for Rust, 33 for this layout) was one size, 65,536, and misleading. Averaged over six sizes per doubling, the earlier layout (not the redesigns below) uses about 39 bytes per `u64` entry and Rust about 29, with peaks of 59 and 43 while growing. After sustained removal and insertion Rust grows to 40 to 57 bytes while this layout stays at 39.
- **Keys and values in one array** were at most 10% faster to find and 2.4 to 4.5 times slower to iterate, so they stay separate.
- **Not measured:** `String` keys, hardware cache counters, peak memory during growth, and a second CPU. Above a million entries, differences under 20% are unproven. Small cases repeat the same lookups, which the processor may learn.

#### Two redesigns

Source is in [bench/map/v2](../../../../bench/map/v2) (`main.rs`, `dense.rs`, `flat.rs`, `table.mjs`). **No Nex compiler takes part:** every variant is Rust. Three launches, the median of each, then the geometric mean of six sizes from the entry count shown to 1.8 times it. Same machine, one pinned logical CPU. **Still split is chosen** (ADR 0021, ruling 44). The layout described above is the earlier proposal; the API is unchanged.

| Variant | What it is |
|---|---|
| As proposed | The earlier layout, with SipHash |
| Still split | Still dense: `keys`, `values`, positions and insertion order stay. 64-bit AES hash. No stored hash for integer keys (`String` keys keep it). Past 256 KiB entries never move when the map grows: it commits more reserved address space and rebuilds the index in place |
| Flat 1.25x | Entries inline in groups of 15 with 16 bytes of metadata. Past 256 KiB it grows by a quarter, in place. No `keys` and `values` views and no positions, so the API would change |

"Rust" is `HashMap` with its default SipHash; "Rust, AES" is the same table with the redesigns' hash, which is the fair comparison for layout. `u64` keys and values. Nanoseconds per operation, lower is better.

| Case | Entries | Rust | Rust, AES | As proposed | Still split | Flat 1.25x |
|---|---:|---:|---:|---:|---:|---:|
| Find a present key | 1,024 | 10.3 | 3.8 | 14.8 | 6.0 | 5.2 |
| | 32,768 | 13.9 | 5.7 | 24.9 | 9.3 | 7.4 |
| | 2,097,152 | 76.2 | 25.5 | 108.9 | 49.7 | 30.1 |
| Find an absent key | 32,768 | 10.5 | 4.9 | 16.0 | 5.6 | 6.1 |
| | 2,097,152 | 19.7 | 9.8 | 52.1 | 17.5 | 10.2 |
| Build by inserting | 32,768 | 43.8 | 28.0 | 35.7 | 24.2 | 35.7 |
| | 2,097,152 | 65.7 | 43.2 | 69.8 | 49.0 | 50.9 |
| Remove one, add one | 32,768 | 33.6 | 23.9 | 59.2 | 41.8 | 35.2 |
| | 2,097,152 | 133.4 | 79.9 | 250.1 | 125.1 | 87.5 |
| Remove all | 2,097,152 | 58.1 | 32.2 | 148.7 | 91.7 | 34.9 |
| Sum all values, per entry | 32,768 | 0.91 | 0.95 | 0.06 | 0.06 | 0.83 |
| | 2,097,152 | 1.39 | 1.48 | 0.11 | 0.11 | 1.21 |
| Slowest insert, ms | 2,097,152 | 51.7 | 37.1 | 27.5 | 18.8 | 16.2 |
| Bytes per entry, 16 of them data | 1,024 | 28.6 | 28.6 | 39.3 | 28.1 | 26.9 |
| | 32,768 | 28.6 | 28.6 | 39.2 | 26.2 | 22.1 |
| | 2,097,152 | 28.6 | 28.6 | 39.2 | 25.3 | 22.2 |
| Peak bytes per entry | 1,024 | 42.9 | 42.9 | 58.9 | 46.8 | 40.4 |
| | 2,097,152 | 42.9 | 42.9 | 58.9 | 25.3 | 22.2 |

- **Chosen: still split.** It keeps the API, iteration and order, and needs less memory than Rust from 32,768 entries.
- **Its cost:** against Rust with the same hash, finding a present key takes 1.6 to 1.95 times as long in the rows above, and removing all 2 million takes 2.85 times as long. Against Rust's default it is faster to find, only because of the hash.
- **Flat 1.25x** is closer to Rust on large finds and removal, but sums `u64` values 11 to 25 times more slowly than still split (1.7 to 4 times for 64-byte values).
- **64-byte values:** both use less memory than Rust (still split 82 to 98 bytes, flat 91 to 115, Rust 123). At 2 million, still split finds in 60 ns, flat in 38 and Rust with AES in 26.
- **`String` keys:** the three are within about 15% of each other and of Rust on present keys at 1,024, 32,768 and 262,144 entries.
- **Noise:** one table measured twice in a run differed by up to 29% at 2 million `u64` entries (13% or less at 1,024 and 32,768). Treat small gaps as ties. One CPU only, an AMD Ryzen 5 5600.

Still to settle for the chosen design, and for flat had it been chosen:

- **AES needs hardware support.** SipHash is the chosen fallback; it is not in the stand-in.
- **Three AES rounds have no formal proof** against chosen keys. SipHash is a studied keyed hash, so this changes the promise in [keys and hashing](#keys-and-hashing).
- **In-place growth is Windows-only** in the stand-in (`VirtualAlloc`), and it reserves far more address space than it uses.
- **Per-map seeding cost is not measured:** the stand-in takes each seed from a counter.

### Adoption

1. Loans, then `Key` for integers, `bool` and payload-free enums.
2. `keys` and `values`, and every operation for `Copy` keys and values.
3. Removal and values that own resources.
4. `String` keys and lookup by `str`.
5. `@derive(Key)`, then `Set<K>`.

Test random operations against a model map. Fail each allocation in turn. Check that a hit and a reserved insert make no request. Force every key to collide.

### Open decisions

1. Whether a program may choose a faster, unprotected hash.
2. `==` on `str` and `String` in ordinary code. Recommended.
