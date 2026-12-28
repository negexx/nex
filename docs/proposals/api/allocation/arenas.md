# Arenas

**Status:** later, not designed · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

An arena hands out storage for a batch of values with one lifetime, such as records or compiler syntax nodes, and releases it all at once. The family is fixed arenas, dynamic arenas and scoped allocator lifetimes.

## Nex

No syntax is proposed. Arenas wait for a lifetime rule: `Allocator` is `Copy` and carries no origin, so no signature could stop an arena's handle from outliving the arena ([allocators](allocator.md#where-allocators-come-from)).

## Rust

```rust
// Third-party crate: bumpalo
use bumpalo::Bump;

fn demo() -> u64 {
    let arena = Bump::new();
    let a = arena.alloc(2u64);
    let b = arena.alloc(3u64);
    *a + *b  // references cannot outlive the arena
}
```

## C++23

```cpp
#include <array>
#include <cstddef>
#include <memory_resource>
#include <vector>

int demo() {
    std::array<std::byte, 1024> storage;
    std::pmr::monotonic_buffer_resource arena{storage.data(), storage.size()};
    std::pmr::vector<int> values{{2, 3}, &arena};
    return values[0] + values[1];  // nothing stops a pointer outliving the arena
}
```

## Design

- Memory is retained until reset. Every dependent view must end before reset.
- Reject owners that escape a local arena.
- Bulk memory release still needs a policy for resources that require destruction.
