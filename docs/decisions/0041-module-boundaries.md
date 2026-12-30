# 0041. What crosses a module boundary

- Status: accepted by the owner on 29 December 2026. Implemented in part: NX0307, the `impl` edges of `--emit=deps` and the checked interface. "Methods from `impl` need the interface" is not implemented, as the owner is reconsidering it. Revised the same day after [review](../reviews/evaluations/adr-review-new-decisions.md)
- Date: 2026-12-29
- Amends [ADR 0011](0011-names-and-modules.md): decision 5 (when an `impl` method can be called) and D1 (the edges of `--emit=deps`)

## Context

The [modules evaluation](../reviews/evaluations/modules.md) found the module boundary leaking in three ways. A `pub` function can return a private type, which a caller can use but not name. A method from an `impl` arrives from a module the caller never imported. The printed interface omits facts that decide whether callers compile, and the import edges omit `impl` providers.

## Decision

**Public signatures name only types a caller can name.** The rule covers `pub` functions, and for a type that callers can name, its `pub` methods and fields, enum cases, conformances and generic constraints. It also covers the type of a `pub const` and the type arguments of a `pub type` alias. Otherwise NX0307.

Within a package, a caller can name a type that is declared `pub`, or a struct or enum whose module exports a `pub type` alias for exactly the type written. An interface must be `pub`. For a package with `lib.nex`, every type in a signature that `lib.nex` exports must also be reachable through `lib.nex`; that check arrives with package dependencies.

```nex
struct Hidden { n: u32 }
pub fn make() -> Hidden { ... }      // rejected (NX0307)

pub type Token = Hidden              // with this alias, `make` is accepted
```

**Methods from `impl` need the interface.** A method added by `impl I for T` is called only where `I` is in scope: the file declares it, or an import binds it or its module, under any name or through a re-export. This covers instance and static calls and every method in the `impl` body. Otherwise NX0301, naming the interface to import. Methods declared in a type's own body need no import. Whether a type satisfies a constraint does not change. Two methods of one name on a type stay NX0303.

**The checked interface.** It holds every fact that a rule lets a caller depend on. Today these are:

- signatures and `from` clauses, and the names and defaults of optional parameters;
- the values of `pub const`;
- which fields have defaults, and whether a struct has hidden fields without one;
- whether a type contains borrowable storage, has a `drop` block, must be finished or is a view struct;
- attributes that change what callers may do, `from` cases and `impl` declarations;
- until ruling 24 of [ADR 0021](0021-feature-audit-rulings.md) is built, what a generic body requires of its type arguments.

A change to any of them invalidates the modules that depend on it, and a module depends on every module whose `impl` it relies on. Duplicate members and conformances are checked over the whole package, not per dependency. A new rule that reads another module adds its fact here.

## Reasons

- A caller can name what it receives, so it can move code into a helper.
- A reader finds where a method comes from through the imports.
- A cache that holds every fact above cannot keep a stale acceptance.

## Alternatives

- **Allow private types in public signatures:** harder to forbid once libraries exist.
- **Keep `impl` methods visible everywhere and only record the dependency:** no import lines, but a method's source stays hidden.

## Consequences

- Programs that compile today can stop compiling: those that expose a private type, and those that call an `impl` method without its interface in scope.
- A type's own module cannot call a method that an `impl` in an importing module adds, since the import would be a cycle. Move the interface to a module that both can import.
- Method names that clash between two packages stay undecided ([ADR 0037](0037-conformance-coherence-and-dispatch.md)).
- The checked interface is separate from the printed form of `--emit=interface`. `--emit=deps` gains the `impl` edges.
- Not decided here: one package with both `lib.nex` and `main.nex`, on which [Nex.md](../../Nex.md) and the [package manifest](../contracts.md#package-manifest-and-module-paths) disagree; test-only imports in cycles; importing one declaration by two routes; unused imports; and package-level visibility, which ruling 10 defers.
- **Revisit** if on a package of 20 or more modules over 10% of `pub` fields and methods are used only by sibling files.
