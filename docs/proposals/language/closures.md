# Closures

**Status:** proposed · **Rating:** P2 (#6) · **Decided:** design closures first once borrowing works ([ADR 0021](../../decisions/0021-feature-audit-rulings.md), ruling 38). Nothing is implemented; `nex check` rejects this syntax.

## What it is

A closure is a callable that captures locals. It follows the rules of a call: reading needs no mark, changing is `edit`, consuming is `take`. The same three words say what a closure captures and how often it can be called, so there is no new keyword and no new trait.

## Nex

```nex
fn apply(x: u64, op: fn(u64) -> u64) -> u64 {
    return op(x)
}

fn demo() -> u64 {
    let limit: u64 = 10
    return apply(5, x => x + limit)
}
```

## Rust

```rust
fn apply(x: u64, op: impl Fn(u64) -> u64) -> u64 {
    op(x)
}

fn demo() -> u64 {
    let limit: u64 = 10;
    apply(5, |x| x + limit)
}
```

## C++23

```cpp
#include <cstdint>

std::uint64_t apply(std::uint64_t x, auto op) {
    return op(x);
}

std::uint64_t demo() {
    std::uint64_t limit = 10;
    return apply(5, [&](std::uint64_t x) { return x + limit; });
}
```

## Design

### Writing one

```text
x => x > limit                       // one parameter
(a, b) => a.price.compare(b.price)   // two
() => print("done")                  // none
(edit item) => { item.count += 1 }   // a parameter it changes
[edit total] x => { total += x }     // changes a local
[take job] () => process(job)        // owns job
```

Parameter and result types come from the parameter that receives the closure. A closure bound to a `let` with no expected type writes them: `(x: u64) => x * 2`. `return`, `?` and `throw` inside a closure leave the closure, never the function around it.

### Captures

| The body | Written | The local afterwards |
|---|---|---|
| reads `x` | nothing | readable, not changeable while the closure lives |
| changes `x` | `[edit x]` | not usable while the closure lives |
| consumes `x`, or keeps it | `[take x]` | moved |

A body that changes or consumes a local that the list does not name is an error that says what to write. `Copy` values are copied by `take`. Different fields of one value can be captured separately (ruling 19). There is no `[=]`, `[&]`, `[]` or `[name = expr]`: bind a `let` first. The owner decided that the list names only `edit` and `take` captures.

### Function types

| Type | Calls | May capture |
|---|---|---|
| `fn(T) -> U` | any number, changes nothing | reads, `take` it only reads |
| `edit fn(T) -> U` | any number, one at a time | also `edit` |
| `take fn(T) -> U` | at most once | also consumption |

Each accepts the ones above it. A typed failure is part of the type: `fn(T) -> U throws(E)`. `CFn` stays the C function pointer and never takes a closure (rulings 43 and 45).

```text
fn count_if(items: View<u64>, keep: fn(u64) -> bool) -> usize
fn with_lock<R>(body: edit fn(edit T) -> R) -> R        // a method of Mutex<T>
```

A function with a function-typed parameter is compiled once for each closure passed, like a generic. There is no heap allocation and no indirect call.

### Lifetime

A closure holds borrows like any value that holds a view, so the existing loan rules apply.

- A closure passed to a parameter can be called during that call only, unless the parameter is `take`.
- A closure that leaves its creator (a new thread) must take everything it uses: `Thread.start` rejects borrowed captures.
- A closure cannot be returned or stored in a struct field in the first version, except through a generic type parameter.
- `take` captures are dropped with the closure. A `take fn` closure drops them when its call returns.

### Collections that take a closure

For example:

```text
// Nex (proposed)
var total: u64 = 0
orders.retain(o => o.paid)
for o in orders { total += o.amount }
counter.with_lock((edit n) => { n += total })
```

```rust
// Rust
let mut total = 0;
orders.retain(|o| o.paid);
for o in &orders { total += o.amount; }
*counter.lock().unwrap() += total;
```

```cpp
// C++23
std::uint64_t total = 0;
std::erase_if(orders, [](const Order& o) { return !o.paid; });
for (const Order& o : orders) total += o.amount;
{ std::scoped_lock lock(mutex); counter += total; }
```

`retain` and `sort_by` are not in the collection designs yet.

The owner decided that `retain` (on `Buffer`, `Deque`, `Map` and `Set`, keeping the order of what remains) and `sort_by` (on an editable view) join the collections. `sort_by` takes a function that returns an `Order`: `sort_by((a, b) => a.price.compare(b.price))`. `for_each` does not join, since a `for` loop does that. The collection designs do not have these yet, and their speed is not measured.

## Compared

| | Captures written | Several call kinds | Can dangle | Cost |
|---|---|---|---|---|
| Nex (proposed) | only `edit` and `take` | `fn`, `edit fn`, `take fn` | no | none when specialized |
| Rust | `move` for all, else inferred | `Fn`, `FnMut`, `FnOnce` | no | none with generics, a pointer with `dyn` |
| C++23 | always a list | one, by the call operator | yes | none, or `std::function` |
| Swift | inferred, `@escaping` on the type | one | no, reference counted | may allocate |
| Go | inferred, by reference | one | no, garbage collected | may allocate |
| Zig | no closures | | | |

Rust's traits were checked against current documentation; the rest is from memory.

## Left out of the first version

Returning closures, closures in struct fields, a shared-code form (`dyn fn`), trailing-closure syntax, recursion, generic closures, default parameters in closures and async closures. Each can be added without changing existing code.

## Open

1. Should a function-typed parameter specialize, as above, or call through a pointer?
2. Before approval, measure a specialized call against the loop written by hand, and the code size and build time of specialization against one shared indirect call in a large program.
