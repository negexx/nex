# 0037. Where a conformance may be written, and visible dynamic dispatch

- Status: accepted by the owner on 29 December 2026. Not implemented. Revised the same day after [review](../reviews/evaluations/adr-review-new-decisions.md).
- Date: 2026-12-29

## Context

Conformance is unique within a package today, and nothing says what happens when two packages give one type the same interface. The [generics comparison](../reviews/evaluations/generics-six-languages.md) found this the hardest rule to add once packages depend on each other.

## Decision

- **Coherence.** `impl I for T` is allowed only in the package that declares `I` or the package that declares `T`. The standard library counts as a package, and a built-in type is declared by it. A conformance written on the type, as in `struct S: I`, is already inside the rule. Package dependencies must have no cycles; the dependency design enforces this, and this rule relies on it. So only one of the two packages can see both names, and a program cannot hold two conformances of `T` to `I`.
- **Dispatch.** Calls through a constraint stay statically dispatched. If dynamic dispatch is added, it is written in the type, never produced by passing a value where an interface is expected.

This adds to [ADR 0021](0021-feature-audit-rulings.md) ruling 37, which limits `impl` to types declared elsewhere. "Elsewhere" means another module: within a package, `impl` may be written in any module other than the type's own. A type's module often cannot import the interface's module without a cycle.

## Reasons

- A rule that can only be relaxed later breaks no program; adding it after packages exist would.
- Uniqueness keeps a generic call's meaning independent of which packages happen to be linked.

## Alternatives

- **No rule, and an error when both are linked:** two libraries that work alone could not be used together, with neither user able to fix it.
- **Named conformances chosen at the call:** more syntax, and a type could behave differently in two parts of a program.

## Consequences

- A user cannot give a type from one dependency an interface from another; a wrapper struct is needed.
- The check and its diagnostic arrive with package dependencies. No code is assigned and no roadmap slice.
- Not decided here: two packages adding methods of the same name to a type, files in `tests/` and `benches/`, generic interfaces and associated types, views as type arguments, conditional conformance, and link names when two packages have a module of one name ([C exports](0035-c-exports.md) keeps package names out of them). [ADR 0039](0039-enum-methods-and-leaving-arms.md) says how local enums conform.
