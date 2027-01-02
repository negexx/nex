# 0041. What crosses a module boundary

- Status: accepted by the owner on 29 December 2026; amended by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (optional parameter defaults and `@must_finish` leave the checked interface). Implemented in part: NX0307, the `impl` edges of `--emit=deps` and the checked interface. The rule on `impl` methods was changed on 30 December 2026 after [a second review](../reviews/evaluations/adr-0038-0041-friction-fixes.md). Inside a package it is today's behaviour. Its part on other packages waits for package dependencies. Revised earlier after [review](../reviews/evaluations/adr-review-new-decisions.md)
- Date: 2026-12-29
- Amends [ADR 0011](0011-names-and-modules.md): decision 5 (when a method of an `impl` in another package can be called) and D1 (the edges of `--emit=deps`)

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

**Methods from `impl`.** Inside the package that contains `impl I for T`, a method that it adds needs no import. In a file of any other package, the method can be called only where the file can name `I`: at file level, `I` or `module.I` resolves there to that interface, under any name, through a re-export or from the prelude. Otherwise NX0301, and the help names the interface if the file could import it. This holds wherever `T` is declared. It covers instance and static calls and every method in the `impl` body. A method without `pub` stays private to its file. Methods declared in a type's own body, or built into the type, need no import. A call through a constraint, and whether a type satisfies a constraint, never depend on imports. Inside a package, two members of one name on a type stay NX0303, so adding an `impl` there cannot change which method an accepted call runs.

A module depends on every module whose `impl` it relies on, with or without an import. Such an edge is not an import: it may be part of a ring, and NX0304 ignores it.

The part about other packages is built with package dependencies.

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
- Across packages, a reader finds where a method comes from through the imports. Inside a package, a search for `impl` or `--emit=interface` shows it.
- A cache that holds every fact above cannot keep a stale acceptance.

## Alternatives

- **Allow private types in public signatures:** harder to forbid once libraries exist.
- **Require the import inside a package too:** the source of a method shows in every file, but a type's own module could not call a method that an importing module adds, since the import would be a cycle.
- **No import when the `impl` is in the type's package:** fewer imports, but internal `pub` helpers would reach every dependent package, and a name clash would have no local fix.
- **No import anywhere:** the same two problems, for every package.

## Consequences

- Programs that compile today can stop compiling: those that expose a private type.
- Method names that clash between two packages stay undecided ([ADR 0037](0037-conformance-coherence-and-dispatch.md)).
- The checked interface is separate from the printed form of `--emit=interface`. `--emit=deps` gains the `impl` edges.
- Not decided here: one package with both `lib.nex` and `main.nex`, on which [Nex.md](../../Nex.md) and the [package manifest](../contracts.md#package-manifest-and-module-paths) disagree; test-only imports in cycles; importing one declaration by two routes; unused imports; and package-level visibility, which ruling 10 defers.
- Moving an `impl` into another package can make its callers import the interface.
- **Revisit** if on a package of 20 or more modules over 10% of `pub` fields and methods are used only by sibling files, and, when package dependencies are designed, whether an `impl` in the type's own package should need the import.

## Readings

Accepted by the owner on 30 December 2026, after [the implementation](https://github.com/negexx/nex/pull/41). Each narrows the first paragraph of the decision.

- A private enum exported through a `pub type` alias does not have the payloads of its cases checked, since a caller cannot use those cases.
- Generic constraints are checked only when the generic type itself is `pub`, since an alias gives a caller one fixed instance.
- An `impl` header may name a private interface. Constraints, `: I` clauses and `pub` methods inside an `impl` are still checked.
