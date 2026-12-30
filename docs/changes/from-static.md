# `from static` (ADR 0038, first part)

Source: [ADR 0038](../decisions/0038-static-origin-and-receiver-borrows.md), accepted by the owner. The receiver rule of the same record ("every `read` or `edit` receiver counts as an origin") is **not** part of this change: the owner is reconsidering it.

## Added

- `grammar`: `from_clause = "from" ( IDENT | "self" | "static" )`.
  Given `fn k(b: View<u8>) -> str from static`, when checked, then it parses and is accepted. Error: `from static, a` is NX0102.
- `returns`: every return of such a function returns static data. A view of a local, a `take` parameter or a temporary is NX0202; a view of a `read` or `edit` parameter or of the receiver is NX0205, also through a call, `match`, `catch`, `?`, `Option` and `Result`.
- `caller`: the result of a call borrows nothing, so the arguments and the receiver stay free to edit and move. A call that can store a view through a `ViewMut` of views still holds what it may have stored, as before.
- `header`: it may be written whatever parameters the function has, none included, and never needs a second `from`. On a result that holds no view, and on a `ViewMut` result (static data cannot be edited), it is NX0206.
- `conformance`: an implementation may say `from static` where the interface names an origin. Where the interface says `from static`, the implementation says it too, else NX0603.
- `interface`: `--emit=interface` prints `from static` where it is written, and only there.

## Unchanged

- A signature with no `from` clause: inference, the receiver rule and NX0206 for several origins.

## Design

- `FromClause` gets a flag for `static`. The checked signature records no entry in `Analysis::origins`, so every consumer of origins (callers, the lowering, the ownership checker) already treats the result as static data. Separate bits, `Analysis::static_results`, record that it was written, for conformance and the NX0205 message.
- Conformance checks the set in `check_one` only, not in `differs`, which also compares two interface signatures: to a caller, `from static` and no origin are the same.
- The interface printer asks the written clause for `static` before it asks for a checked origin, else it would drop the clause.

## Rollback

Revert the commits. No program that was accepted before uses the syntax.
