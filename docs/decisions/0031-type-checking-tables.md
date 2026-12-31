# 0031. The tables of the type checker

- Status: accepted by the owner on 29 December 2026
- Date: 2026-12-27

## Context

The checker kept its types, bindings and signatures in `std::map`s. Each entry cost an allocation of its own, and a lookup walked a tree of nodes ([spec](../specs/2026-12-26-slice-5-refactor.md)). The numbers of types and of argument lists appear in the tables that other stages read, so how they are found must not change them.

## Decision

- **Numbers follow first interning.** A type or a list node gets its number when it is first made. No change may reorder calls of `intern`, `of` or `list` that make something new.
- **The order of a hash never reaches output.** Hash tables are used for lookup only. What is listed is listed by number, by site or in the order it was made.
- **Interner.** `TypeTable` finds a type through an open table of type numbers and keeps the types in a deque, so a reference from `get` stays valid. It keeps one byte of flags for each type and each list node, and the number of each plain kind once that kind is made.
- **Bindings.** `ModuleTypes::bindings` is a `BindingTable`: an array by statement and one by pattern, each made at its first binding, one run of types for the parameters of each function, and a hash map for catches. `at` throws for a site with no binding, `find` gives `nullopt`, and `entries` lists all in site order. A statement, a pattern and a catch have an overload of `set` each and parameters have `set_parameters`, so a single parameter cannot be set by mistake.
- **Signatures.** `DeclaredTypes::functions` is an `FnTable`: the symbols of the functions with a body in ascending order, and an array of signatures parallel to it. Both get their size when the table is made, so a signature does not move while others are set, and the spans that calls hold stay valid.

## Alternatives

- **`SparseRuns` for the signatures.** It costs 4 bytes for every symbol, and the measured programs have 5.8 to 7.0 symbols for each function, so it would need as much memory as the map.
- **Inserting signatures into a sorted array as they are declared.** The methods of impls have higher symbols than all functions, so a package that alternates the two would take quadratic time.
- **An array of catches by expression.** Most expressions are not catches, and it would cost 4 bytes for each one.

## Consequences

- A binding costs no allocation of its own. A module pays 8 bytes for each function, 4 for each statement once one of them binds, and 4 for each pattern once one of them does.
- Measured on the four main programs ([results](../plans/2026-12-26-slice-5-refactor.md#results)), bindings take 58% to 74% less memory than in the map and signatures 25%. On three other shapes checking keeps up to 2.8% more after it returns, probably for the array by statement.
- Code that lists the bindings calls `entries`, which makes a copy. Only tests and dumps do so.
- `interface_methods` and `payloads` stay maps. They are candidates if a measurement names them.
