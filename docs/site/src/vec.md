---
title: Vec<T>
module: Collections
status: decided
summary: The accepted name for the growable, contiguous owner, with a stored allocator.
order: 20
---
`Vec<T>` is the growable, contiguous owner planned for slice 12. It owns its elements and storage and lends them as views. It is not `Copy` and has cleanup. The allocator is stored in the value, not in the type, so `Vec<u8>` is one type for every provider.

ADR 0034 accepts the name `Vec<T>`, the stored allocator and `fn allocator() -> Allocator`, with no permanent `Buffer` alias. The rename and the code are later work. The compiler, reference, corpus and interpreter still say [`Buffer<T>`](buffer.html), and `Vec` is rejected there with NX0301. The order is fixed: the rename comes first as its own change with no behaviour change, then the new operations.

`Buffer<T>` today has `len`, `get`, `clear`, `try_reserve`, `push_reserved` and `try_push`, plus indexing, ranges and view conversions. These carry over. Everything else on this page is a design proposal that no accepted decision binds, except `try_clone`, which ADR 0021 keeps.

Read a packet with `View<u8>`. Rewrite existing bytes with `edit ViewMut<u8>`. Append or remove with `edit Vec<u8>`. Keep the allocation with `take Vec<u8>`.

## Guarantees

- Only the slots `0..len` are initialized. Spare slots cannot be indexed or borrowed, and nothing sets `len` directly.
- Moving a vector moves its provider with its block. Moving a child into another vector keeps the child's provider.
- Elements cannot contain views, including through `Option` or aggregate fields.
- Indexing cannot move an owner out.
- A failed operation leaves the vector intact: the same provider, address, capacity, length, element values and ownership. The guarantee is per call. Earlier successful pushes remain after a later failure.
- Zero-sized elements never allocate.
- Relocation copies bytes. It runs no element cleanup and creates no second live owner.

## Naming rule

A `try_` operation may request memory and returns a typed error on failure. A `_reserved` write requires room and traps on misuse. `push` is one element and `extend` is a borrowed range.

## View invalidation

An `edit` call needs exclusive access even if it does nothing, fits in spare capacity or fails. A shared view may coexist with `try_clone`. An exclusive view prevents reading the owner.

| Operation | Access | With a live view |
|---|---|---|
| `len`, `capacity`, `allocator`, `get`, `v[i]`, `try_clone` | read | Allowed with a `View`. Rejected with a `ViewMut` |
| `try_push`, `try_extend`, `pop`, `truncate`, `clear` | edit | Rejected |
| `try_reserve`, `try_reserve_exact`, `push_reserved`, `extend_reserved` | edit | Rejected |

`v.try_push(v[0])?` is accepted for a `Copy` element in a nonempty vector, because the read finishes first. `v.try_extend(v[..])?` is rejected, because the source still borrows the vector during the edit. `allocator()` returns a value that holds no view, so it leaves no loan.

## Growth

The layout is private. The prototype is a pointer, a length, a capacity and the provider, 32 bytes on 64-bit with a plain handle.

The proposed algorithm keeps `len <= capacity <= limit`. A request that fits succeeds with no provider call, including a request for zero. For elements with a size, `limit` is the smaller of the largest `isize` and the provider's `max_bytes`, divided by the element stride. A request past `limit` returns `AllocError` before any provider call. Otherwise the target is:

- Exact (`try_reserve_exact`, a clone, or a bulk copy into zero capacity): `len + additional`.
- Amortized (`try_reserve` and other bulk copies): the larger of what is needed and twice the old capacity, limited by `limit`.
- Scalar push (`try_push`): as amortized, and for the first block of an element with a size at least eight slots for strides up to eight bytes, four up to 256 bytes and one beyond. So `try_reserve(1)` on an empty vector asks for one slot and `try_push` for eight.

The design asks for these cutoffs to be benchmarked before they are fixed, and to keep the factor private. A successful grow preserves the live bytes and retires the old block. A failed grow leaves it unchanged. Release uses the original provider, the alignment and the last requested size.

Repeating exact reservation before each push can turn a linear build into quadratic copying.

## Cleanup

Elements are cleaned up from the last to the first, then the block is released once through its provider. After `clear`, destruction releases only the retained block. To release a large block at once, assign a new empty vector. To keep the capacity, call `clear`.

A trap ends execution with no unwinding guarantee.

## Left out

The design defers middle insertion and removal, partial shrinking, inline storage, access to uninitialized slots and a user-defined clone protocol. There is no `set_len`. These have no member here:

