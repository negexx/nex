# 0044. `?` wraps an error through a `from` case

- Status: accepted by the owner on 29 December 2026. Implemented 30 December 2026. Revised the same day after [review](../reviews/evaluations/adr-review-new-decisions.md). Numbered 0035 until then; [0035](0035-c-exports.md) is C exports
- Date: 2026-12-29

## Context

`?` propagates an error only when the callee's error type is the caller's. A function that opens a file, parses it and allocates needs `catch |e| { throw .x(e) }` on each call. The [research report](../reviews/evaluations/error-design-recommendation.md) compares other languages and designs.

## Decision

An enum case may be marked `from`:

```nex
enum LoadError {
    io(from IoError),
    parse(from ParseError),
    memory(from AllocError),
    over_limit(u32),
}
```

**Grammar.** `enum_case = IDENT [ "(" ( "from" type | type { "," type } ) [ "," ] ")" ]`.

**Declaration rules.** A second payload after `from` is a syntax error. Each of these is NX0505:

- Two `from` cases of one enum cannot hold the same type, including through an alias.
- A `from` payload type cannot mention a type parameter.
- Unmarked cases may hold the same type as a `from` case.

**Checking `expr?`** in a function that `throws(E)`, where the operand's error is `F`:

1. If `F` is `E`, propagate it unchanged, as today.
2. Otherwise, if `E` is an enum with a `from` case holding exactly `F`, wrap it in that case.
3. Otherwise NX0502.

If the operand's own arguments do not fix `F`, `F` is taken to be `E`, as today, and no `from` case is searched. Inside a closure, `E` is the error type of the parameter that receives it, and while that is still being inferred `?` does not convert.

The conversion is one step, never a chain through two enums. Only `?` converts; `throw`, `return` and `catch` do not. A `test` block still takes any error unchanged. In a generic body, an error of type parameter `E` matches only `E`.

**Modules.** `from` is part of the enum's public contract: `--emit=interface` prints it and the interface hash includes it. The conversion uses only the enum's declaration.

**C boundary.** An exported function's `throws` enum has no payloads ([C exports](0035-c-exports.md)), so it can have no `from` case. An exported wrapper catches a nested error and throws a payload-free case. The conversion works in the functions it calls.

**Lowering.** Build the case value, then return it as the error. No new IR instruction, no allocation and no user code.

**Diagnostics.** NX0502 says when no `from` case takes the error and shows the `from` or `catch` edit. A bad `from` declaration is a new code, NX0505.

## Reasons

- The conversion writes a tag and moves a payload, so it hides no cost.
- The enum's author states which errors may be wrapped without being named at the call.
- Existing programs keep their meaning; `from` in a case is a syntax error today.

## Alternatives

- **Infer the case when only one holds the type:** shorter, but `f.close()?` could silently become a case such as `open_failed(IoError)`. It can still be added later.
- **Error unions, `throws(A | B)`:** needs a new structural type kind, widening rules and matching by type.
- **Inferred error sets:** a body edit would change the public signature.
- **A conversion interface like Rust's `From`:** `?` would run user code that can allocate.
- **Keep today's rule:** one block per call that changes error type.

## Consequences

- Crossing calls need only `?`, and the chosen case is not visible on that line.
- Removing `from` breaks functions that relied on it.
- [Nex.md](../../Nex.md)'s "Conversion between error domains must be explicit" now means declared. That sentence, its deferral of implicit user-defined conversions, its Core rule that limits implicit conversions, the reference's "require identical error types" and the errors page are updated with the implementation. A declared `from` case is the one exception.
- Implementation covers the parser, enum declarations and interface output, `?` checking in `compiler/analysis/results.cpp`, its lowering in control flow, and corpus cases. No roadmap slice is assigned.
- Not decided here: named cases for `IoError` and `AllocError`, `main` printing a nested error, error traces, and conversion in interfaces.
- **Revisit** if, on a real multi-module program, more than a third of calls that change error type still need a `catch`, or errors are wrapped in the wrong `from` case.
