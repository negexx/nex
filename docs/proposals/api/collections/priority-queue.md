# PriorityQueue

**Status:** proposed, not implemented · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

It follows [Vec](vec.md), [maps](map.md) and [deques](deque.md). Stand-ins have been [measured](#benchmarks).

**Recommendation.** One type, `PriorityQueue<P: Ordered, V>`: a 4-ary heap with priorities apart from values, smallest priority first. It hands out positions, never a borrow of the front. The name cannot be `Heap`, which is the default allocator.

## Nex

```nex
// Edges of n are edges[starts[n]..starts[n + 1]]
struct Edge { to: usize, weight: u32 }
const unreached: u64 = 18_446_744_073_709_551_615

fn shortest(starts: View<usize>, edges: View<Edge>, source: usize,
            edit dist: ViewMut<u64>) throws(AllocError) {
    dist.fill(unreached)
    dist[source] = 0
    var queue: PriorityQueue<u64, usize> = PriorityQueue.new()
    queue.push(0, source)?
    for queue.len > 0 {                      // ADR 0021: not implemented
        let d = queue.priorities[0]
        match queue.pop() {
            .none => return,
            .some(node) => {
                if d == dist[node] {                 // otherwise a stale entry
                    for edge in edges[starts[node]..starts[node + 1]] {
                        let next = d + u64(edge.weight)
                        if next < dist[edge.to] {
                            dist[edge.to] = next
                            queue.push(next, edge.to)?
                        }
                    }
                }
            }
        }
    }
}
```

## Rust

```rust
fn shortest(starts: &[usize], edges: &[Edge], source: usize, dist: &mut [u64]) {
    dist.fill(u64::MAX);
    dist[source] = 0;
    let mut queue = BinaryHeap::from([Reverse((0u64, source))]);
    while let Some(Reverse((d, node))) = queue.pop() {
        if d != dist[node] { continue; }   // a stale entry
        for edge in &edges[starts[node]..starts[node + 1]] {
            let next = d + u64::from(edge.weight);
            if next < dist[edge.to] {
                dist[edge.to] = next;
                queue.push(Reverse((next, edge.to)));
            }
        }
    }
}
```

## C++23

```cpp
void shortest(std::span<const std::size_t> starts, std::span<const Edge> edges,
              std::size_t source, std::span<std::uint64_t> dist) {
    std::ranges::fill(dist, std::numeric_limits<std::uint64_t>::max());
    dist[source] = 0;
    using Item = std::pair<std::uint64_t, std::size_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    queue.push({0, source});
    while (!queue.empty()) {
        auto [d, node] = queue.top();
        queue.pop();
        if (d != dist[node]) continue;     // a stale entry
        for (auto i = starts[node]; i < starts[node + 1]; ++i) {
            auto next = d + edges[i].weight;
            if (next < dist[edges[i].to]) {
                dist[edges[i].to] = next;
                queue.push({next, edges[i].to});
            }
        }
    }
}
```

## Design

### What exists today

- `Ordered` covers integers only, and a type cannot declare it.
- There are no closures or tuples. A condition loop, `for condition {}`, is decided (ADR 0021) and not implemented.

A separate integer priority works within all of these.

### API

```text
PriorityQueue<P: Ordered, V>                      not Copy, has cleanup
    static fn new() -> PriorityQueue<P, V>              never allocates. Hosted only
    static fn new_in(mem: Allocator) -> PriorityQueue<P, V>  never allocates
    fn allocator() -> Allocator                              the one it uses

    len: usize                                 read-only
    capacity: usize                            read-only
    priorities[i]                              never writable
    values[i]                                  writable when the queue is

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn push(take priority: P, take value: V) throws(AllocError)
    edit fn push_reserved(take priority: P, take value: V)
    edit fn append(priorities: View<P>, values: View<V>) throws(AllocError)   P, V are Copy

    edit fn pop() -> Option<V>
    edit fn remove_at(i: usize) -> V
    edit fn set_priority(i: usize, take priority: P)
    edit fn clear()
```

Position 0 is the front; the order of the rest is unspecified. `for p, v in q` visits position order, not priority order. `priorities` and `values` are places to index, not views.

| Operation | Behavior |
|---|---|
| `push` | O(log n). On failure both arguments are consumed and the queue is unchanged |
| `push_reserved` | Never allocates. Traps when full |
| `append` | All or nothing. Filling an empty queue is O(n). Traps when the lengths differ |
| `pop` | O(log n). `.none` when empty |
| `remove_at(i)`, `set_priority(i, p)` | O(log n). Trap when `i >= len` |

| Not included | Write |
|---|---|
| `peek`, `is_empty` | `q.priorities[0]`, `q.values[0]`, `q.len` |
| Replace the front | `replace(q.values[0], v)`, then `q.set_priority(0, p)`: one reordering, neither can fail |
| Into a sorted `Buffer` | Reserve, then `push_reserved(q.remove_at(0))` in a loop |

### Decisions

- **A type, not heap functions on views.** Priorities change only through `set_priority`, so safe code cannot break the order.
- **Smallest first.** For largest first, one wrapper: `Reverse<T: Ordered>`.
- **Floats are rejected** until a wrapper with a total order exists. Use scaled integers.
- **Equal priorities come out in any order,** the same on every run. For first-in first-out, add a sequence number to the priority.
- **No stable handles,** [as measured](#benchmarks). Scan `values` for a rare cancellation. For frequent changes, push again and skip the stale entry. Where most entries are cancelled long before they are due, such as timeouts, also remove the stale ones with `remove_at` once they outnumber the live ones.
- **No comparison function or comparator type.** Compound priorities wait for `@derive(Ordered)`.

### Borrowing

```text
let due = q.priorities[0]        // accepted: an integer borrows nothing
q.push(due + 10, job)?           // accepted

q.values[0].tries += 1           // accepted: cannot disturb the order
q.priorities[0] = 5              // rejected: use set_priority
let v = q.values[0]              // borrows an owning V (ADR 0021, ruling 21)
let v = q.remove_at(0)           // accepted

let bytes: View<u8> = q.values[0].body
q.push(1, other)?                // rejected: bytes is used below
inspect(bytes)

for p, v in q { q.pop() }        // rejected: the loop borrows q
```

Any edit call may move any entry. Only position 0 has a lasting meaning.

### Layout and growth

- 32-byte header with the plain allocator handle that [ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md) prototypes. One block, so growth succeeds or changes nothing. Factor 2, first capacity 8.
- Priorities apart from values, and 4 children per node, as [measured](#benchmarks). Both are invisible to programs, because `priorities` and `values` can only be indexed.

### Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust `BinaryHeap` | C++ `priority_queue` | Go `container/heap` |
|---|---|---|---|---|
| First out | Smallest | Largest | Largest | Smallest by `Less` |
| Order from | Priority type | `Ord` | Comparator type | `Less` method |
| Change any entry | By position | No | No | `Fix(i)` |
| Growth failure | Must be handled | Aborts, unless `try_reserve` first | Exception | Fatal |

### Prerequisites

Loans; default type parameters; index-only places; `for x in c`. Popping owning values also needs a `match` on a temporary to own its payload; `remove_at` does not.

### Open decisions

1. Smallest first, against the Rust and C++ habit. Recommended.
2. `Reverse<T>` as the only way to get largest first. Recommended.
3. Index-only `priorities` and `values`, unlike `Map`. Recommended: it leaves the layout free to change.

### Benchmarks

Source is in [bench/priority-queue](../../../../bench/priority-queue). The raw rows are not committed; the programs write them again. **No Nex compiler takes part:** every variant is a Rust stand-in, and `std::priority_queue` and Go were not measured. Medians of three launches, one pinned logical CPU of an AMD Ryzen 5 5600 on Windows, a machine in normal use. **Timings are noisy:** in 107 of 431 timing rows the launches differed by more than 30%.

#### Layout

Nanoseconds per operation, push one and pop one at a steady size, 8-byte values:

| Entries | Apart, 2 | Apart, 4 | Apart, 8 | Pairs, 4 | Rust `BinaryHeap` |
|---:|---:|---:|---:|---:|---:|
| 4,096 | 24.6 | 18.6 | 19.4 | 20.7 | 31.0 |
| 262,144 | 91.7 | 56.3 | 48.1 | 55.5 | 105.8 |
| 2,097,152 | 340.1 | 217.7 | 215.6 | 203.3 | 380.2 |

Over all 16 layout rows (two operations, four sizes, two value sizes), the geometric mean is 48.5 for 4 children apart, 53.5 for 4 children in pairs, 46.0 for 8 apart, 69.2 for 2 apart and 88.0 for `BinaryHeap`. Arity 4 and 8 are 5% apart, which is inside the noise.

#### Handles

The rule was fixed before timing: add handles only if, over 18 cancel-heavy workloads, they are at least 1.5 times faster or peak at no more than 0.6 times the memory, against both plain lazy deletion (mark, skip when popped) and lazy deletion that also purges with `remove_at`.

| Handles against | Speed | Peak memory | Memory without allocation rounding | Verdict |
|---|---:|---:|---:|---|
| Lazy deletion | 1.49 times | 0.92 times | 0.59 times | Fail |
| Lazy with purge | 0.96 times | 1.16 times | 0.88 times | Fail |

**So there are no handles.** The first row is close on both counts, and allocation rounding decides its memory half: every size is a power of two, where one entry more doubles a block. The third column is an estimate that averages this out, not a measurement, and would pass by 0.01. Against purge, handles fail by any measure.

- **Purge is worth documenting.** With 90% cancelled early and 262,144 entries, 8-byte values: 271 ns per operation for plain lazy deletion, 49 with purge and 68 with handles. Peak memory was 51, 26 and 24 MB.
- **Dijkstra was not part of the rule.** From 4,096 nodes handles were 2 to 3 times faster where many distances improve, and slower (up to 1.6 times) on sparse graphs of 262,144 nodes or more.
