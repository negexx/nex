# 0050. `Vec` and `Allocator` in the checker and the backends

- Status: partly refused by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (32-byte stored-provider `Vec` layout, `Allocator` type-argument bans, and `from` on owner-returning functions refused/superseded by 24-byte `Vec<T, view A = Heap>`; the growth schedule, traps, and `Vec` operations stay accepted). Previously accepted by the owner on 30 December 2026. Implemented
- Date: 2026-12-30
- Amends: [ADR 0025](0025-ir-form-and-interpreter.md) (growth in the interpreter), [ADR 0028](0028-native-code.md) (`Vec` layout, drop functions, the unsupported list), [ADR 0029](0029-native-runtime.md) (runtime functions)
- Follows: [ADR 0034](0034-vec-and-stored-allocator.md), [ADR 0048](0048-vec-operation-names.md), [ADR 0049](0049-scoped-allocators-tied-owners.md) (its three signature rules only)

## Context

Step 2 makes `Vec` usable: constructors and operations in the checker, IR, interpreter, native backend and runtime. Today no source program can construct a `Vec`, and the native backend refuses it.

## Decision

### The owner's choices

The owner accepted each recommendation.

| # | Question | Recommendation | Reason |
|---|---|---|---|
| O2 | Is an `Allocator` result, alone or in `Option` or `Result`, one that `from` may describe? | Yes | ADR 0049 writes `fn allocator() -> Allocator from self` |
| O3 | Is `Vec<S>` refused when `S` holds an `Allocator`? | Refuse (NX0602) a type argument that is `Copy` and holds an `Allocator` at any depth. Allow one that is not `Copy`, such as `Vec<Vec<u8>>` | The reading of "also inside a `Copy` type" that keeps nested vectors |
| O4 | What do `insert` and `remove` out of range report? | The existing index trap | The same mistake |
| O5 | `Allocator` becomes a prelude name, so a program's own `Allocator` meets the name rules | Accept | No corpus program uses the name |
| O6 | May `from` name a `take` parameter that is an owner? | Yes. For views it stays refused | The result can carry that owner's provider |
| O7 | Does the first growth have a minimum size? | No minimum in this step | The [design](../proposals/api/collections/vec.md) proposes 8, 4 or 1 slots by element size, which is not a decision. The schedule is private and can change later |

### Checker

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 1 | Generic built-in statics | A static of a built-in type answers with a signature that has `T`, solved from the expected type or an alias. Nothing to fix `T` is NX0405 | A special case for each type |
| 2 | Instances | A built-in static is not a generic instance: it has no body | Recording it and filtering it in each reader |
| 3 | Member table | A static result may have an element, and a parameter may be `View<T>` | A second table |
| 4 | `clone` and `extend` on elements that are not `Copy` | The same code as `get` (NX0401), naming the operation | A new code |
| 5 | `Allocator` | Its own type: `Copy`, no cleanup, lends no storage, not printable or comparable, not allowed in a C export | A struct, which would show a layout |
| 6 | `from` on a result that holds an owner | Checked in the signature only. It may name `static`, `self` or a parameter whose type is or holds an `Allocator`, an owner or a type parameter. Anything else is NX0206 | |
| 7 | What that clause does | Nothing to callers: no loan, no comparison in conformance, not printed in the checked interface. A result that also holds a view keeps the view rules | Storing it, which would need flow analysis. The later tie rule adds it |
| 8 | Two providers | With such a result, two or more `Allocator` parameters and no `from` is NX0206. One is implied | |
| 9 | What holds an owner | `Vec`, `String`, and a struct, enum, array, `Option` or `Result` that holds one or an `Allocator`. Not `File` | |
| 10 | Type arguments | `Allocator` is NX0602 as an argument of `Vec`, `View`, `ViewMut` or a user generic, written or inferred. It is allowed directly in `Option` and `Result` | |
| 11 | Diagnostic codes | No new code. The rows of NX0206, NX0405 and NX0602 are widened, and NX1002 no longer names `Vec` | |

