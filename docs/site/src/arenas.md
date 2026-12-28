---
title: Arenas
module: Allocation
status: later
summary: Storage for a batch of values with one lifetime, released all at once.
order: 40
---
An arena hands out storage for a batch of values with one lifetime, such as records or compiler syntax nodes, and releases it all at once. The family is fixed arenas, dynamic arenas and scoped allocator lifetimes.

Arenas are later work. No type, method or syntax is designed, so this page has no member entries.

## Why they wait

[`Allocator`](allocator.html) is `Copy` and carries no origin. No signature could stop an arena's handle from outliving the arena. A lifetime rule is needed first. Until then, slice 12 has only providers that last for the whole process.

## Intended rules

- Memory is retained until reset.
- Every dependent view must end before reset.
- Owners that escape a local arena are rejected.
- Releasing memory in bulk still needs a policy for values that require destruction.

Reclaiming a whole arena does not by itself close files, release locks or unregister callbacks. A scoped arena needs a rule for such owners before it admits them.

## Cost and failure

Memory retained until reset is the stated cost. Allocation behaviour, growth, failure and alignment are not specified.

## What to use now

Caller-provided storage, such as an array lent as `edit ViewMut<T>`, suits bounded temporary output. A [Vec](vec.html) that is reserved once and cleared between batches keeps its capacity. Both are proposed or partly built, as their pages say.

## In Rust and C++

| Rust | C++23 | Difference |
|---|---|---|
| `bumpalo::Bump` (third-party) | `std::pmr::monotonic_buffer_resource` | Rust ties references to the arena's lifetime. C++ lets a pointer outlive it. Nex has no design yet. |
