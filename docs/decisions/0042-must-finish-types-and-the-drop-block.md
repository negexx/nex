# 0042. Types that must be finished, and the edges of `drop`

- Status: partly refused by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`@must_finish` and `T: Discard` refused; the `drop {}` block rules stay accepted and are implemented as [ADR 0057](0057-drop-block.md) builds them). Previously accepted by the owner on 29 December 2026.
- Date: 2026-12-29
- Replaces ruling 34 of [ADR 0021](0021-feature-audit-rulings.md), adds to the attributes of ruling 27 and widens `Discard` (ruling 24)

## Context

Ruling 34 rejects a written `File` that is dropped unclosed on success. The [cleanup evaluation](../reviews/evaluations/cleanup.md) found that a signature cannot say whether a function writes, that a file passed on or stored escapes the rule, and that the larger loss, an unfinished buffered writer, is not covered.

## Decision

**The duty belongs to a type.** A struct or enum marked `@must_finish` may not reach automatic release on a path that leaves normally.

```nex
@must_finish
struct BufWriter { ... take fn finish() -> File throws(IoError) { ... } }
```

- The value is discharged by moving it, returning it, calling a `take fn` of its type, or writing `_ =`.
- Exits by `?` and `throw` are exempt. A trap runs no cleanup.
- Inside a `take fn` of the type, `self` may end normally.
- A struct, enum, `Option` or `Result` that can hold such a value has the same duty. For an `Option`, `match take` discharges it: the `.some` arm discharges the value and the `.none` arm has nothing to discharge.
- Overwriting a place that may hold such a value is an automatic release and is rejected. Use [`replace`](0036-replace-through-exclusive-access.md). A generic that overwrites a `T` needs `T: Discard`.
- Such a type is never `Copy`.
- Neither such a value nor a `Result` can be a `take` capture of a closure.
- `T: Discard` excludes these types, so generic code cannot drop one unseen.

It applies first to `BufWriter` and the thread handle. **`File` has no such duty**: ruling 34 is withdrawn, and dropping an unclosed `File` is allowed.

**The `drop` block** (rulings 17 and 40):

- It runs exactly once for every fully built value, unless the process traps.
- It does not run for a partly built value, whose parts are released in reverse order of initialization.
- `self` has `edit` access in the block. It may change fields, to check and mark what is released. It cannot be moved, assigned as a whole or replaced.
- A field cannot be moved out of a type with `drop`. Use an `Option` field and `replace`.
- A type with a `drop` block has cleanup, whatever its fields, which changes [ADR 0024](0024-cleanup-plan.md) and [ADR 0028](0028-native-code.md).

## Reasons

- The duty follows from the type, so helpers, fields and generics cannot hide it.
- One rule serves writers, thread handles and later transactions.

## Alternatives

- **Ruling 34 as written:** no new syntax, with the gaps above.
- **A separate write file type that must be closed:** keeps the protection for direct writes, and splits `File`.
- **Require `close` on every `File`:** noise for read-only use.
- **Linear types:** stronger, and every handle must be threaded through calls.

## Consequences

- A program that writes a `File` directly and drops it gets no diagnostic. `_ = file.close()` and `file.close()?` work as before.
- Containers of `@must_finish` values are hard to discharge. How is not decided.
- A struct cannot close or finish a field until ruling 13 is built, so ruling 13 comes before library types that wrap a `File`.
- Not decided here: a `drop` block on an enum, a way for a `take fn` to give up the hook, and a write file type.
- **Revisit** if, in real code, more than a third of reports are answered with `_ =`, or lost `File` writes show the need for a write type.
