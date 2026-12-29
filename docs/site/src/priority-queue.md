---
title: PriorityQueue<P, V>
module: Collections
status: proposed
summary: A queue that gives out the value with the smallest priority first.
order: 80
---
`PriorityQueue<P, V>` keeps priorities of type `P` beside values of type `V`. The entry with the smallest priority is at position 0 and leaves first. It owns its entries, is not `Copy` and has cleanup.

It is a 4-ary heap with priorities stored apart from values. It hands out positions and never a borrow of the front. The name cannot be `Heap`, which is the default allocator.

Priorities change only through `set_priority`, so safe code cannot break the order. No Nex compiler implements it.

## Ordering

- `P` must be `Ordered`. Today that covers integers. User types follow with `@derive(Ordered)` or a written `compare` ([ruling 15](../../decisions/0021-feature-audit-rulings.md), decided and not built).
- Smallest first. For largest first, wrap the priority in `Reverse<T: Ordered>`, which is proposed and not defined further.
- Floats are rejected until a wrapper with a total order exists. Use scaled integers.
- Position 0 is the front. The order of the other positions is unspecified.
- Entries of equal priority come out in any order, the same on every run. For first in, first out, add a sequence number to the priority.
- `for p, v in q` visits positions, not priority order.
- There is no comparison function or comparator type. Compound priorities wait for `@derive(Ordered)`.

## Complexity and allocation

| Operation | Time | Allocates |
|---|---|---|
| `push`, `pop`, `remove_at`, `set_priority` | O(log n) | Only `push`, when full |
| `push_reserved` | O(log n) is not restated for it | Never |
| `append` into an empty queue | O(n) | When it needs room |
| `append` into a non-empty queue | Not stated | When it needs room |
| `reserve` | Not stated | When it needs room |

The header is 32 bytes with a plain allocator handle. One block holds the entries, so growth succeeds or changes nothing. The factor is 2 and the first capacity is 8. These details are invisible to programs.

## Borrowing

```nex
let due = q.priorities[0]        // accepted: an integer borrows nothing
q.push(due + 10, job)?           // accepted

q.values[0].tries += 1           // accepted: cannot disturb the order
q.priorities[0] = 5              // rejected: use set_priority
let v = q.values[0]              // borrows an owning V
let v = q.remove_at(0)           // accepted

let bytes: View<u8> = q.values[0].body
q.push(1, other)?                // rejected: bytes is used below
inspect(bytes)

for p, v in q { q.pop() }        // rejected: the loop borrows q
```

Any edit call may move any entry. Only position 0 has a lasting meaning.

## Cancelling and rescheduling

There are no stable handles. In measurements of Rust stand-ins they did not pass the bar set before timing.

- For a rare cancellation, scan `values`.
- For frequent changes, push again and skip the stale entry when it comes out.
- Where most entries are cancelled long before they are due, such as timeouts, also remove stale entries with `remove_at` once they outnumber the live ones. With 90% cancelled early, 262,144 entries and 8-byte values, the stand-in took 271 ns per operation without the purge and 49 ns with it.

## Not included

| Not there | Write |
|---|---|
| `peek`, `is_empty` | `q.priorities[0]`, `q.values[0]`, `q.len` |
| Replace the front | `replace(q.values[0], v)`, then `q.set_priority(0, p)` |
| Into a sorted vector | Reserve, then `push_reserved(q.remove_at(0))` in a loop |

## new {status=proposed group="Construction"}
```sig
static fn new() -> PriorityQueue<P, V>
```
Creates an empty queue that uses the default heap.

It never allocates. It is for hosted programs.

### Returns
An empty queue. The types come from the expected type.

### Cost
No allocation and no loan.

