# 0003 · Calls, ownership, failure and bindings

**Accepted** · 13 December 2026 · Nex Draft 0.2

Amended by [ADR 0021](0021-feature-audit-rulings.md), rulings 1 and 2, by [ADR 0058](0058-call-site-take.md), row "Passing an owner" (implemented), and by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`edit` becomes `mut`).

## Context

The original decoder spelled out result wrappers and left several call forms unspecified. Explicit move markers duplicated signature information. The revised language keeps ownership and error types in the declaration and makes common calls shorter.

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| Intentionally ignored failure | `_ = save()` | Evaluate once, clean up any returned owner and reject a silently ignored result. No discard keyword |
| Fallible operation | `fn save() throws(IoError)` denotes `Result<void, IoError>`. `-> T throws(E)` denotes `Result<T, E>` | One representation. Use `return value`, `throw .case_name`, `?` or raw result handling. Void success can fall through |
| Passing an owner | Implicit move at consuming sites, default `read`, declared `edit` and `take` | Copy eligible values, track moves for all other owners and reject stale access. Changing a mode changes the contract |
| Consuming receiver | `file.close()?` calls `take fn close() throws(IoError)` | Both success and failure consume the file. A fallback cleanup cannot run twice |
| Associated operation | `File.open(path)?` or `File.open()?` for a zero-argument API | Use `.` for type, instance and module lookup. Contextual enum cases such as `.get` stay short |
| Naming | `PascalCase` for types and type parameters, `snake_case` for other names including constants and enum cases | Built-ins keep their lowercase spelling. Style does not determine visibility or lookup |
| Bindings | `let` immutable, `var` mutable, `const` evaluated at compile time | A runtime value may initialize `let`. Required evaluation failure rejects `const` |
| Hosted entry | Support `fn main() throws(E)` and success by fall-through | Normal propagation reaches an adapter after cleanup. Keep infallible and explicit-status alternatives |
| Implicit receiver | Plain methods read the receiver. Use bare fields, `edit fn` or `take fn` and optional `self.field` for ambiguity | No receiver parameter. A static function has no receiver |
| Tests | `test "description"` with namespaced expectations and contextual types | `expect.error(payload([]), .missing_length)` consumes the raw outcome. An unexpected propagated error fails the test |

## Alternatives and follow-up

Explicit transfer markers improve local auditability but add noise to method chains. Preserve source ranges for implicit transfers and show them in diagnostics. An ignore method would compete with ordinary user methods. Unwinding would add a second failure path. One dot keeps access syntax uniform. Resolve the left operand to determine whether the member belongs to a module, a type or an instance.

The [reference](../reference.md) gives examples and labels proposed details. The [feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) records priorities, including deferred alternatives. This record accepts the decisions in the table. It does not approve every optional library API, new keyword or future execution model. [ADR 0002](0002-cpp23-compiler.md) still governs the compiler toolchain.

## Verification

Check failure during open, consumption on failed close, a subsequent illegal reuse, and cleanup when an earlier argument succeeds but a later argument fails. Compare the explicit and sugared result interfaces. Test shadowed fields, failed constant evaluation, intentional discard and both hosted exit statuses. The full grammar and conformance corpus remain in [slice 1](../specs/2026-12-12-nex-master-plan.md).