| Not included | Write |
|---|---|
| `resize(n, v)` | Grow with `append_fill(v, count)`, shrink with `truncate(n)` |
| `swap_remove(i)` | `b.swap(i, b.len - 1)`, then `b.pop()` |
| `with_capacity` | `new`, then `try_reserve_exact` |
| `is_empty`, `first`, `last` | `len`, `get` |
| `shrink_to_fit` | Assign a new vector |
| `retain`, `drain` | Wait for closures or iterators |

`find`, `slice`, `swap` and `sort` are not declared on `Vec`. They come from the conversion to `View` or `ViewMut`, and none of them is specified yet. A later file operation, `read_reserved(edit dst: Vec<u8>)`, would read into spare capacity. It belongs to the file API and waits until zeroing shows up in a real program.

## new {status=proposed group="Construction"}
```sig
static fn new() -> Vec<T>
```
Creates an empty vector on the default heap without allocating.

`Vec.new()` means `Vec.new_in(Allocator.heap())`. Length and capacity are zero. The element type comes from the expected type, or through `?`. A bare `var v = Vec.new()` gives the checker nothing to fix `T`, and the design rejects it with NX0405. It is for hosted programs.

### Returns
An empty vector that owns no block.

### Cost
It allocates nothing, calls no provider and cannot fail.

