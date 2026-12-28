---
title: Closures
module: Language
status: proposed
summary: A proposed callable that captures locals; nothing is built and `nex check` rejects the syntax.
order: 80
---
A closure is a callable that captures local variables. In the proposal it follows the rules of a call: reading needs no mark, changing is `edit` and consuming is `take`, so there is no new keyword and no new trait.

Closures are not in the first grammar. [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 38, only says they are the first delayed feature to design once borrowing works. Everything on this page comes from the [closure proposal](https://github.com/negexx/nex/blob/main/docs/proposals/language/closures.md) and binds nothing.

## Open questions

- Whether a function-typed parameter is specialized per closure or called through a pointer.
- Before approval, the cost of a specialized call against a hand-written loop, and code size and build time, have to be measured. Nothing is measured.

## Left out of the first version

Returning closures, closures in struct fields, a shared-code form (`dyn fn`), trailing-closure syntax, recursion, generic closures, default parameters in closures and async closures.

## closure expression {status=proposed group="Syntax"}
```sig
x => expr      (a, b) => expr      () => expr      (edit item) => { ... }
```
Writes a callable inline, with parameter and result types taken from the receiving parameter.

A closure bound to a `let` with no expected type writes the parameter types, as `(x: u64) => x * 2`. `return`, `?` and `throw` inside a closure leave the closure and not the enclosing function. The syntax does not parse today.

### Example
```nex
fn demo() -> u64 {
    let limit: u64 = 10
    return apply(5, x => x + limit)
}
```

```nex fails=NX0102
fn demo() {
    let double = (x: u64) => x * 2
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `\|x\| x + limit` | `[&](auto x) { return x + limit; }` | Nex lists only `edit` and `take` captures |

## capture list {status=proposed group="Syntax"}
```sig
[edit x, take y] params => body
```
Names the locals the closure changes or consumes; reading needs no entry.

| The body | Written | The local afterwards |
|---|---|---|
| Reads `x` | Nothing | Readable, not changeable while the closure lives |
| Changes `x` | `[edit x]` | Not usable while the closure lives |
| Consumes or keeps `x` | `[take x]` | Moved |

A body that changes or consumes a local the list does not name is an error that says what to write. `Copy` values are copied by `take`. Fields of one value can be captured separately. There is no `[=]`, `[&]`, `[]` or `[name = expr]`: bind a `let` first.

### Example
```nex
var total: u64 = 0
let add = [edit total] x => { total += x }
let run = [take job] () => process(job)
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `move` for all captures, else inferred | Always a list | A middle ground |

## function types {status=proposed group="Types"}
```sig
fn(T) -> U      edit fn(T) -> U      take fn(T) -> U      fn(T) -> U throws(E)
```
The type says how often the closure may be called and what it may capture.

| Type | Calls | May capture |
|---|---|---|
| `fn(T) -> U` | Any number, changes nothing | Reads, and `take` of what it only reads |
| `edit fn(T) -> U` | Any number, one at a time | Also `edit` |
| `take fn(T) -> U` | At most once | Also consumption |

Each type accepts the ones above it. A typed failure is part of the type. `CFn` stays the C function pointer and never takes a closure. A function with a function-typed parameter would be compiled once per closure passed, with no heap allocation and no indirect call.

### Example
```nex
fn count_if(items: View<u64>, keep: fn(u64) -> bool) -> usize
```

```nex fails=NX0102
fn apply(x: u64, op: fn(u64) -> u64) -> u64 {
    return op(x)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Fn`, `FnMut`, `FnOnce` | `std::function`, `std::move_only_function` | Three spellings instead of traits |

## lifetime of a closure {status=proposed group="Rules"}
```sig
parameter: fn(T) -> U      // callable during the call only
```
A closure holds borrows like any value that holds a view, so the loan rules apply.

A closure passed to a parameter can be called during that call only, unless the parameter is `take`. A closure that leaves its creator, such as a new thread, must take everything it uses. It cannot be returned or stored in a struct field in the first version, except through a generic type parameter. `take` captures are dropped with the closure, and a `take fn` closure drops them when its call returns.

### Example
```nex
counter.with_lock((edit n) => { n += total })
```

## collection methods {status=proposed group="Rules"}
```sig
retain(fn(T) -> bool)      sort_by(fn(T, T) -> Order)
```
The owner decided that `retain` and `sort_by` join the collections, and that `for_each` does not.

`retain` is for `Buffer`, `Deque`, `Map` and `Set` and keeps the order of what remains. `sort_by` works on an editable view and takes a function returning `Order`. The collection designs do not have them yet and their speed is not measured.

### Example
```nex
orders.retain(o => o.paid)
for o in orders { total += o.amount }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.retain(\|o\| o.paid)` | `std::erase_if(v, pred)` | The predicate keeps in Nex and Rust, removes in C++ |
