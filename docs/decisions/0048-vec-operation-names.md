# 0048. `Vec` operation names, `insert` and `remove`

- Status: accepted by the owner on 30 December 2026. Partly implemented: `push`, `reserve`, `extend`, `clone`, `insert` and `remove`, not `reserve_exact` or `copy_of`
- Date: 2026-12-30
- Amends the name `try_clone` in ruling 37 of [ADR 0021](0021-feature-audit-rulings.md), and the `try_` names of [Nex.md](../../Nex.md)

## Context

Every operation that can allocate is declared `throws(AllocError)`, so its call carries `?` or a `catch`. A `try_` prefix says the same thing twice. The [Vec design](../proposals/api/collections/vec.md) also left out insertion and removal in the middle.

## Decision

| Old name | New name |
|---|---|
| `try_push` | `push` |
| `try_extend` | `extend` |
| `try_reserve` | `reserve` |
| `try_reserve_exact` | `reserve_exact` |
| `try_clone` | `clone` |
| `try_from` | `copy_of` |

`from` is a keyword and cannot name a method, hence `copy_of`. `push_reserved` and `extend_reserved` keep their names: they never allocate, and trap when there is no room.

`Vec<T>` also has:

```text
edit fn insert(i: usize, take value: T) throws(AllocError)
edit fn remove(i: usize) -> T
```

- `insert` places the value before the element at `i` and keeps the order. `i == len` appends. It traps when `i > len`, before any allocation. On `AllocError` the vector is unchanged and the value has been consumed.
- `remove` returns the element at `i`, owned, and keeps the order. It traps when `i >= len`. It never allocates.
- Both need exclusive access, so every view of the vector must be dead.

## Reasons

- `?` and `catch` already show that a call can fail.
- Ordered insertion and removal are everyday work, and hand-written versions are error-prone with owned elements.

## Alternatives

- **Keep `try_`:** visible even where the result is bound to a `match`.
- **Leave insertion and removal out:** a smaller first surface.

## Consequences

- `reserve`, `push` and `clone` can fail here and abort in Rust's methods of the same name.
- The compiler's `try_reserve` and `try_push` on `Buffer` are renamed with the `Buffer` to `Vec` rename of [ADR 0034](0034-vec-and-stored-allocator.md).
- `insert` and `remove` move every later element.
