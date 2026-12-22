# 0014. Generic types

- Status: proposed
- Date: 2026-12-20

## Context

Slice 5 ([ADR 0012](0012-type-checking.md)) typed what does not depend on a type parameter and handed the rest to slice 6. The [slice 6 spec](../specs/2026-12-20-slice-6-generics.md) is approved and was delivered in two pull requests, both recorded here. The first, generic types: a field, a payload, a pattern and a method of `Box<u8>` have the types of the declaration with the arguments in place, a struct literal, a case and a static call infer the arguments of their type, a parameter that nothing fixes is NX0405, and the methods of an impl for an exact type are found on that type only (NX0303 for a name clash). The second, constraints: the constraint names and interface signatures, conformance, constraints and views at every use, generic bodies checked once against their constraints, results through type parameters, the instance step with `nex check --emit=instances`, and the removal of the handoff list. Decisions S1 to S6 belong to the first, S7 to S13 of the [plan](../plans/2026-12-20-slice-6-generics.md) to the second. Numbers 0011 and 0012 are older, 0015 belongs to slice 7. Nothing here binds the project until the owner accepts it.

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
2. A case that could not be named inside a use is remembered. Once its type is solved it is typed again, then filled and compared. If nothing solves it, it is reported (NX0301 or NX0405) (the first half handed it off where the body already had a handoff; no handoff exists now).
3. The fill walk goes through parentheses, array literals and spreads, `match` arms, `catch`, `?`, index and range bases, struct literals, case payloads, arithmetic operators and `-`. A walk stops at a use that is already concluded, so each node is walked once. A literal takes the solved type and is then compared with it. A filled argument keeps its view conversion.
4. A net runs at the end of every outermost use. If nothing was reported, any recorded expression, converted type or use that still holds `handed_off` is reported once as NX0405 ("nothing here gives this a type") at the first of them, and closed to `error`. A fix for one more program is then no longer needed for the invariant to hold, only for a better message.
5. After a rejected use the records written for it are closed to `error` (`close_records`), so no `handed_off` stays in them.

The invariant is checked by the tests: in every checked program, no expression, converted type, path, binding, `generic_uses` or `generic_types` entry holds `handed_off` (`open_records`).

**The body-level gate** (the net and the retyping of leftover cases were off in a body that already had a handoff) is gone with the handoffs: they run in every body.

### S6. Methods of an impl for an exact type

A method of an impl whose target has type arguments or is an array lives in `DeclaredTypes::exact_methods`, keyed by the exact target type (the interned `TypeRef`) and the name. It is found on that type only. Names keeps these methods out of the members of the type.

- A name that is a member of the owner (a field, a case, a method of the body or of another impl, or a built-in member such as `Buffer.len`), or that an earlier impl for the same exact type has, is NX0303 at the impl method's name. The later one is reported, in module order and then source order. The map is cleared before the last declaration pass and only that pass reports.
- A value member that only an exact impl supplies, on a receiver that does not match, is NX0301. This includes `fn g<T>(b: Box<T>) { b.extra() }` with only `impl I for Box<u8>`: an exact impl is found on that exact type only, and a type parameter is not `u8`.
- A static method that only such an impl has is reached through an alias that stands for the exact type (`type Bytes = Box<u8>`, `Bytes.make()`). Through the bare generic type (`Box.make()`) it is NX0301. A private one is NX0302.
- Exactness is by type identity. An array with a literal length or an untyped-literal element has no impl method unless it is typed as the impl's target.

### S7. Constraints and views are checked at the use