### Layout, provider and growth

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 12 | `Vec` layout | 32 bytes, align 8: data, length, capacity, provider. Private. The first two words are those of a view | The provider in front of the block (ADR 0034) |
| 13 | Provider descriptor | Two functions, `allocate` and `release`, each given size and alignment. Null means failure. A request is never of 0 bytes, and the alignment is at most 16. Internal, not a stable ABI | A `grow` function, which can be added while it is internal. `max_bytes`, which ADR 0049 keeps out |
| 14 | Heap provider | One static descriptor over `HeapAlloc` and `HeapFree` | The C runtime's `malloc` |
| 15 | Growing | Allocate, copy, release the old block, then publish. A failure changes nothing | Growing in place |
| 16 | Schedule | The limit is the largest `isize` divided by the element stride. Past it: `AllocError` and no request. Room enough: no request. Otherwise one request for the larger of what is needed and twice the capacity, capped at the limit, with no smaller retry. `clone` asks for exactly the length, or nothing | Exact growth, as the interpreter does now, which copies quadratically |
| 17 | One source for it | A constexpr header used by the runtime, the test runtime and the interpreter | Two copies held together by a test |
| 18 | Elements of size zero | No provider call, no data pointer, the capacity still counted | A dangling pointer |

### IR and cleanup

| # | Question | Ruling |
|---|---|---|
| 19 | IR type | `allocator`, one pointer, no cleanup |
| 20 | Built-ins | `allocator_heap`, `vec_new`, `vec_allocator`, `vec_clone`, `vec_insert`, `vec_remove`, `vec_extend`, `vec_pop` beside the present four. `Vec.new()` is `allocator_heap` then `vec_new` |
| 21 | Traps | `insert` past the length, before any allocation, and `remove` out of range. A failed `push` or `insert` cleans up the value it took |
| 22 | Verifier | The exact argument count and types of each built-in. `clone` and `extend` need an element with no cleanup |
| 23 | Drop | One internal function for each `Vec` type: clean the elements from the last to the first, then release through the vector's own provider. `clear` runs the same loop and keeps the block. Very deep nesting can overflow the stack |
| 24 | LLVM attributes | None added. Whether a provider call stops vectorization is not measured |

### Tests

| # | Question | Ruling |
|---|---|---|
| 25 | Events | The interpreter and native code record each allocation and release with its block, provider, size and alignment. A `Vec` with no block records none |
| 26 | Providers of the harness | The scripted runtime has a heap provider and two more, built in C++. A header before each block is checked at release, and a list says which requests fail |
| 27 | Passing them | As ordinary `Allocator` arguments through the private calling convention, not `@export(C)` |

## Reasons

- The checker extends the inference and `from` checks it has, so no edit in `compiler/analysis/flow` is expected.
- Growth and release do not depend on the element type, so they live in the runtime. The backend emits only what does.

## Consequences

- The event format of the interpreter tests changes.
- `compiler/analysis/flow` is not expected to change. If it must, the work stops and says so.
- Nothing about speed is claimed.

## Clarifications from the design review

Added on 30 December 2026, after acceptance and before any code. They say how the accepted rulings apply.

- Row 10: a type argument of `Vec`, `View`, `ViewMut` or a user generic is refused when it is `Allocator`, or is `Copy` and holds one at any depth. A view made by slicing is one of the inferred cases.
- Row 8: a bare `Allocator` result counts. Any written `from` satisfies the rule, since it is the whole list ([ADR 0049](0049-scoped-allocators-tied-owners.md)). This corrects a sentence of the spec.
- Row 17: the interpreter takes element stride and alignment from `ir::Layouts`, which replaces the unpadded size of ADR 0025.
- Rows 16 and 18: for elements of size zero the limit is the largest `usize`. Doubling saturates. Release tests for a missing block, not for a capacity of 0.
