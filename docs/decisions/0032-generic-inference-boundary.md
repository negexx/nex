# 0032. The state of generic inference has its own modules

- Status: accepted (project owner, 28 December 2026)
- Date: 2026-12-26

## Context

`Walker` types expressions and also holds all state of generic inference: signatures, binding states, their memos, suspended uses and the search over requirements. The code that binds and substitutes needs none of the walk, but cannot be read or tested apart from it. A caller that only substitutes the arguments of a receiver has to make the state of a whole call. See the [slice 6 refactor spec](../specs/2026-12-26-slice-6-refactor.md).

## Decision

- `Signatures` holds what a generic declaration says of its parameters. `BindingEngine` holds binding states, matching and substitution, and the memos over them. Neither depends on `Walker`.
- The engine works on `Bindings`: a signature, a state, and how an unbound parameter is written. `Inference`, the state of a call, holds one.
- `InferenceState` holds the calls under way and what waits for them. `Walker` has one member of each of the three types.
- The steps of a generic call and the filling of solved types stay members of `Walker`, because they push its work and write its tables.
- The instance step is a function over `Signatures` and `BindingEngine`.
- A memo is hashed only where nothing iterates over it. Where an order reaches a report, a table or a number, the container is ordered.

## Consequences

- Binding and substitution can be read and tested alone, and a change of their storage touches no expression code.
- `walker.hpp` is shorter, but `Walker` remains the engine of the walk, and `generics.cpp` still needs it.
- References to signatures are held for the whole analysis, so their store must never move them.
- `Callee`, `ExprWork` and `ViewSite` need a header of their own, since the state of a suspended use holds them.
- To revisit: the lookup of methods through constraints, which is in `member_tables.cpp`.