`check_use` (in `constraints.cpp`) runs once when a use is new or changes, is not quiet and holds no `error`. It checks the positions that the use binds itself: all of them for a function, a literal, a case or a static call, and for a method called on a receiver only the method's own, since the receiver's type was checked where it was written (a use whose owner comes from the expected type or the receiver is skipped for the owner positions: `let b: Box<f64> = Box { v: 1.5 }` gives one NX0601, at the annotation). A written type is checked where its argument list is written and not where an alias names it, deduplicated by (module, type id). Types written in signature places are pending until the end of `declare_types` and then checked with their placement, so a rejected signature stops the bodies. A use gives one diagnostic: NX0602 first, else NX0601 for the first failing position and constraint. A nested wrong type is reported at each level that is written, so `Box<Box<f64>>` over `struct Box<T: Ordered>` gives two reports (the plan's note on `Box<Box<f64>>` and an annotation plus a generic call reporting twice stands). `view_bearing` is iterative with per-type memo vectors, and `positions_of` looks only at parameters that write a constraint, so a declaration with none costs O(1) per use. NX0602 applies to user-declared generic structs and enums (spec G1); `Option` and `Result` keep holding views. `is_copy` of a type parameter is true exactly where it declares `Copy`. `Ordered` is satisfied by the integer types only, and `Copy` and `Ordered` cannot be declared (NX0604, from conformance).

### S8. Inside a generic body

A generic body is checked once, as written. A value of type `T` that no constraint justifies is treated as a concrete type the construct does not take: NX0404 for operators, conditions, `for` bounds, indexes and the arguments of `print`, `expect.equal` and conversions; `?`, `catch` and `match` keep the code that a concrete non-result or caseless type gives (NX0502, NX0401, NX0401); `throw` of a parameter is NX0503; `get` on a non-`Copy` `T` is NX0401. A `T` is never `void`, so a `catch` block whose success is `T` must give a value. `Ordered` gives `<`, `<=`, `>` and `>=` between two values of one type and nothing else, so `==` on a `T: Ordered` is NX0404 (spec G2). Returning a bare `T` from a `read` or `edit` parameter, or a part of one or of `self`, needs `T: Copy`, else NX0404 (`check_returned`, `is_borrowed_place`, also for expression bodies); a `take` parameter is returned as it is. This forced a rule on the fixtures, not on the language: single-line generic test programs that returned a bare parameter got `take`. Members come from the constraints (`Walker::constraint_member`): at the first member asked of a parameter, the methods of all its interfaces are listed once, in one ordered map by name and whether static, so the cost is the number of those methods once for each parameter and a logarithm for each lookup, however many constraints and names there are. The first constraint wins, two different signatures with one name is NX0401, none is NX0301. `T.f` named and not called is NX0401. A static call through an interface name (`Show.of(n)`) is NX0401 "names no implementation". `T { v: 1 }` is NX0407. `Gap.g.value` is NX0405 and `[u8; T.size]` in a signature is NX0701, while `T.size` in a body is NX0301 (names, since `T` has no member `size`). A field default of a generic struct is checked against the struct's constraints, once (`Body::owner`).

### S9. Result conditions

`check_function` counts the parameters of a function and of its struct that may take a `Result` (`counts_as_result`): every generic parameter except one that is `Ordered`. A `Copy` parameter counts (`Result<void, IoError>` is `Copy` in this checker) and so does one that names an interface (ruling R5: an `impl` can make a `Result` conform, and the spec says every bare `T`). The body is checked for result handling as if every value of such a `T` were a `Result`; what that finds (a drop, an assignment over, an expression statement of that type) is a `Drop{parameter, module, at}` in `Context::drops`, never a report. `solve_conditions` (in `conditions.cpp`) runs after `check_bodies`: the recorded uses are indexed by the symbol whose parameters they bind, seeds are the drops in (module, offset) order, and each seed claims every parameter it reaches that no earlier seed claimed, so the witness of a parameter is the first drop in source order that reaches it. A use that binds a conditioned parameter to a `Result` is NX0501 with the witness as a related location (the first use of `Diagnostic::related` by the checker); one that binds it to another parameter that counts passes the condition on, also through the fields of a generic struct. The walk is iterative, claims each parameter once, and ends on recursion and mutual recursion. For a function's or method's own parameter the report is at every use. For a struct's or enum's parameter it is once per module and type instance, at its first use in the source (decision R3: reporting each use would say one mistake many times). A `Result` argument that does not meet the parameter's constraints or holds a view is NX0601 or NX0602 and not NX0501 as well (`meets_constraints`). A call through a constraint to a generic method cannot take a `Result` (NX0501, no related location, since no body is known). Interface-constrained uses are read once for each list node (`holds_result`), so a method with 100,000 type parameters called 100,000 times is linear.

### S10. Regions and roots

Uses recorded by the checker belong to the innermost generic region that holds their span: a generic function, a method of a generic struct or with own parameters, or a generic struct or enum. A use in no region is a root use. Roots are visited in module and source order, then instances FIFO. An instance is (declaration, type arguments, arguments). A use whose arguments hold `error` or a type parameter is no instance.

### S11. Instance lines

`fn <module>.<name><args>`, `method <module>.<Type><args>.<name><own args>`, `type <module>.<Type><args>`, arguments module-qualified and cut by `TypeTable::spell` at 200 bytes (`kMaxSpelledLength`), sorted by text, equal lines numbered ` #1`, ` #2`, in the order first reached. The set is capped at `kMaxInstances` = 10,000: the use that would add the next one is NX0605, once. The step (`Walker::list_instances`, in `instances.cpp`) runs after `solve_conditions`, only when no diagnostic exists and some module recorded a generic use, so a program with no generics pays O(1) and NX0605 is hidden until the other errors are fixed. Uses of a region that mention no type parameter are expanded only for the first instance of the region, so a new instance costs the changed path.

### S12. A call through a constraint

A call `x.f()` or `T.f()` through a constraint records `GenericUse{declaration = interface method, type_arguments = [receiver type], arguments = own}` (`Callee::constrained`). The instance step resolves it on the substituted receiver with `implementation()` to the method that implements it; a built-in member and a non-generic method give no instance (a non-generic implementation is a root).

### S13. Receiver and parameter modes in comparisons

A receiver `none` equals `read`, and a parameter mode `implicit_read` equals `read`, when signatures are compared (conformance, `same_signature` for two constraints). Built-in members have the receiver and parameter modes of the reference (task 1): `close` is `take`, `clear`, `try_reserve`, `push_reserved` and `try_push` are `edit`, `File.open` is `static`. Conformance (`conformance.cpp`) builds one table of declared conformances lazily, in module and source order, with maps by (interface, base symbol) and (interface, exact type); the later declaration of an interface for one type is NX0303 whichever kind comes first (`owners`), a missing or different method is NX0603 once for each method at the interface name, and a matching method that the declaring module cannot see is NX0302. `implementation` looks in `exact_methods`, then in the members of the type, is memoized by (type, interface method), and gives none for a field, a case, and a built-in `get` whose element is not `Copy` (G5). Types are compared by an iterative pair walk with a visited set, since types share parts; a generic parameter of the interface method stands for the parameter of the same index of the method.

### Rulings and deviations from the plan

| Where | What was built, and why it differs |
|---|---|
| S1 | The signature has two parameter lists, no `TypeTable::split`: splitting a list at `owner_count` made a use cost O(arity), against the plan's own bound (ruling on task 2) |
| S5 | The fill pass was redesigned (suspended uses, a net at the end of every outermost use, `close_records`), since the plan's one pass could not keep the invariant that a solved use holds no `handed_off`. The spec's invariant binds, not "nothing else is walked" (ruling on task 5) |
| S9 | Reported once per module and type instance, not at every use (R3). Interface-constrained and `Copy` parameters count as results (R5); a `catch` handler in a generic use is typed again once the use has solved the failure type (R6) |
| Spec G2 | `T: Ordered` gives `<`, `<=`, `>` and `>=` only, not `==` and `!=`, so `a == b` on such a `T` is NX0404. Recorded as built, since the plan could be read to give equality too |
| Conformance | A method of a generic type is compared as declared, with no substitution of the owner's parameters: an interface cannot name the owner's parameters, so only methods that do not mention them implement an interface through `struct Box<T>: I`, and `impl I for Box<u8>` supplies exact methods. The spec is silent and this is the smallest rule |
| Instance record | `Instance` holds two lists (`type_arguments`, `arguments`), as the signature does, since lists are hash-consed tries with no cheap concatenation |
| `--emit` | The usage line is `--emit=interface|deps|cfg|instances`: slice 7's `cfg` stays, the plan's line omitted it |
| Scaling test | `ManyReceiversThatEachDifferInOneOfManyTypeArguments` (25,000 distinct receivers) now expects one NX0605 (more than 10,000 instances), which is correct since the step runs after `check_bodies` |
| Handoffs | `HandoffReason`, `Analysis::handoffs` and the whole-body gate are gone. `TypeKind::handed_off` stays as the placeholder of inference, alive only while the outermost use is solved. The six former producer sites were reached only through `catch |e|` with a failure type that nothing fixes: that is NX0405 now |
| Memory | The interning table of `PersistentArrays` is an open-addressing table of node numbers, with the mixing of `FlatMap`, in place of `std::unordered_set`. The merge of slice 7 had pushed `ManyCallsThatUseInstancesWithManyArguments` to 1,536.7 MiB of its 1,536 MiB; the table brought it to about 1,262 MiB. Its `bugprone-exception-escape` NOLINT is gone |

### Records for slice 7

`ModuleTypes::generic_uses` (by `ExprId`: a call, a struct literal, a case) and `generic_types` (by `TypeId`: a written type of a generic struct or enum, aliases included) hold a `GenericUse{declaration, type_arguments, arguments}`: the arguments of the owner and the declaration's own, in the order of the `<...>`. A use that is solved holds no `handed_off`. `Report` holds a code, a span, a message and, since the constraints half, an optional related location; the `Diagnostic` is built for the reports that are kept (one NX0405 for each use added about 100,000 reports to the worst scaling test, which broke its memory bound otherwise). `Analysis::instances` holds the reached instances.

### Handoffs

None is left. `HandoffReason`, `Analysis::handoffs` and `Walker::hand_off` are removed. A length or an assertion that reads a value that nothing fixes (`Gap.g.value`) is NX0405, and `T.size` in a signature is NX0701. `TypeKind::handed_off` stays as the placeholder of inference, which lives only while the outermost use is solved and is closed to `error` if the use reports.

## Consequences

The first block is from the generic-types half and still holds; the second block is from the constraints half.

- **Cost of a field that names many parameters.** A field whose type names many of the owner's parameters, read on n different receivers, costs O(arity) for each receiver, up to 4,096 parameters. `restrict` memoizes only frames with more than one parameter walked. The cost is bounded by the arity and does not grow with the number of calls times the arity, so it is not quadratic. A scaling test covers n receivers that differ in one of n arguments (a quarter of the size of the program).
- **Order of arguments (known gap).** NX0405 can depend on the order of the arguments when a later value would fix the parameter. `boxes(Box { v: .some(x) }, Box { v: none_of() })` is NX0405, because `.some(x)` is typed against a bare `T` and nothing fixes it in that order, while the reverse order is accepted. A parameter that is still holed at the close does not count as fixed. Two unsolved placeholders for one parameter are not unified: `two(g2(), g2(), mk(x))` is NX0405 twice.
- **Valid programs reported (known gap).** `opts(.some(id(arr1())[0]), mk(x))` and the family where the base of an index is wholly unsolved are NX0405 although a later value fixes the type. A literal behind `Option.some` binds its parameter as `i64`, not tentatively, so `opts(Option.some([1]), mk([x]))` is NX0401.
- **One report for two holes.** Two uses with nothing to fix them in one expression give one NX0405: the second began before the first reported and is silent. A rejected `.none` can add a second report (cascade).
- **Placeholder types in messages.** Some NX0405 messages show an internal type such as `[<handed off>; 0]`, and a diagnostic can spell `<handed off>` or `<error>`.
- A static method that an exact impl supplies cannot be called through the bare generic type, and a method of an exact impl cannot be called on a receiver of a type parameter that is `u8` at some instance. Both follow from the spec's "found on that exact type only".

Constraints half:

- **The per-type result condition is conservative.** Any method of `Box<T>` that drops its `T` makes every `Box<Result<..>>` NX0501, even where that method is never called (S9). This is the plan's rule and the spec's "once per module and type instance".
- **Results and interfaces.** An `impl` that makes a `Result` conform to an interface, with a body that calls `x.finish()` through it, is still NX0501. The message "`g` does not handle its `T`" is also used for a parameter that is conditioned only through a constraint call, where "handle" is less exact. A report through a constraint call has no related location.
- **The instance listing.** The line of a method of an `impl` for an exact type, or for an array, does not spell the type that the impl is for: `impl M for W<u8>` and `impl M for W<u16>`, each with a generic `map<U>`, both print `method lib.W.map<bool>`, numbered `#1` and `#2`, and an array impl prints `method [T; n].map<bool>` numbered by position. A method line can pass 200 bytes, because the owner's arguments and the method's own are cut at 200 each. A generic type that appears only in the signature of a method that nothing calls, on a reached instance, is not listed (the spec says "instance when called"; its wording is ambiguous here). The step is skipped when any other diagnostic exists, so NX0605 is hidden until they are fixed.
- **Slice 7 flow code for open values.** `value?`, `case?`, `access?`, `transfer?` and `call?` and `handed_off_` in `compiler/analysis/flow/` are left in place. `transfer?` is live for the operands of a generic parameter; the others are reachable only from invalid programs. Removing them is a follow-up for the slice 7 owner (`nex check --emit=cfg` over the corpus prints none of them).
- **Dead code.** `TypeData::open_length` is never set since lengths that read an unresolved value became NX0405 or NX0701. About 20 sites still read it: `has_open_length` and the open-length branches in `analysis.hpp`, `types.cpp`, `arrays.cpp`, `calls.cpp`, `declarations.cpp`, `generics.cpp`, `substitution.cpp`, `statements.cpp`, `walker.cpp` and `flow/facts.cpp`. They are listed here, and not removed, to keep the change small.
- **Built-in constraint names can be shadowed (final behaviour).** A user `interface Ordered` or `interface Copy` replaces the built-in name in its module, as any declaration does under name lookup, with no diagnostic. There `struct S: Ordered` is accepted (no NX0604), and `fn keep<T: Copy>` gives no copy: returning a read `T` is NX0404 and a `u8` argument is NX0601.
- **Built-ins in instance lines.** A built-in type (`u8`, `Option`, `Result`, `File`, `IoError`) belongs to no module, so an instance line spells it without one, although other arguments are module-qualified.
- **Malformed types in rejected programs.** `close_list` in `generics.cpp` closes a list by holding it in an `Option`, so it can intern an `Option` with a wrong number of arguments. Only rejected programs reach it.
- **Time and memory.** `ManyCallsThatUseInstancesWithManyArguments` takes about 77 s alone (up to 118 s of its 120 s limit when other builds run) and peaks at about 1,261 MiB of 1,536 MiB; it must not be loaded with other work, and neither bound is raised. The other slowest scaling tests are `ManyCallsThatEachGiveAnotherInstanceWithManyArguments` (about 44 s) and `ManyReceiversThatEachDifferInOneOfManyTypeArguments` (about 38 s).
- **Review rulings that stand.** The method of an interface through `struct Box<T>: I` is compared as declared (see the table). A `catch |e|` handler whose failure type shares a parameter with the success is typed again once the use solves it, and one whose failure nothing fixes is NX0405 (a change from accepted before slice 6). No recorded type holds `error` or `handed_off` after a clean check, and `analysis_closure_test.cpp` runs `expect_closed` over every corpus case.
