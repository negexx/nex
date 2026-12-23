# PriorityQueue: API, ownership and borrowing rules

**Proposal for discussion. Nothing here is accepted, implemented or measured.** It follows [buffers](buffers.md), [maps](maps.md) and [deques](deques.md).

**Recommendation.** One type, `PriorityQueue<P: Ordered, V, A: Allocator = Heap>`: a 4-ary heap with priorities apart from values, smallest priority first. It hands out positions, never a borrow of the front. The name cannot be `Heap`, which is the default allocator.

## What exists today

- `Ordered` covers integers only, and a type cannot declare it.
- There are no closures, tuples or `while` loop.

A separate integer priority works within all of these.

## API

```text
PriorityQueue<P: Ordered, V, A: Allocator = Heap>   not Copy, has cleanup
    static fn new() -> PriorityQueue<P, V>              never allocates. Hosted only
    static fn new_in(mem: A) -> PriorityQueue<P, V, A>  never allocates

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

## Decisions

- **A type, not heap functions on views.** Priorities change only through `set_priority`, so safe code cannot break the order.
- **Smallest first.** For largest first, one wrapper: `Reverse<T: Ordered>`.
- **Floats are rejected** until a wrapper with a total order exists. Use scaled integers.
- **Equal priorities come out in any order,** the same on every run. For first-in first-out, add a sequence number to the priority.
- **No stable handles.** Scan `values` for a rare cancellation. For frequent changes, push again and skip the stale entry.
- **No comparison function or comparator type.** Compound priorities wait for `@derive(Ordered)`.

## Borrowing

```text
let due = q.priorities[0]        // accepted: an integer borrows nothing
q.push(due + 10, job)?           // accepted

q.values[0].tries += 1           // accepted: cannot disturb the order
q.priorities[0] = 5              // rejected: use set_priority
let v = q.values[0]              // rejected for owning V: moving out by index
let v = q.remove_at(0)           // accepted

let bytes: View<u8> = q.values[0].body
q.push(1, other)?                // rejected: bytes is used below
inspect(bytes)

for p, v in q { q.pop() }        // rejected: the loop borrows q
```

Any edit call may move any entry. Only position 0 has a lasting meaning.

## Layout and growth

- 24-byte header with `Heap`. One block, so growth succeeds or changes nothing. Factor 2, first capacity 8.
- Whether priorities and values are stored apart or as pairs, and how many children a node has, are left open until measured. Both are invisible to programs, because `priorities` and `values` can only be indexed.

## Example: shortest paths

```text
// Nex (proposed). Edges of n are edges[starts[n]..starts[n + 1]]
struct Edge { to: usize, weight: u32 }
const unreached: u64 = 18_446_744_073_709_551_615

fn shortest(starts: View<usize>, edges: View<Edge>, source: usize,
            edit dist: ViewMut<u64>) throws(AllocError) {
    dist.fill(unreached)
    dist[source] = 0
    var queue: PriorityQueue<u64, usize> = PriorityQueue.new()
    queue.push(0, source)?
    for _ in 0..edges.len + 1 {              // each edge is pushed at most once
        if queue.len == 0 { return }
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

## Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust `BinaryHeap` | C++ `priority_queue` | Go `container/heap` |
|---|---|---|---|---|
| First out | Smallest | Largest | Largest | Smallest by `Less` |
| Order from | Priority type | `Ord` | Comparator type | `Less` method |
| Change any entry | By position | No | No | `Fix(i)` |
| Growth failure | Must be handled | Aborts, unless `try_reserve` first | Exception | Fatal |

## Prerequisites

Loans; default type parameters; index-only places; `for x in c`. Popping owning values also needs a `match` on a temporary to own its payload; `remove_at` does not.

## Open decisions

1. Smallest first, against the Rust and C++ habit. Recommended.
2. `Reverse<T>` as the only way to get largest first. Recommended.
3. Index-only `priorities` and `values`, unlike `Map`. Recommended until the layout is measured.

## To measure

Arity 2, 4 and 8 against `BinaryHeap` and `std::priority_queue`; separate arrays against pairs, the main layout risk; sift-down strategies; `append` against repeated `push`; and Dijkstra with stale entries against an indexed queue.
