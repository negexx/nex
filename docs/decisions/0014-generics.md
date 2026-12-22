# 0014. Generic types

- Status: proposed
- Date: 2026-12-20

## Context

Slice 5 ([ADR 0012](0012-type-checking.md)) typed what does not depend on a type parameter and handed the rest to slice 6. The [slice 6 spec](../specs/2026-12-20-slice-6-generics.md) is approved. It is delivered in two pull requests. This record covers the first: the generic-types half. A field, a payload, a pattern and a method of `Box<u8>` have the types of the declaration with the arguments in place, a struct literal, a case and a static call infer the arguments of their type, a parameter that nothing fixes is NX0405, and the methods of an impl for an exact type are found on that type only (NX0303 for a name clash). The half of the spec that is about constraints, conformance, generic bodies, result conditions and instances (decisions S7 to S13 of the [plan](../plans/2026-12-20-slice-6-generics.md)) is not built yet and is recorded in the second pull request. Numbers 0011 and 0012 are older, 0015 belongs to slice 7. Nothing here binds the project until the owner accepts it.

Where this record and the plan differ, this record says what was built.

## Decision

### S1. One binding state per use

`GenericSignature` covers a function, a method, a struct, an enum and an enum case. A call binds the parameters of the struct or enum that declares the method or case, then the declaration's own, in one binding state. The signature keeps two lists, `declared_owner` (the owner's parameters, in the order of its `<...>`) and `declared` (the declaration's own). Nothing splits a list for a use: `record_use` substitutes each list on its own, with the lengths of the lists as they are, so a use costs what it binds. A method of a generic struct has no copy of the struct's parameters: its signature refers to the owner's.

- A method called on a receiver pre-binds the owner positions from the receiver's type arguments (`Side::argument`, not tentative). A static call through an alias takes them from the alias. Otherwise they are inferred with the rest.
- An instance method is "owner fixed": what its result depends on is only its own parameters, so `let x = b.get()` needs no expected type. The solution memo is keyed by the receiver's state, so calls on `Box<u8>` and `Box<u16>` do not share one.
- The binding state of an argument list is made without a walk (`Walker::state_of(ListRef)`, memoized for each list node), because lists and binding arrays have the same node shape for the same length. `PersistentArrays::resized` extends or cuts a state in O(`kFanout` x height).
- `Callee::substituted`, `Walker::seen` and `Walker::depends` are gone.

### S2. A struct literal is a call of a constructor

A literal of a generic struct, with no alias, is a call of a constructor whose parameters are the given fields in literal order and whose result is the struct over its own parameters. A field with a default that the literal does not give is no argument. The constructor is made once for each struct and field order and costs O(owner parameters) the first time. A literal of a non-generic struct, or one written through an alias, does not go through inference and is checked against the type that the alias stands for.

### S3. A case infers its arguments

A case of a generic enum that nothing gives type arguments infers them, payload-less cases included (`Pick.none`). A case of a known enum type has the payload types of that type, in expressions, calls, thrown cases and patterns. The payload vector is made once for each case and type, and only when the use gives as many values as the case holds, so many wrong counts on many instances do not cost types x arity. A thrown case of a generic error type is checked (`throw .with(true)` into `Fail<u8>` is NX0503). Patterns are typed over the substituted payloads, so exhaustiveness looks into generic payloads, which closes a known gap of ADR 0012.

### S4. A parameter that nothing fixes is NX0405

NX0405 is reported once for each use, at the call, the literal or the case. The part that nothing fixes is `error` in what the use records, so the use keeps what the others fix and nothing else is said about it. The state is not made dense for this: an unfixed position stays unbound, and substitution writes `error` for it (`Unbound::failed`). Binding every unfixed position made `nex check` on 40,000 calls 2.3 times slower and 45% larger. A static method that never mentions a parameter of its struct (`Box.count()`) is NX0405 for that parameter, as the spec says.

### S5. A use that cannot be informed waits; a net closes what is left

The plan fixed one fill pass after a call is solved. It could not meet the invariant that a solved use records no `handed_off`, and was replaced:

1. A generic use nested in another, whose expected type is not solved yet, is suspended with its inference. The outer use resumes it with the solved type, so it is closed and checked once against what is solved.
2. A case that could not be named inside a use is remembered. Once its type is solved it is typed again, then filled and compared. If nothing solves it, it is reported (NX0301 or NX0405) or, where the body already has a handoff, handed off.
3. The fill walk goes through parentheses, array literals and spreads, `match` arms, `catch`, `?`, index and range bases, struct literals, case payloads, arithmetic operators and `-`. A walk stops at a use that is already concluded, so each node is walked once. A literal takes the solved type and is then compared with it. A filled argument keeps its view conversion.
4. A net runs at the end of every outermost use. If no handoff was made in the body and nothing was reported, any recorded expression, converted type or use that still holds `handed_off` is reported once as NX0405 ("nothing here gives this a type") at the first of them, and closed to `error`. A fix for one more program is then no longer needed for the invariant to hold, only for a better message.
5. After a rejected use the records written for it are closed to `error` (`close_records`), so no `handed_off` stays in them.

The invariant is checked by the tests: with no handoff in an analysis, no expression, converted type, path, binding, `generic_uses` or `generic_types` entry holds `handed_off` (`open_records`).

**The body-level gate.** The net and the retyping of leftover cases are off in a body that already has a handoff, because there a hole may be caused by what was handed off earlier. In such a body a wrong program is silent where it would be NX0405. The gate goes when the handoffs are removed in the second pull request.

### S6. Methods of an impl for an exact type

A method of an impl whose target has type arguments or is an array lives in `DeclaredTypes::exact_methods`, keyed by the exact target type (the interned `TypeRef`) and the name. It is found on that type only. Names keeps these methods out of the members of the type.

- A name that is a member of the owner (a field, a case, a method of the body or of another impl, or a built-in member such as `Buffer.len`), or that an earlier impl for the same exact type has, is NX0303 at the impl method's name. The later one is reported, in module order and then source order. The map is cleared before the last declaration pass and only that pass reports.
- A value member that only an exact impl supplies, on a receiver that does not match, is NX0301. This includes `fn g<T>(b: Box<T>) { b.extra() }` with only `impl I for Box<u8>`: an exact impl is found on that exact type only, and a type parameter is not `u8`. Where the receiver holds a `handed_off` part and some impl for a compatible type has the name, it is a `generic_member` handoff instead.
- A static method that only such an impl has is reached through an alias that stands for the exact type (`type Bytes = Box<u8>`, `Bytes.make()`). Through the bare generic type (`Box.make()`) it is NX0301. A private one is NX0302.
- Exactness is by type identity. An array with a literal length or an untyped-literal element has no impl method unless it is typed as the impl's target.

### Records for slice 7

`ModuleTypes::generic_uses` (by `ExprId`: a call, a struct literal, a case) and `generic_types` (by `TypeId`: a written type of a generic struct or enum, aliases included) hold a `GenericUse{declaration, type_arguments, arguments}`: the arguments of the owner and the declaration's own, in the order of the `<...>`. A use that is solved holds no `handed_off`. `Report` holds a code, a span and a message only, and the `Diagnostic` is built for the reports that are kept: one NX0405 for each use added about 100,000 reports to the worst scaling test, which broke its memory bound otherwise.

### Handoffs after this half

No producer is left in `compiler/` for `generic_literal`, `generic_impl_member`, `unfixed_parameter` and `unevaluated_constant`. The enumerators stay until the handoffs are removed with the second pull request. A length or an assertion that reads a value that is still handed off (`Gap.g.value`, `T.size`) has no value and no entry: the array is `handed_off` as a whole and `TypeData::open_length` is never set. Lengths and assertions through the fields of generic structs are evaluated, and the known gaps of ADR 0012 that came from them are rejected.

## Consequences

- **Cost of a field that names many parameters.** A field whose type names many of the owner's parameters, read on n different receivers, costs O(arity) for each receiver, up to 4,096 parameters. `restrict` memoizes only frames with more than one parameter walked. The cost is bounded by the arity and does not grow with the number of calls times the arity, so it is not quadratic. A scaling test covers n receivers that differ in one of n arguments (a quarter of the size of the program, which takes 36 to 44 s; with the full size it ran 115 s of its 120 s limit).
- **Order of arguments (known gap, second pull request).** NX0405 can depend on the order of the arguments when a later value would fix the parameter. `boxes(Box { v: .some(x) }, Box { v: none_of() })` is NX0405, because `.some(x)` is typed against a bare `T` and nothing fixes it in that order, while the reverse order is accepted. A parameter that is still holed at the close does not count as fixed.
- **Valid programs reported (known gap).** `opts(.some(id(arr1())[0]), mk(x))` and the family where the base of an index is wholly unsolved are NX0405 although a later value fixes the type. A literal behind `Option.some` binds its parameter as `i64`, not tentatively, so `opts(Option.some([1]), mk([x]))` is NX0401.
- **Silent in a body with a handoff.** See the body-level gate in S5.
- **A length that reads an unresolved value** (`Gap.g.value`, `T.size`) is handed off whole, so element, index, view and `len` checks of that array are not made until the second pull request turns these into NX0405. Programs that slice 5 rejected through an open length, and that read such a value, can be accepted in that window.
- **One report for two holes.** Two uses with nothing to fix them in one expression give one NX0405: the second began before the first reported and is silent.
- **Placeholder types in messages.** Some NX0405 messages show an internal type such as `[<handed off>; 0]`.
- **Time.** `ManyCallsThatUseInstancesWithManyArguments` takes about 75 s alone and up to 118 s of its 120 s limit when other builds run. The generic-types half did not make it measurably slower alone (a same-moment comparison of the driver on its program gave 78.5 s before the last fix round and 80.2 s after). Its memory margin is about 22 MiB of 1,536 MiB.
- **Dead code until the second pull request.** The open-length branches (`has_open_length`, `open_length` checks in arrays, substitution and generics) have no producer.
- A static method that an exact impl supplies cannot be called through the bare generic type, and a method of an exact impl cannot be called on a receiver of a type parameter that is `u8` at some instance. Both follow from the spec's "found on that exact type only".
