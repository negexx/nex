# Allocators

**Status:** proposed, not built · **Rating:** P1 ([#124, explicit allocator parameters](../../../language/feature-review.md#124-explicit-allocator-parameters-p1))) · **Decided:** every container stores its provider in the value ([ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md)). Nothing here binds the project unless an accepted decision record says so.

## What it is

`Allocator` is a small `Copy` handle that names where storage comes from. A function that takes one lets its caller choose the storage of a new owner. The owner keeps the handle and uses it to grow and to release.

## Nex

```nex
fn archive(packet: View<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {
    var out: Vec<u8> = Vec.new_in(mem)
    out.try_reserve_exact(packet.len)?
    out.extend_reserved(packet)
    return out
}
```

## Rust

```rust
// Vec<T, A> and new_in need nightly Rust.
#![feature(allocator_api)]
use std::alloc::Allocator;
use std::collections::TryReserveError;

fn archive<A: Allocator>(packet: &[u8], mem: A) -> Result<Vec<u8, A>, TryReserveError> {
    let mut out = Vec::new_in(mem);
    out.try_reserve_exact(packet.len())?;
    out.extend_from_slice(packet);
    Ok(out)
}
```

## C++23

```cpp
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

std::pmr::vector<std::uint8_t> archive(std::span<const std::uint8_t> packet,
                                       std::pmr::memory_resource* mem) {
    std::pmr::vector<std::uint8_t> out{mem};
    out.assign(packet.begin(), packet.end());
    return out;
}
```

## Design

### Where allocators come from

Slice 12 has only process-lifetime providers, created outside Nex:

- `Allocator.heap()`, supplied by the runtime.
- Counting and failure-injection providers, created by the test harness. The interpreter's test driver passes them as `Allocator` arguments to the function under test, as in `archive(packet, mem)`. How a native test host creates and passes one is open and must be settled before the native tests.

Every handle therefore outlives every vector, which meets the [prototype restriction](../../../../Nex.md#memory-allocation-and-libraries). Nex code can copy and pass an `Allocator` but cannot make one. User-defined providers, stack contexts and arenas wait for a lifetime rule: `Allocator` is `Copy` and carries no origin, so no signature could stop such a handle from outliving its state.

A provider needs three private operations:

| Operation | Requirement |
|---|---|
| `allocate(bytes, align)` | Aligned storage or failure |
| `grow(block, live, old, new, align)` | In place or moved, keeping the live bytes. On failure the old block is untouched |
| `release(block, bytes, align)` | The size and alignment that were allocated |

### Why store the allocator

There are two separate choices. The first is part of the API: whether the provider is in the type. The second is private layout: where a stored provider lives.

#### In the value, not in the type

Keep the provider out of the type. `inspect(edit packet: Vec<u8>)` then accepts every provider, a test can switch providers against the same compiled function, and owning signatures work before [native specialization](../../../specs/2026-12-12-nex-master-plan.md#13-specialization-and-bounded-constant-evaluation). With an allocator type parameter, an owning API that accepts a second provider must carry `A` or erase it. A type parameter alone also cannot prove the lifetime of an allocator's backing state.

The usual argument for the type parameter is size: 24 bytes against 32. Two stored layouts below are also 24 bytes, so size does not force that choice.

#### Where the stored provider lives

The [layout benchmark](../../../../bench/buffer/layout_bench.cpp) builds the same `u32` vector with each layout on the same heap. `run_layout.ps1` builds and runs it, and [the raw rows](../../../../bench/buffer/layout.csv) are kept.

| Layout | How it finds the provider | Header | Private bytes per vector, empty / 4 elements |
|---|---|---:|---:|
| Type parameter | It is in the type | 24 | 24.1 / 58.6 |
| **Handle** | Pointer in the header | 32 | 32.1 / 66.6 |
| Handle, null means heap | Same, with a direct call for the default | 32 | 32.1 / 66.6 |
| Block prefix, 8 bytes | In front of the elements. In the data pointer while there is no block | 24 | 24.1 / 58.6 |
| Block prefix, 16 bytes | Same, keeping 16-byte element alignment | 24 | 24.1 / 75.7 |
| Packed id | 8-bit registry id in the top byte of the capacity | 24 | 24.1 / 58.6 |

Times are medians of 12 launch medians in nanoseconds. Growth and create rows include releasing the memory.

| Workload, unit | Type parameter | Handle | Null heap | Prefix 8 | Prefix 16 | Packed |
|---|---:|---:|---:|---:|---:|---:|
| Grow from empty to 16, per push | 6.28 | 6.52 | 6.49 | 7.77 | 6.82 | 6.09 |
| Grow from empty to 4,096, per push | 0.787 | 0.739 | 0.553 | 0.598 | 0.680 | 0.586 |
| Reserved writes, local bound, per push | 0.064 | 0.064 | 0.063 | 0.109 | 0.106 | 0.062 |
| Reserved writes, captured bound, per push | 0.060 | 0.569 | 0.527 | 0.316 | 0.579 | 0.268 |
| Create 16,384 empty, per vector | 1.31 | 2.17 | 2.35 | 1.86 | 2.44 | 1.50 |
| Create 16,384 of 4, per vector | 48.0 | 48.5 | 47.4 | 48.9 | 59.3 | 48.9 |
| Sum lengths of 1,048,576, per vector | 1.49 | 2.04 | 1.83 | 1.43 | 1.53 | 1.34 |
| Sum elements of 1,048,576 × 4, per vector | 10.2 | 10.8 | 9.0 | 9.1 | 13.1 | 9.3 |

Run on 28 December 2026: AMD Ryzen 5 5500U, Windows x64, Clang 23.1.7, `-std=c++23 -O3 -march=x86-64-v3 -DNDEBUG`, pinned to one logical CPU at high priority, started after the machine was idle. Launch order was rotated. Even so, one row can differ by 2× between launches, so only differences that hold within most launches are used below. An earlier run of this benchmark under another program's load was discarded.

**What holds**

- Scanning a million vector headers was faster with prefix-8 and packed than with the handle in all 12 launches. This is the cost of the fourth word. It did not show in 1,024 headers that fit in cache.
- Reserved writes with a local bound were the same for the handle, packed and type-parameter layouts. Prefix-8 was slower in all 12 launches. Misaligned vector stores are a likely cause, not a verified one.
- The 16-byte prefix costs 17 more bytes for each four-element vector.
- With the bound read through the closure, only the type-parameter loop vectorized (`-Rpass=loop-vectorize`). The compiler cannot see that an unknown provider leaves the bound alone.
- Growth showed no consistent cost of indirect calls. The type parameter, which calls the heap directly, was not the fastest at 4,096 pushes, so heap behaviour dominates these rows. A heap check has no demonstrated benefit.

This measures C++ stand-ins on one machine and one heap. It does not measure native Nex.

#### Choice

**Prototype the plain handle, and keep the layout private.** No signature above exposes it, so it can change later without breaking source. The handle is the simplest layout, has no limit on the number of providers, and with a local bound writes reserved space as fast as the type parameter.

| Alternative | What it would buy | Why not now |
|---|---|---|
| Packed id | 24 bytes with no extra block bytes | At most 256 live providers, which is too few for one per arena. Registration becomes shared state, and zero-sized elements need another place for their capacity |
| Block prefix | 24 bytes with no provider limit | Slower reserved writes or larger small blocks. Over-aligned and zero-sized elements, and empty views, need special cases |

Packed id is the candidate to revisit while the only providers are the process-lifetime ones. Decide again with generated Nex and a program that holds very many vectors, the evidence [the design overview](../../../../Nex.md) asks for, and before user-defined providers are designed.

Prototype a private pointer to a stable provider descriptor with a context, a constant `max_bytes`, and allocate, grow and release operations. Store it even in an empty vector. The descriptor and context must outlive every usable handle and block, which [process-lifetime providers](#where-allocators-come-from) guarantee. Moving an owner transfers its handle with its block. Moving a child into a different vector preserves the child's provider. Only an explicit clone selects new providers. Never fall back to another heap.

Keep dispatch confined to growth and release: a reserved write never loads the provider. The lowering must also let the native backend see that a provider call cannot change locals the loop depends on. Otherwise a reserved loop after `try_reserve` can lose vectorization, as the captured-bound row shows.
