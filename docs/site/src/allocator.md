---
title: Allocator and AllocError
module: Allocation
status: partly
summary: The handle that names where storage comes from, and the error when a request fails.
order: 10
---
`Allocator` is a small `Copy` handle that names where storage comes from. A function that takes one lets its caller choose the storage of a new owner. The owner keeps the handle and uses it to grow and to release.

`AllocError` is the error of an operation that could not get storage. `nex check` knows both, and `nex build` compiles them ([ADR 0050](../../decisions/0050-vec-and-allocator-lowering.md)). The only provider that a Nex program can get is the process heap, from `Allocator.heap()`.

ADR 0034 accepts that every growable container in `alloc` stores its provider in the value. The type, `heap()` and the provider of a `Vec` are built. Scoped allocators and providers written in Nex are not. [Vec](vec.html), [Box](box.html) and [Pool](pool.html) use it.

## Guarantees

- A provider is stored in the value, not in the type. `Vec<u8>` is one type for every provider.
- Every provider today lasts for the whole process, so every handle outlives every container. It is made by the runtime or by the test harness of the compiler.
- Nex code can copy and pass an `Allocator`. It cannot make one.
- Moving an owner moves its handle with its block. Only `new_in` and `clone` name a provider. There is no fallback to another heap.
- The descriptor and context must outlive every usable handle and block.
- The layout is private. An `Allocator` is a plain pointer to a provider of two functions, `allocate` and `release`.
- An `Allocator` is not a type argument of `Vec`, `View`, `ViewMut` or a user generic (NX0602). It is one of `Option` and `Result`.
- A signature whose result holds an owner and that has two or more `Allocator` parameters says with `from` which one it is from (NX0206). The clause changes nothing for callers.

## Where allocators come from

`Allocator.heap()` comes from the runtime. The tests of the compiler also have counting and failure-injection providers, written in C++, which they pass as `Allocator` arguments to the function under test. A Nex program or a C host has no way to make or pass one.

User-defined providers, stack contexts and arenas wait for a lifetime rule. `Allocator` is `Copy` and carries no origin, so no signature could stop such a handle from outliving its state. See [arenas](arenas.html).

## Why the value and not the type

A function such as `inspect(edit packet: Vec<u8>)` then accepts every provider, a test can switch providers against the same compiled function, and owning signatures work before specialization. A type parameter alone would not prove that the allocator's backing state lives long enough.

A stored plain handle costs one more word than a type parameter: a 32 byte header against 24, about 7.6 MiB per million vectors even when empty. A provider call is indirect at growth and release. ADR 0034 records that C++ stand-ins showed no consistent cost, and that generated Nex is not measured.

A reserved write must not load the provider, and the lowering must let the backend see that a provider call cannot change the locals a loop depends on.

## Failure behaviour

A failed request is a value, not a trap. It arrives as `.err(AllocError)`, the owner that asked is unchanged, and the caller handles it with `?`, `catch`, `match` or `_ =`. Ignoring the result is rejected (NX0501).

```nex fails=NX0501
fn f(edit b: Vec<u8>) {
    b.push(1)
}
```

## heap {status=checks group="Construction"}
```sig
static fn heap() -> Allocator
```
Returns the process heap provider.

It is the only constructor of `Allocator` in Nex. `Vec.new()` uses it, and so is `Pool.new()` designed to. It is for hosted programs. A freestanding mode waits for a later ruling.

### Returns
A handle to the heap provider supplied by the runtime.

### Cost
The design does not specify a cost. The provider lasts for the whole process, so the handle can be kept anywhere.

### Example
```nex check
fn fresh() -> Vec<u8> {
    return Vec.new_in(Allocator.heap())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::alloc::Global` (nightly) | `std::pmr::new_delete_resource()` | Nex has no user-written provider yet. |

## AllocError {status=checks group="Errors"}
```sig
enum AllocError
```
Reports that storage could not be provided.

`AllocError` is a payload-free enum, so it is `Copy`. It needs no import and belongs to the `alloc` layer of a hosted program. No case name is given in the reference: the corpus matches it with `_`. `reserve`, `push`, `insert`, `extend` and `clone` on [Vec](vec.html) return it, for failed allocation and for a reserve beyond addressable capacity.

### Cost
The reference does not specify its size. It carries no payload.

### Example
```nex check
fn add(edit b: Vec<u8>) -> bool {
    return match b.push(1) {
        .ok() => true,
        .err(_) => false,
    }
}
```

Propagating it needs a function that throws it:

```nex check
fn add_two(edit b: Vec<u8>) throws(AllocError) {
    b.push(1)?
    b.push(2)?
}
```

```nex fails=NX0502
fn add(edit b: Vec<u8>) {
    b.push(1)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::collections::TryReserveError` | `std::bad_alloc` | C++ throws. Nex returns a value that must be handled. |

## allocate {status=proposed group="Provider operations (private)"}
```sig
allocate(bytes, align)
```
The provider operation that returns aligned storage or fails.

It is private. Nex code cannot call it or implement it. The parameter and result types are not specified.

### Parameters
- `bytes`: how much storage.
- `align`: the required alignment.

### Errors
It can fail. The container reports that as `AllocError`.

### Cost
The design does not specify one. A request is never of 0 bytes and its alignment is at most 16. A provider may round a block up, but it must accept the requested size at release.

### Example
```nex
# fn f(edit v: Vec<u8>) throws(AllocError) {
v.reserve(64)?     // the container calls the provider
# }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Allocator::allocate` (nightly) | `std::pmr::memory_resource::allocate` | Both are public and can be implemented by a program. |

## grow {status=proposed group="Provider operations (private)"}
```sig
grow(block, live, old, new, align)
```
The provider operation that enlarges a block, in place or by moving it.

It is not part of the provider today: a `Vec` allocates a new block, copies and releases the old one ([ADR 0050](../../decisions/0050-vec-and-allocator-lowering.md)). It may be added later. As designed, it keeps the live bytes and leaves the old block untouched on failure.

### Parameters
- `block`: the current storage.
- `live`: the bytes that must survive.
- `old`, `new`: the old and requested sizes.
- `align`: the alignment.

### Errors
It can fail. The old block stays owned and unchanged.

### Cost
Moving copies the live bytes. No element cleanup runs.

### Example
```nex
# fn f(edit v: Vec<u8>) throws(AllocError) {
v.reserve(v.len)?        // a full vector asks the provider for a larger block
# }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Allocator::grow` (nightly) | No equivalent in `memory_resource` | C++ allocates a new block and the container copies. |

## release {status=proposed group="Provider operations (private)"}
```sig
release(block, bytes, align)
```
The provider operation that returns a block.

The size and alignment are the ones that were allocated. A container releases through the provider it stores. It is private and not callable from Nex.

### Parameters
- `block`: the storage.
- `bytes`: the last requested size.
- `align`: the alignment.

### Cost
The design does not specify one. Cleanup of an owner runs it once.

### Example
```nex
fn done(take v: Vec<u8>) {
}   // the block is released through the provider the vector stores
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Allocator::deallocate` (nightly) | `std::pmr::memory_resource::deallocate` | All require the allocation's size and alignment. |