### Example
```nex
fn schedule() throws(AllocError) {
    var q: PriorityQueue<u64, u32> = PriorityQueue.new()
    q.push(30, 7)?
    q.push(10, 9)?
    print(q.values[0])       // 9
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BinaryHeap::new()` | `std::priority_queue<T> q;` | Both give the largest first. Nex gives the smallest first. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> PriorityQueue<P, V>
```
Creates an empty queue that takes its memory from `mem`.

It never allocates. The provider is stored in the value.

### Parameters
- `mem`: the provider for later requests.

### Returns
An empty queue.

### Cost
No allocation and no loan.

### Example
```nex
fn timers(mem: Allocator) -> PriorityQueue<u64, u32> {
    return PriorityQueue.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BinaryHeap::new_in(alloc)` (unstable) | a `priority_queue` over a `std::pmr::vector` | The provider is not part of the Nex type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the queue uses.

[ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The queue is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation and no loan.

### Example
```nex
fn sibling(q: PriorityQueue<u64, u32>) -> PriorityQueue<u64, u32> {
    return PriorityQueue.new_in(q.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| no stable accessor | no accessor on the adaptor | Nex returns a `Copy` handle. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of entries.

It is read-only.

### Returns
The entry count.

### Cost
No allocation and no loan.

### Example
```nex
fn drain_count(q: PriorityQueue<u64, u32>) {
    print(q.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.len()` | `q.size()` | `len` is read without a call. |

## capacity {status=proposed group="Capacity"}
```sig
capacity: usize
```
The number of entries the current block can hold.

It is read-only. `push_reserved` needs `len < capacity`.

### Returns
The capacity. The first allocation holds 8 and growth doubles it.

### Cost
No allocation and no loan.

### Example
```nex
fn has_room(q: PriorityQueue<u64, u32>) -> bool {
    return q.len < q.capacity
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.capacity()` | no equivalent | The C++ adaptor hides its container. |

## reserve {status=proposed group="Capacity"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Makes room for `additional` more entries.

### Parameters
- `additional`: entries beyond the current `len`.

### Errors
`AllocError`. The queue is unchanged.

### Cost
One block holds the entries, so growth succeeds or changes nothing. The time bound is not stated.

### Example
```nex
fn seed(edit q: PriorityQueue<u64, u32>, n: u32) throws(AllocError) {
    q.reserve(usize(n))?
    for i in 0..n {
        q.push_reserved(u64(i), i)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.try_reserve(n)?` | no equivalent | The C++ adaptor cannot reserve. |

## priorities[i] {status=proposed group="Reading"}
```sig
priorities[i]
```
Reads the priority at position `i`, which is never writable.

`priorities` is a place to index, not a view. `priorities[0]` is the smallest priority.

### Parameters
- `i`: a position below `len`.

### Returns
The priority. A non-`Copy` priority is borrowed.

### Traps
An index outside `len` traps, as other indexing does.

### Cost
The position read is direct. A borrowed priority is a loan on the queue.

### Example
```nex
fn next_due(q: PriorityQueue<u64, u32>, now: u64) -> bool {
    return q.len > 0 && q.priorities[0] <= now
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.peek()` | `q.top()` | Both of these give one element and not a position. |

## values[i] {status=proposed group="Reading"}
```sig
values[i]
```
Reads or writes the value at position `i`, writable when the queue is writable.

A change to a value cannot disturb the order. `values[0]` is the value of the front. A non-`Copy` value is borrowed by a plain `let`; to take it out use `pop` or `remove_at`.

### Parameters
- `i`: a position below `len`.

### Returns
The value.

### Traps
An index outside `len` traps.

### Cost
Direct access. A borrowed value is a loan on the queue.

### Example
```nex
fn peek(q: PriorityQueue<u64, u32>) {
    if q.len > 0 {
        print(q.values[0])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.peek_mut()` | no writable access | A Rust `peek_mut` can change the order and then repairs it. Nex values cannot. |

## push {status=proposed group="Modifying"}
```sig
edit fn push(take priority: P, take value: V) throws(AllocError)
```
Adds a value with its priority.

### Parameters
- `priority`: consumed.
- `value`: consumed.

### Errors
`AllocError`. Both arguments are consumed and the queue is unchanged.

### Cost
O(log n). It may grow the block. Entries can move, so positions other than 0 do not last.

### Example
```nex
fn after(edit q: PriorityQueue<u64, u32>, delay: u64, job: u32) throws(AllocError) {
    q.push(now() + delay, job)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.push(Reverse((p, v)))` | `q.push({p, v})` with `std::greater<>` | Nex keeps priority and value apart and needs no wrapper for smallest first. |

## push_reserved {status=proposed group="Modifying"}
```sig
edit fn push_reserved(take priority: P, take value: V)
```
Adds an entry without ever allocating.

Call `reserve` first.

### Parameters
- `priority`: consumed.
- `value`: consumed.

### Traps
When the queue is full.

### Cost
Never allocates and cannot fail.

### Example
```nex
fn pair(edit q: PriorityQueue<u64, u32>) throws(AllocError) {
    q.reserve(2)?
    q.push_reserved(1, 10)
    q.push_reserved(2, 20)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `push` after `reserve` | no equivalent | Nex names the precondition. |

## append {status=proposed group="Modifying"}
```sig
edit fn append(priorities: View<P>, values: View<V>) throws(AllocError)
```
Adds many entries at once from two views, all or nothing, when `P` and `V` are `Copy`.

`priorities[k]` belongs to `values[k]`.

### Parameters
- `priorities`: one priority for each value.
- `values`: the values, the same length as `priorities`.

### Errors
`AllocError`. Nothing is added.

### Traps
When the two lengths differ.

### Cost
Filling an empty queue is O(n). The bound for a non-empty queue is not stated.

### Example
```nex
fn load(edit q: PriorityQueue<u64, u32>, due: View<u64>, jobs: View<u32>) throws(AllocError) {
    q.append(due, jobs)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.extend(iter)` | `q.push_range(range)` | Nex takes two parallel views and adds all or none. |

## pop {status=proposed group="Modifying"}
```sig
edit fn pop() -> Option<V>
```
Removes the front entry and returns its value.

The priority is destroyed, so read `priorities[0]` first when you need it. Popping an owning value needs a `match` on a temporary to own its payload.

### Returns
`.some(value)` with the smallest priority, or `.none` when the queue is empty.

### Cost
O(log n). It does not fail.

### Example
```nex
fn run(edit q: PriorityQueue<u64, u32>) {
    for q.len > 0 {
        let due = q.priorities[0]
        match q.pop() {
            .some(job) => print(f"{due} {job}"),
            .none => return,
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.pop()` | `q.top()` then `q.pop()` | C++ `pop` returns nothing. |

## remove_at {status=proposed group="Modifying"}
```sig
edit fn remove_at(i: usize) -> V
```
Removes the entry at position `i` and returns its value.

Position 0 removes the front. Other positions change after the call.

### Parameters
- `i`: a position below `len`.

### Returns
The value of the removed entry. It is owned by the caller.

### Traps
When `i >= len`.

### Cost
O(log n).

### Example
```nex
fn cancel(edit q: PriorityQueue<u64, u32>, job: u32) {
    var i = q.len
    for i > 0 {
        i -= 1
        if q.values[i] == job {
            _ = q.remove_at(i)
            return
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `retain` for a filter | no equivalent | Neither standard heap removes by position. |

## set_priority {status=proposed group="Modifying"}
```sig
edit fn set_priority(i: usize, take priority: P)
```
Changes the priority of the entry at position `i` and restores the order.

The entry may move to another position, including 0.

### Parameters
- `i`: a position below `len`.
- `priority`: the new priority, consumed.

### Traps
When `i >= len`.

### Cost
O(log n). Never allocates.

### Example
```nex
fn postpone_front(edit q: PriorityQueue<u64, u32>, by: u64) {
    if q.len > 0 {
        let due = q.priorities[0]
        q.set_priority(0, due + by)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `PeekMut` for the front only | no equivalent | Nex can change any entry by position. |

## clear {status=proposed group="Modifying"}
```sig
edit fn clear()
```
Removes and destroys every entry.

Whether the block is kept is not specified.

### Cost
It cannot fail.

### Example
```nex
fn reset(edit q: PriorityQueue<u64, u32>) {
    q.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `q.clear()` | `q = {};` | The C++ adaptor has no `clear`. |

## for p, v in q {status=proposed group="Iteration"}
```sig
for p, v in q { ... }
```
Visits every entry in position order, which is not priority order.

Only the first entry is known to be the smallest. The loop borrows the queue, so no push or pop is accepted inside it. Whether an `edit` form exists is not specified.

### Cost
No allocation.

### Example
```nex
fn count_late(q: PriorityQueue<u64, u32>, now: u64) -> usize {
    var late: usize = 0
    for due, _ in q {
        if due < now {
            late += 1
        }
    }
    return late
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for x in q.iter()` | no iteration | The Rust iteration order is also arbitrary. |
