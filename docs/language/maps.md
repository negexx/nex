# Map: API, ownership and borrowing rules

**Proposal for discussion. Nothing here is accepted or implemented.** `Map<K, V>` is the hash map. It follows [buffers](buffers.md) and [views](views.md).

**Recommendation.** A *dense* map: keys in one array, values in another, and a hash index of positions. It hands out positions and views, never a borrow of one entry, so it needs no entry type and no new borrowing rule. It iterates far faster than Rust's `HashMap`, and [looks up more slowly](#benchmarks) once it is large.

## What exists today

| Status | Fact |
|---|---|
| In the compiler | No map and no hashing. The constraints are `Copy` and `Ordered` |
| Blocks keys | No constraint gives `==`, and `==` works on scalars only, not on `str` |
| Blocks `String` keys | `String` has no members yet and does not lend itself as `str` |
| Not yet checked | Loan conflicts, so no `Map` program is safe on the checker's word yet |

## API

```text
Map<K: Key, V, A: Allocator = Heap>            not Copy, has cleanup
    static fn new() -> Map<K, V>               never allocates. Hosted only
    static fn new_in(mem: A) -> Map<K, V, A>   never allocates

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

### Left out

| Not included | Write |
|---|---|
| Entry type, closures | `find_or_add`, or `find` then `set` |
| `m[key]` | With integer keys it reads like a position |
| `contains`, `get_mut` | `find`, then `m.values[i]` |
| Old value from `set` | `find`, then `replace(m.values[i], v)` |
| Iterator, `retain` | `for key, value in m`. Filter by walking positions from the last one down with `remove_at` |
| Order-keeping removal, `capacity`, choosing a hasher | Wait for a use |
| `Set<K>` | The next collection. `Map<K, bool>` until then |

### Looping over entries

```text
for path, stats in routes { ... }         // key and value, both read
for path, stats in edit routes { ... }    // value writable, key never
```

Two names before `in` bind the key and the value of one entry. It is built into `for`, so it needs no tuple type. The loop borrows the whole map, so nothing can be added or removed inside it. Entries come in position order. When the position itself is needed, loop over `0..m.len`.

## Failure, ownership and borrowing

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
let v = files.values[0]          // rejected: moving out by index
let v = files.remove_at(0)       // accepted
m.values[m.find_or_add(k, 0)?] += 1   // rejected: the index edits its own base
```

`set`, `find_or_add` and `reserve` keep every position. A removal gives the last entry the removed position. A stale position is memory-safe but can name another entry without any warning.

## Keys and hashing

- **`Key` means `==` plus hashing**, built in, so the two cannot disagree. First version: integers, `bool`, payload-free enums and `String`. Floats are excluded. Structs come later with `@derive(Key)`.
- **`String` keys take a `str`.** `find`, `get` and `remove` accept it. `set` and `find_or_add` copy it into a `String` only when they add an entry. In generic code only a `K` is accepted.
- **The default hash is seeded SipHash-1-3**, so chosen keys cannot make a map slow. The seed is read once per process, which limits `Map` to hosted programs for now.
- Nex cannot key a map by borrowed text, as `HashMap<&str, _>` can: it allocates one `String` per distinct word.

## Layout, order and growth

- A header of 24 bytes. One block holds keys, values and index, so growth succeeds or changes nothing.
- The index is an array of 64-byte groups: 12 one-byte tags, 12 32-bit positions and 4 bytes of overflow counters. One SIMD compare tests a whole group. A map holds fewer than 2^32 entries.
- Each entry's 32-bit hash is stored, so neither growth nor removal hashes a key again.
- A group holds at most 10 entries. There are no tombstones.
- Up to 8 entries there is no index and no hashing, only a scan of the keys.
- Order is insertion order until the first removal, and the same on every run.
- Removal moves the last entry into the gap and repairs its index slot.
- SIMD and unchecked indexing make this trusted library code. A fallback without SIMD is not designed.

## Example: count words

```text
// Nex (proposed)
fn count(words: Buffer<String>, edit counts: Map<String, u32>) throws(AllocError) {
    for w in 0..words.len {
        let word: str = words[w]
        let i = counts.find_or_add(word, 0)?   // copies only a new word
        counts.values[i] += 1
    }
}
```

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

```cpp
void count(std::span<const std::string> words,
           std::unordered_map<std::string, std::uint32_t>& counts) {
    for (const auto& word : words) ++counts[word];
}
```

## Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust `HashMap` | Go `map` | C++23 `unordered_map` |
|---|---|---|---|---|
| Layout | Dense arrays and an index | Open table | Open table in groups | Nodes |
| Order | Insertion until a removal | Unspecified | Randomized | Unspecified |
| Growth failure | Must be handled | Aborts, unless `try_reserve` first | Fatal | Exception |
| Edit a value | `m.values[i]` | `get_mut`, entry | `m[k] += 1` | `m[k]` |

## Benchmarks

Source and raw rows are in [bench/map](../../bench/map/). **No Nex compiler takes part.** "Recommended" is a Rust stand-in for the layout above; "first design" is safe Rust with a one-slot-at-a-time index. All use `u64` keys and values and SipHash. Medians of three launches, nanoseconds per operation, lower is better. AMD Ryzen 5 5600, Windows, rustc 1.100.1, one pinned logical CPU on a machine in normal use.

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
| Bytes per entry, with the 16 of data | 65,536 | 34 | 32 | 33 |

- **Large maps still find present keys more slowly:** 1.4 times as long at 65,536 entries and 1.8 times at 2 million. A hit reads index, key and value; Rust reads index and entry.
- **Absent keys are now close:** 1.25 to 1.35 times as long, against 2.5 to 3.
- **Small maps** are fastest up to 8 entries. From 9 to 1,024 a lookup costs about 1 ns more than in the first design.
- **Iteration is 10 to 20 times faster** than Rust's.
- **Removal is still about twice as slow as Rust's.**
- **Keys and values in one array** were at most 10% faster to find and 2.4 to 4.5 times slower to iterate, so they stay separate.
- **Not measured:** `String` keys, hardware cache counters, peak memory during growth, and a second CPU. Above a million entries, differences under 20% are unproven. Small cases repeat the same lookups, which the processor may learn.

## Adoption

1. Loans, then `Key` for integers, `bool` and payload-free enums.
2. `keys` and `values`, and every operation for `Copy` keys and values.
3. Removal and values that own resources.
4. `String` keys and lookup by `str`.
5. `@derive(Key)`, then `Set<K>`.

Test random operations against a model map. Fail each allocation in turn. Check that a hit and a reserved insert make no request. Force every key to collide.

## Open decisions

1. Dense layout, or Rust's inline table with faster large lookups and removal, and no `keys` and `values` views.
2. Whether a program may choose a faster, unprotected hash.
3. `==` on `str` and `String` in ordinary code. Recommended.
