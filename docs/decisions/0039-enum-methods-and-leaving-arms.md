# 0039. Enum methods, and arms that leave a value `match`

- Status: accepted by the owner on 29 December 2026. Implemented 30 December 2026. Revised the same day after [review](../reviews/evaluations/adr-review-new-decisions.md).
- Date: 2026-12-29

## Context

The [structs, enums and match evaluation](../reviews/evaluations/structs-enums-and-match.md) found three gaps.

- An enum body takes no methods. The only route is `impl I for E`, and [ADR 0021](0021-feature-audit-rulings.md) ruling 37 limits that to types declared elsewhere, so a local enum would have none.
- An arm that returns or throws is rejected in a value `match` (NX0401).
- NX0402 does not say which case is missing.

## Decision

**Methods.** An enum body may declare methods after its cases, with the receivers and rules of struct methods. A local enum states its interfaces in the declaration (`enum E: A + B`), as ruling 35 allows for structs. `.name` still means a case, never a `static fn`.

```ebnf
enum_body = "{" [ enum_case { list_sep enum_case } { list_sep { attribute [ NL ] } method_decl } [ list_sep ] ] "}"
```

```nex
interface Describe { fn describe() -> str from static }

enum DecodeError: Describe {
    short,
    bad_tag(u8),

    fn describe() -> str from static {
        return match self {
            .short => "short",
            .bad_tag(_) => "bad tag",
        }
    }
}
```

A method may not have the name of a case. This covers generic enums, which have no way to conform today.

**Arms that leave.** An arm of a value `match` whose block cannot complete normally, because every path returns, throws, or leaves an enclosing loop by `break` or `continue`, adds no type to the `match` and is accepted. A `catch` block follows the same rule. If every arm leaves, the `match` has type `void`, as today.

```nex
let n = match e {
    .a(v) => v,
    .b => { return 9 },
}
```

**NX0402** names at least one missing pattern.

## Reasons

- Structs and enums then give behaviour the same way, and ruling 37 can be built without removing enum methods.
- Leaving early needs no `var` with a dummy value, which a type such as `File` cannot supply.

## Alternatives

- **Allow `impl I for E` for local enums:** an exception to ruling 37, and still no private helper without an interface.
- **Free functions only:** enums could not satisfy `Ordered` by a written `compare` (ruling 15).
- **Keep the `var` workaround:** works only for types with a cheap initial value.

## Consequences

- `from static` in the example depends on [ADR 0038](0038-static-origin-and-receiver-borrows.md). Under it, an enum method that returns a literal needs that clause, or its result borrows the value.
- Implementation covers the enum grammar, member tables, method calls on enums, the type of a `match` and the exhaustiveness diagnostic.
- Not decided here: `self = value` in an `edit fn`, whether payload-free enums stay implicitly `Copy`, enums open to new cases, and enum equality.
- **Revisit** if early exits are still commonly rewritten as `var` assignments.
