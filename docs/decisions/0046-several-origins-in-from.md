# 0046. `from` may name several parameters

- Status: accepted by the owner on 30 December 2026. Not implemented. Revised the same day after [review](../reviews/evaluations/adr-review-borrowing.md).
- Date: 2026-12-29

## Context

`from` takes one name, so a function cannot return a view of either of two inputs. It must copy, return a flag and let the caller choose, or return a range. [ADR 0006](0006-origin-clause.md) left this as a likely extension, and [ADR 0038](0038-static-origin-and-receiver-borrows.md) did not decide it.

## Decision

`from_clause = "from" ( "static" | origin { "," origin } )`, where `origin = IDENT | "self"`.

```nex
fn longer(x: str, y: str) -> str from x, y {
    if x.len >= y.len {
        return x
    }
    return y
}
```

- Each name is an eligible parameter or receiver, as for a single origin, and appears once. Otherwise NX0206.
- Every returned view comes from one of the named origins or is static. Otherwise NX0205.
- The caller's result borrows **all** of them: none can be changed or moved while the result is live.
- For a `ViewMut` result, every named origin is an `edit` one.
- This amends [ADR 0006](0006-origin-clause.md), which allows one name, and the NX0205 wording of [ADR 0009](0009-ownership-rulings.md).
- `static` is not listed with other names, since static data is already allowed.
- Nothing is inferred as a list. With two eligible parameters and no `from`, it stays NX0206.
- The list is part of the public signature. A conforming method names the same set, in any order.
- In an interface body, a comma after an origin continues the list unless a method signature starts there.

## Reasons

- The signature still says everything a caller needs, and a body edit cannot change it.
- A view with several sources is already tracked inside a function, so the new work is mostly in signatures.

## Alternatives

- **Infer all eligible parameters when `from` is missing:** nothing to write, and results borrow more than the author may intend.
- **Infer from the body:** a body edit would change what callers may do.
- **Braces, `from { x, y }`:** no list ambiguity, but noisy before a body.
- **Keep one name:** the workarounds above.

## Consequences

- A caller cannot tell which source a result came from, so both stay borrowed.
- Implementation covers the grammar, signatures, interface output, conformance and the call loans.
- Not decided here: two returned views with separate origins, and two origins inside one view struct.
- **Revisit** if callers often need one of the listed sources back while the result is live.
