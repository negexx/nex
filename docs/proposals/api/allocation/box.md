# Box

[ADR 0047](../../../decisions/0047-unique-heap-ownership.md) names this type `Unique<T>`. [ADR 0049](../../../decisions/0049-scoped-allocators-tied-owners.md) gives it `Unique.new(value)` and `Unique.new_in(mem, value)`. The rest of this page is still a proposal.

**Status:** prototype hypothesis, not built · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

`Box<T>` is unique heap ownership of one value. A moved handle preserves the allocation.

## Nex

Not designed beyond the constructor shape in the [feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md). A sketch:

```text
let node = Box(mem, value)?     // one allocation, failure is AllocError
```

## Rust

```rust
struct Node {
    value: u64,
    next: Option<Box<Node>>,
}

fn pair() -> Box<Node> {
    let tail = Box::new(Node { value: 2, next: None });
    Box::new(Node { value: 1, next: Some(tail) })  // aborts when memory runs out
}
```

## C++23

```cpp
#include <cstdint>
#include <memory>

struct Node {
    std::uint64_t value;
    std::unique_ptr<Node> next;
};

std::unique_ptr<Node> pair() {
    auto tail = std::make_unique<Node>(2, nullptr);
    return std::make_unique<Node>(1, std::move(tail));  // throws std::bad_alloc
}
```

## Design

- Constructors preserve allocation failure and allocator identity. The provider is stored as in every container ([allocators](allocator.md)).
- One allocation where storage is needed.
- Tests must exercise recursive ownership and cleanup depth.