### Example
```nex
fn collect(input: View<u8>, limit: u8) -> Vec<u8> throws(AllocError) {
    var hits: Vec<u8> = Vec.new()
    for i in 0..input.len {
        if input[i] >= limit {
            hits.try_push(input[i])?
        }
    }
    return hits
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Vec::new()` | `std::vector<T> v;` | All three start without elements. Rust and Nex promise no allocation. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> Vec<T>
```
Creates an empty vector that takes its storage from `mem`.

The vector keeps the handle and uses it to grow and to release. The handle is stored even while the vector is empty. There is no fallback to another heap.

### Parameters
- `mem`: the provider. See [Allocator](allocator.html).

### Returns
An empty vector.

### Cost
It allocates nothing, calls no provider and cannot fail.

### Example
```nex
fn archive(packet: View<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {
    var out: Vec<u8> = Vec.new_in(mem)
    out.try_reserve_exact(packet.len)?
    out.extend_reserved(packet)
    return out
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Vec::new_in(mem)` (nightly) | `std::pmr::vector<T> v{mem};` | Rust puts the allocator in the type. Nex keeps it in the value. |

## try_from {status=proposed group="Construction"}
```sig
static fn try_from(src: View<T>) -> Vec<T> throws(AllocError)
```
Creates a vector holding a copy of `src`.

It is shorthand for a new heap vector followed by `try_extend(src)`. `T` must be `Copy`. It is for hosted programs. With another provider, use `new_in` and then `try_extend`. The source is not changed or consumed.

### Parameters
- `src`: the elements to copy. It also fixes `T`.

### Returns
A new owner with the elements of `src`.

### Errors
`AllocError` when the block cannot be allocated.

### Cost
One allocation at most. It copies every element. The result holds no loan on `src`, because `T` cannot contain a view.

### Example
```nex
fn keep(packet: View<u8>) -> Vec<u8> throws(AllocError) {
    let saved = Vec.try_from(packet)?
    return saved
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `src.to_vec()` | `std::vector<T>(src.begin(), src.end())` | Nex returns the allocation failure. |

## len {status=proposed group="Reading"}
```sig
len: usize
```
The number of live elements.

It is read-only and written without parentheses. It checks today as [`Buffer.len`](buffer.html#len).

### Returns
The count of initialized elements.

### Cost
A read use. The result holds no loan.

### Example
```nex
fn is_empty(v: Vec<u8>) -> bool {
    return v.len == 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.len()` | `v.size()` | There is no `is_empty`. |

## capacity {status=proposed group="Reading"}
```sig
capacity: usize
```
The number of elements the current storage can hold.

It is read-only. `len <= capacity` always holds. A new vector has capacity zero. `Buffer` has no such member today.

### Returns
The slot count, live and spare.

### Cost
A read use. The result holds no loan.

### Example
```nex
fn spare(v: Vec<u8>) -> usize {
    return v.capacity - v.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.capacity()` | `v.capacity()` | Programs should rely only on the capacity an operation promises. |

## allocator {status=decided group="Reading"}
```sig
fn allocator() -> Allocator
```
Returns the provider this vector uses.

ADR 0034 accepts this member. It lets a function that holds only the vector build a sibling on the same provider, or release a large block with `v = Vec.new_in(v.allocator())`. `Allocator` is `Copy` and holds no view.

### Returns
The handle stored in the vector.

### Cost
A read use. It leaves no loan on the vector.

### Example
```nex
fn release(edit scratch: Vec<u8>) {
    scratch = Vec.new_in(scratch.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.allocator()` (nightly) | `v.get_allocator()` | Nex returns a small copy of the handle. |

## get {status=proposed group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when `i` is past the end.

`T` must be `Copy`. Arrays are never `Copy`, and no struct is until `@derive(Copy)` exists, so `Vec<[u8; 4]>` has no `get`. It checks today as [`Buffer.get`](buffer.html#get), which rejects a non-`Copy` element with NX0401.

### Parameters
- `i`: zero-based position.

### Returns
`.some(element)` when `i < len`, and `.none` otherwise.

### Cost
A read use, with no allocation.

### Example
```nex
fn kind(v: Vec<u8>) -> u8 {
    return match v.get(0) {
        .some(b) => b,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(i).copied()` | `i < v.size() ? std::optional(v[i]) : std::nullopt` | Neither Nex form traps. |

## v[i] {status=proposed group="Reading"}
```sig
v[i] -> T
```
Reads or assigns the element at `i`, and traps when `i` is past the end.

The design keeps the existing indexing. A non-`Copy` element cannot be moved out. A `let` borrow of an element is decided by ADR 0021 and is not implemented. Assigning to a slot evaluates the replacement before the old value is cleaned up. To take an owner out in place, use `replace(edit v[0], fresh)`, which the design describes and nothing implements. It checks today on [`Buffer`](buffer.html#b-i).

### Parameters
- `i`: a `usize`.

### Traps
Traps when `i >= len`. Spare slots cannot be reached.

### Cost
Indexing allocates nothing: a read is a read use and an assignment is an edit use.

### Example
```nex
fn bump(edit v: Vec<u32>) {
    if v.len > 0 {
        v[0] = v[0] + 1
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v[i]` | `v[i]` | Rust panics, C++ is undefined, Nex traps. |

## v[a..b] {status=proposed group="Reading"}
```sig
v[a..b], v[a..], v[..b], v[..]
```
Lends a part of the vector as a view, without copying.

The design keeps the existing ranges and view conversions. Only `0..len` can be reached. It also says a `ViewMut` method on a mutable vector borrows it exclusively, as in `v[2..].sort()`. No such method is specified yet. It checks today on [`Buffer`](buffer.html#b-a-b).

### Parameters
- `a`, `b`: half-open bounds as `usize`.

### Returns
A view whose origin is the vector.

### Traps
Traps unless `a <= b <= len`.

### Cost
Constant time. The view borrows the whole vector until its last use.

### Example
```nex
fn header(v: Vec<u8>) -> usize {
    if v.len < 4 {
        return 0
    }
    return v[..4].len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[a..b]` | `std::span(v).subspan(a, b - a)` | Nex rejects growth while the view is live. |

## try_reserve {status=proposed group="Capacity"}
```sig
edit fn try_reserve(additional: usize) throws(AllocError)
```
Ensures room for at least `additional` more elements.

The length stays fixed. Growth is amortized, so the capacity can exceed what was asked. For example, at length 6 and capacity 8, `try_reserve(3)` needs 9 slots and doubling could give 16. `Buffer` has this operation today with no growth promise.

### Parameters
- `additional`: elements beyond the current length, not a total.

### Errors
`AllocError`. The vector stays intact. A request past the limit fails before any provider call.

### Traps
The caller's own arithmetic, such as `try_reserve(n + 1)`, can trap before the method runs.

### Cost
At most one provider request and up to `len` elements relocated, and no request when the room is already there. This is an edit use.

### Example
```nex
fn frame(tag: u8, body: View<u8>, edit out: Vec<u8>) throws(AllocError) {
    out.try_reserve(body.len + 1)?
    out.push_reserved(tag)
    out.extend_reserved(body)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve(n)?` | `v.reserve(v.size() + n)` | C++ takes a total. |

## try_reserve_exact {status=proposed group="Capacity"}
```sig
edit fn try_reserve_exact(additional: usize) throws(AllocError)
```
Grows to exactly `len + additional` slots when more room is needed.

It uses the same additional count as `try_reserve`. It never shrinks. The allocator may round the physical block up. For length 6 and capacity 8, `try_reserve_exact(3)` requests 9 slots. Use it when the final size is known.

### Parameters
- `additional`: elements beyond the current length.

### Errors
`AllocError`, with the vector intact.

### Cost
At most one provider request and up to `len` elements relocated. Calling it before each push can make a build quadratic. An edit use.

### Example
```nex
fn copy_all(src: View<u8>, edit out: Vec<u8>) throws(AllocError) {
    out.try_reserve_exact(src.len)?
    out.extend_reserved(src)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve_exact(n)?` | `v.reserve(v.size() + n)` | C++ `reserve` may give more than asked and throws. |

## try_push {status=proposed group="Adding"}
```sig
edit fn try_push(take value: T) throws(AllocError)
```
Appends one element, growing if the vector is full.

The call consumes `value`. On failure it cleans the incoming value up once. It checks today as [`Buffer.try_push`](buffer.html#try_push). To keep the value on failure, call `try_reserve(1)` and then `push_reserved`.

### Parameters
- `value`: the element. A non-`Copy` value moves even when the call fails.

### Errors
`AllocError`, with the vector intact.

### Cost
Amortized constant time. One push may request storage and relocate every element. The first block has eight, four or one slots, by element stride. An edit use.

### Example
```nex
fn squares(n: u32, edit out: Vec<u32>) throws(AllocError) {
    for i in 0..n {
        out.try_push(i * i)?
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve(1)?; v.push(x)` | `v.push_back(x)` | Ordinary Nex growth returns a recoverable error. |

## push_reserved {status=proposed group="Adding"}
```sig
edit fn push_reserved(take value: T)
```
Stores one element into spare capacity and advances the length.

It never calls the provider. A fresh vector has no capacity, so it traps there. It checks today as [`Buffer.push_reserved`](buffer.html#push_reserved).

### Parameters
- `value`: the element. It moves in.

### Traps
Traps when the vector is full.

### Cost
Constant time, with no allocation. An edit use.

### Example
```nex
fn two(edit out: Vec<u8>) throws(AllocError) {
    out.try_reserve(2)?
    out.push_reserved(1)
    out.push_reserved(2)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.push(x)` after `try_reserve` | `v.push_back(x)` after `reserve` | Only Nex traps instead of reallocating. |

## try_extend {status=proposed group="Adding"}
```sig
edit fn try_extend(values: View<T>) throws(AllocError)
```
Appends a copy of every element of `values`.

`T` must be `Copy`. It reserves `values.len` once, then copies in order. It never clones or consumes the source. A view of the same vector as the source is rejected.

### Parameters
- `values`: the elements to append.

### Errors
`AllocError`. Both sequences stay intact and nothing is appended.

### Cost
At most one provider request, then a copy of `values.len` elements. An empty source needs no request. An edit use.

### Example
```nex
fn record(edit history: Vec<u8>, frame: View<u8>) throws(AllocError) {
    history.try_extend(frame)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve(s.len())?; v.extend_from_slice(s)` | `v.append_range(s)` | C++ does not check that the source is outside the vector. |

## extend_reserved {status=proposed group="Adding"}
```sig
edit fn extend_reserved(values: View<T>)
```
Appends `values` into spare capacity without asking for storage.

`T` must be `Copy`. The whole range is checked once, before the first write.

### Parameters
- `values`: the elements to append.

### Traps
Traps before writing anything when `values.len > capacity - len`.

### Cost
Copies `values.len` elements without a provider call, as an edit use.

### Example
```nex
fn append(edit out: Vec<u8>, body: View<u8>) throws(AllocError) {
    out.try_reserve(body.len)?
    out.extend_reserved(body)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.extend_from_slice(s)` | `v.append_range(s)` | Rust and C++ reallocate when there is not enough room. |

## pop {status=proposed group="Removing"}
```sig
edit fn pop() -> Option<T>
```
Transfers the last element out of the vector.

The vector no longer cleans up that slot. Capacity is kept. Taking a non-`Copy` payload out of the `Option` needs a pattern that moves it, which is decided by ADR 0021 and not implemented.

### Returns
`.some(element)` with ownership, or `.none` when the vector is empty.

### Cost
Takes constant time without a provider call, as an edit use.

### Example
```nex
fn last_or_zero(edit v: Vec<u8>) -> u8 {
    return match v.pop() {
        .some(b) => b,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.pop()` | `auto x = std::move(v.back()); v.pop_back();` | The C++ form needs a nonempty check first. |

## truncate {status=proposed group="Removing"}
```sig
edit fn truncate(len: usize)
```
Destroys the elements past `len` and keeps the capacity.

It destroys the suffix from the last to the first. When `len` is not less than the current length, nothing changes. It is useful for rolling back partial output.

### Parameters
- `len`: the new length at most.

### Cost
Linear in the number of removed elements, without a provider call. It is an edit use even when it changes nothing.

### Example
```nex
fn rollback(edit out: Vec<u8>, mark: usize) {
    out.truncate(mark)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.truncate(n)` | `if (n < v.size()) v.erase(v.begin() + n, v.end());` | C++ `resize(n)` would grow a shorter vector. |

## clear {status=proposed group="Removing"}
```sig
edit fn clear()
```
Destroys every element and keeps the block and provider for reuse.

It is `truncate(0)`. Elements are destroyed from the last to the first. It checks today as [`Buffer.clear`](buffer.html#clear). A view of the contents must be dead, even though the storage stays.

### Cost
Linear in the number of elements that need cleanup. No provider call and no typed failure.

### Example
```nex
fn reuse(edit scratch: Vec<u8>, frame: View<u8>) throws(AllocError) {
    scratch.clear()
    scratch.try_extend(frame)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.clear()` | `v.clear()` | All three keep the capacity. |

## try_clone {status=decided group="Copying"}
```sig
fn try_clone(mem: Allocator) -> Vec<T> throws(AllocError)
```
Builds an independent copy of the live elements, using `mem`.

ADR 0021 keeps `try_clone` when the elements can be cloned. The rules that follow are proposed. A legal `Copy` element is cloneable, `String` is, and `Vec<U>` is when `U` is. `Vec<File>.try_clone` is rejected even on an empty vector. A user method of the same name grants no copying rights. The signature of `String.try_clone` is not designed yet.

Only the initialized prefix is cloned. An empty clone keeps the handle and allocates nothing. For strings and nested vectors, children are cloned in index order with the same handle at every level.

### Parameters
- `mem`: the provider of the new owner and of its children.

### Returns
A new vector. Its spare capacity need not match the source.

### Errors
`AllocError`. The partial clone is discarded: the failed child, then the completed ones in reverse order, then the outer block. The source is preserved.

### Cost
One reservation for the prefix, plus the cost of each child. Plain elements are copied in bulk. A shared view of the source may stay live.

### Example
```nex
fn snapshot(v: Vec<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {
    return v.try_clone(mem)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.clone()` | `auto copy = v;` | Nex names the provider and the failure. |

## append_fill {status=later group="Deferred"}
```sig
append_fill(value, count)
```
Appends `count` copies of `value`, for a `Copy` element.

It is deferred until a workload justifies it. Its receiver, parameter types and result are not specified. It makes at most one request, and into an empty vector with no capacity it asks for exactly the size needed.

### Parameters
- `value`: the element to repeat.
- `count`: how many to append.

### Errors
`AllocError`, with nothing appended.

### Cost
At most one provider request.

### Example
```nex
fn pad(edit b: Vec<u8>) throws(AllocError) {
    b.append_fill(0, 4096)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.resize(v.len() + n, x)` | `v.insert(v.end(), n, x)` | The Nex form is not designed. |

## insert {status=later group="Deferred"}
```sig
insert(i, v)
```
Inserts an element at position `i`.

It is deferred. Its receiver and types are not specified. It moves `len - i` elements. A number used as an index does not follow its element after an insert, and nothing warns.

### Parameters
- `i`: the position.
- `v`: the element.

### Errors
`AllocError`, which consumes the value.

### Traps
Traps when `i > len`, before allocating.

### Cost
Linear in `len - i`, plus possible growth.

### Example
```nex
fn prefix(edit b: Vec<u8>) throws(AllocError) {
    b.insert(0, 0xFF)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.insert(i, x)` | `v.insert(v.begin() + i, x)` | Not available in Nex now. |

## remove {status=later group="Deferred"}
```sig
remove(i) -> T
```
Takes out the element at `i` and keeps the order of the rest.

It is deferred. It moves `len - i - 1` elements. An index held elsewhere then names a different element, and nothing warns.

### Parameters
- `i`: the position.

### Returns
The removed element.

### Traps
Traps when `i >= len`.

### Cost
Linear in `len - i - 1`.

### Example
```nex
fn drop_first(edit b: Vec<u8>) -> u8 {
    return b.remove(0)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.remove(i)` | `v.erase(v.begin() + i)` | C++ does not return the element. |

## remove_range {status=later group="Deferred"}
```sig
remove_range(a, b)
```
Destroys the elements in `a..b` and closes the gap once.

It is deferred. Its receiver, types and result are not specified.

### Parameters
- `a`, `b`: a half-open range.

### Traps
Traps unless `a <= b <= len`, before destroying anything.

### Cost
The removed elements are destroyed and the tail moves once.

### Example
```nex
fn cut_header(edit b: Vec<u8>) {
    b.remove_range(0, 4)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.drain(a..b)` | `v.erase(v.begin() + a, v.begin() + b)` | Nex has no iterator form. |
