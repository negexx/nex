---
title: Box<T>
module: Allocation
status: proposed
summary: Unique heap ownership of one value.
order: 20
---
`Box<T>` owns one value on the heap. A moved handle preserves the allocation, so moving the box does not move the value.

It is a prototype hypothesis that is not built and not designed beyond the shape of its constructor. `nex check` rejects the name with NX0301. The reference also uses `Box<T>` in examples as a struct that a program declares itself. That is not this type.

Use an owned value or a field when the value can live inline. A box is for a value that must have its own allocation, such as a link in a recursive structure.

## Guarantees

- The box is the only owner of the value.
- Constructors preserve allocation failure and allocator identity. The provider is stored as in every container (see [Allocator](allocator.html)).
- One allocation where storage is needed.
- The proposed cleanup order: destroy the owned value, then release its allocation. A move of the box transfers both duties.
- The ownership proposal mentions an operation that moves the value out and releases only the storage. It has no name or signature.

## What is not specified

Access to the value, borrowing, whether the box can be empty, cloning, zero-sized values and any method are not specified.

The reference rejects a struct that contains itself by value and allows containment through a `Buffer<T>` or a view. It says nothing about `Box`. The design asks for tests of recursive ownership and cleanup depth, so a deep chain of boxes is a known concern with no stated limit.

## Box {status=proposed group="Construction"}
```sig
Box(mem, value)
```
Allocates storage from `mem` and moves `value` into it.

This is a sketch, not a signature. The result is used with `?`, so failure is `AllocError`. The types of the parameters and whether `value` is consumed on failure are not specified.

### Parameters
- `mem`: the allocator that provides and later releases the storage.
- `value`: the value to own.

### Returns
A `Box<T>`.

### Errors
`AllocError` when the allocation fails.

### Cost
One allocation where storage is needed.

### Example
```nex
fn wrap(mem: Allocator, value: u64) -> Box<u64> throws(AllocError) {
    let node = Box(mem, value)?
    return node
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Box::new(value)` | `std::make_unique<T>(value)` | Rust aborts when memory runs out and C++ throws `std::bad_alloc`. The Nex sketch returns an error and takes the allocator. |
