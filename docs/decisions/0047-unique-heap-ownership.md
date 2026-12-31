# 0047. `Unique<T>` names single heap ownership

- Status: accepted by the owner on 30 December 2026. Not implemented
- Date: 2026-12-30
- Renames the proposed `Box<T>` of the [box proposal](../proposals/api/allocation/box.md)

## Context

The proposals call one heap value with one owner `Box<T>`. Shared and weak ownership are postponed ([Nex.md](../../Nex.md)). The owner wants a name that reads as one of that family.

## Decision

The type is `Unique<T>`: one value on the heap with one owner. A move transfers the value without copying it, and the owner releases it.

```text
let node = Unique(mem, value)?          // one allocation, failure is AllocError
struct Node { next: Option<Unique<Node>> }
```

This record decides the name only. The constructor shape above is a sketch, and the type is not designed. Shared and weak ownership stay postponed. `Shared<T>` and `Weak<T>` are the intended names, and whether there is a separate thread-safe type is not decided.

## Reasons

- `Unique`, `Shared` and `Weak` state the ownership, which is what a reader of Nex should see.
- `Box` says little to someone who does not know Rust.

## Alternatives

- **`Box<T>`:** familiar from Rust.
- **`Heap<T>`:** says where the value lives, and can be confused with the heap data structure.
- **`Owned<T>`:** every value in Nex already has an owner.

## Consequences

- `Unique` does not say that the value is on the heap, and every Nex value already has one owner. The constructor's allocator argument and `?` are what show the allocation.
- No code changes. A program can still declare its own `Box`.
