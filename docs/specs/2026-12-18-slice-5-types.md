# Slice 5: type checking

**Status** · Approved by the project owner, 18 December 2026. R14 and R15 were added afterwards, from the plan review, and await the owner's review. Slice 5 of the [master plan](2026-12-12-nex-master-plan.md), backlog item #6, mode standard.

## Intent

`nex check` today reports syntax and name errors, so a program with a type error exits 0. After this slice it also checks types, patterns, results and required constants, and it records the type of every expression for slice 7.

## Goals

The five slice 5 boxes of the master plan:

1. Local inference, nominal types, enums, `match` exhaustiveness, `Option`, `Result` and `?` check.
2. Integer widths and conversions, arithmetic typing, `View<T>`, `[T; n]`, indexing and `get` check.
3. Parameter and result types, `let`, `var`, `const` evaluation and contextual array and enum literals check.
4. `throws`, `throw`, return forms, explicit error conversion, propagation and result handling check.
5. The `payload`, `display_code` and `add` programs check clean. The type, result and constant cases of `fail/` give their expected code and line.

Success is testable: the 19 `fail/` cases that expect NX0401 to NX0407, NX0501 to NX0504 or NX0701 to NX0703 give exactly that diagnostic, every other case behaves as it does today, and every deferred lookup of slice 4 ends as resolved, diagnosed or handed to slice 6.

## Non-goals

- Generic constraints, checking operations inside generic bodies, listing instances: NX0404 in a generic body, NX0601, NX0602 (slice 6).
- Ownership, borrowing, moves, mutability, origins and view-holding rules: every NX02xx code, NX0208 included (slice 8).
- Control-flow graphs (slice 7), cleanup, lowering and running anything (slice 9).
- The signature of `main`, the placement and arguments of `@repr` and `@export`, `nex test`.
- Constant evaluation of function calls (slice 13).
- A real standard library (slice 12).

## Anti-goals

- A diagnostic on a valid program.
- One mistake reported twice.
- A guessed type. A type the checker cannot know is marked as handed off, never filled in.

## Constraints

- No change to `compiler/frontend/`. A slice 3 refactor is in progress there, and the syntax tree stays as it is.
- Trees can be any height ([ADR 0010](../decisions/0010-syntax-tree-and-recovery.md), topic 9). Every walk over expressions, statements, types, patterns, type containment and constant dependencies is iterative or has a fixed bound.
- [C++ standard](../contracts/cpp-style.md). No new third-party dependency. The library build without vcpkg keeps working.
- Output is deterministic: the same files give the same bytes.

## Approaches

| Option | Trade-off |
|---|---|
| 1. A checker in its own library, bidirectional: expected types flow down, actual types flow up, inference is local | Matches the reference (`let x = 5` is an error). Needs an interface from `nex_names` |
| 2. Extend the slice 4 resolver into one names-and-types pass | Less lookup plumbing, but a much larger pass, and it merges two slices against the master plan |
| 3. Unification over a whole function | Infers more, so it accepts programs the reference rejects, and its errors are harder to place |

**Chosen: option 1**, by the project owner on 18 December 2026, with local inference only.

## Components

| Part | Where | Does |
|---|---|---|
| `nex_analysis` | `compiler/analysis/` | Takes the parsed package and the `Resolution`. Evaluates required constants, types signatures and bodies, checks patterns and result handling. Returns the type tables, the handoffs and the diagnostics. No file system access |
| `nex_names` | `compiler/names/` | Gains a public, read-only lookup interface (below). Gains parameter types in the built-in table |
| `nex` driver | `tools/nex/` | Runs `nex_analysis` after a resolution with no error |

`nex_analysis` depends on `nex_names`, `nex_frontend` and `nex_support`. The [architecture](../architecture.md#cmake-targets-and-data-flow) says so from this spec on.

**Reusing the slice 4 lookups.** Today `Resolution` does not carry what the resolver used to look names up: the member namespaces, the symbol of each written type, function signatures, alias ends. They live in the resolver's private context and are destroyed when `resolve` returns. Slice 5 changes `nex_names` so that these tables stay alive inside the result, and so that it offers them through public functions: the member of a type, its visibility from a module, the end of an alias chain, the symbol of a written type, the parameters and `self` of a function. `nex_analysis` calls these and does not copy the rules. A use that slice 4 resolved is taken as it is.

**Stages.** `nex check` still stops at the first stage that reports: reading, parsing, names, then types. Within types, a rejected signature stops before any body, as for names. `--emit` prints only when the types check too.

**Order and limit.** Type diagnostics are ordered by module path and start offset. `--max-errors` limits them once for the package, with the NX0105 note.

## The tables for slice 7

Types are interned, so two types are the same exactly when their IDs are equal. Each struct and enum declaration is its own type, and an alias is its target.

Per module, keyed by syntax IDs, with the tree unchanged:

| Key | Holds |
|---|---|
| `ExprId` | The type of the expression, and the type it is converted to where a view is formed from an owner |
| `ExprId` of a call, member, `.case` or literal | What it names: function, method, conversion, case or field |
| `ExprId` of a path and a segment number | What each segment names and its type. `input.len` and `counter.reset` are one path expression, not member nodes |
| `StmtId` (`let`, `var`, `for`), `PatternId`, `ExprId` of a `catch`, `FnId` and a parameter number | The type of each binding |

A callee that names a function, method or conversion has a named target and no type.

A type is one of: a scalar, `void`, `str`, `String`, `View`, `ViewMut`, `Buffer`, `[T; n]` with its evaluated length, `Option`, `Result`, `AllocError`, `File`, `IoError`, a struct, an enum, a generic parameter, an untyped integer or float (only the initializer of an unannotated constant), **handed off** (slice 6), or **error** (already reported, silent from then on).

## Typing rules

The [reference](../language/reference.md) decides. This section fixes the direction of inference and the places where the reference is silent. Rulings marked **R** are new, and are listed again at the end for review.

### Expected and synthesized types

- A construct that has an expected type checks against it: annotations, parameters, fields, results, the right side of an assignment, elements of a typed array, payloads of a typed case.
- Otherwise it synthesizes. Where operands or arms must have one type, one that can synthesize is typed first and its type is expected of the others, so `0 == count` and `count == 0` check alike.
- `.case` needs an expected enum type, else NX0405. `[]` needs an expected array or view type, else NX0405.
- A `let` or `var` with no annotation whose type could come only from integer or float literals and untyped constants is NX0405. `let x = 5`, `let x = 1 + 2` and `let xs = [1, 2]` are; `let done = false` and `let text = "café"` are not, and `let xs = [a, b]` is `[T; 2]`.
- `Option.none` or `Result.err(e)` with no expected type, where a type argument has no source, is NX0405. `Option.some(x)` takes `T` from `x`.
- **R1.** The same kind of expression in a place that binds nothing and expects nothing (`print(1)`, `_ = 1`, `1 < 2`) is `i64`, or `u64` if it does not fit, and `f64` for a float.
- **R2.** An unannotated `const` made of literals has no type of its own and takes the type of each use (reference). An integer literal where a float is expected, or the reverse, is NX0401.
- A negated literal is checked as one value, so `-128` fits `i8` and `-1` does not fit `u8` (NX0403).

### Conversions and operators

- `T(x)` follows the conversion table and the identity `T(x)` with `x: T`, for every scalar `T`. Anything else is NX0403. A literal argument takes type `T`.
- Operators follow [conditions and operand types](../language/reference.md#conditions-and-operand-types). Compound assignment follows its operator. A `for` range follows [for ranges](../language/reference.md#for-ranges). A binary node keeps no operator position, so a diagnostic "at the operator" finds its line by lexing the source between the two operands.
- **R3.** Unary `-` applies to signed integers and floats. On an unsigned type it is NX0404.

### Views, arrays and indexing

- A view is formed from an array or `Buffer` only at the sites of [forming a view](../language/reference.md#forming-a-view): an argument for a `read` `View<T>` parameter or an `edit` `ViewMut<T>` parameter, a `let` or `var` initializer, and a returned value. Parentheses, `match` arms and `catch` fallbacks pass the site through.
- **R4.** A `ViewMut<T>` does not convert to `View<T>`, and a `take` parameter of view type gets no conversion. Both are NX0401, because no table lists them.
- Forming a `ViewMut<T>` from a `View<T>` or `str` is not a type error here. The reference makes it NX0207, so slice 5 records the conversion and slice 8 reports it.
- `v[i]` and range bounds are `usize` (else NX0406). Constant indexes and bounds on fixed arrays are checked (NX0406). A range gives `View<T>`, a range of `str` gives `str`, and a from-end bound `^n` is a `usize` that is not checked when constant. A range of a `ViewMut<T>` is typed as `ViewMut<T>` and left to slice 8, which rejects passing one from a `read` parameter (NX0207).
- **R5.** Indexing a `str` is NX0404. A spread `..a` accepts a fixed array and adds its length; anything else is NX0401.
- `get` needs a `Copy` element (else NX0401). `v[i]` of a non-`Copy` element is left to slice 8 (NX0211).

### Calls, literals and patterns

- **R14.** A written type has exactly the type arguments its name takes: one for `View`, `ViewMut`, `Buffer` and `Option`, two for `Result`, one per generic parameter for a struct or enum, and none for any other type, an alias or a generic parameter. Otherwise NX0401 at the written type.
- A wrong number of arguments, a call of something that is no function, and a module, type, constraint or uncalled function used as a value are NX0401.
- `print` takes an integer, `bool`, `str` or payload-free enum, and `expect.equal` two integers or two `bool` values, as the appendix says. Anything else is NX0401.
- Struct literals: NX0407 for a missing, repeated or unknown field and for a literal of something that is no struct. A field default is checked against the field type.
- A `match` scrutinee is an enum, `Option` or `Result` (**R6:** else NX0401). Exhaustiveness covers nested patterns and is reported once, at `match` (NX0402). A case that does not exist is NX0301, a case of another enum or a wrong payload count NX0401.
- **R7.** A `match` whose exhaustiveness search passes a fixed work limit is reported with a new compiler limit, NX0408, like NX0104. The search is exponential on adversarial patterns.
- **R8.** A struct or enum that contains itself by value, directly or through arrays, `Option`, `Result` or other such types, is NX0401. Containment through `Buffer` or a view is fine. A cycle of type aliases is NX0401 too. Each cycle is reported once, in the first declaration on it in diagnostic order, at the field type, payload type or alias target that leads on round the cycle. Both count as signature errors, so no body is checked.

### Results, `throw` and `return`

- A call of a `throws(E)` function without `?` has type `Result<T, E>`.
- `?`, `throw` and the return forms follow [errors, results and discarded values](../language/reference.md#errors-results-and-discarded-values) (NX0502, NX0503, NX0504). A path reaches the closing `}` unless every way through ends in `return` or `throw`: a block, an `if` with an `else`, or a `match` whose arms that can be taken all do (an arm that the arms before it leave no value cannot; owner, 19 December 2026). A `for` can always be passed.
- `catch` needs a `Result` (else NX0401). A fallback expression has the success type (NX0401). `|name|` binds the error.
- **R9.** A `catch` block is accepted when it cannot complete normally (it returns or throws on every path) or when the success type is `void`. Otherwise it is NX0401, because a block has no value. This gives the explicit conversion of an owned result that the backlog asks for:

```nex
let file = File.open(path) catch |err| { throw .open_failed }
```

- **R10.** A result must be handled on every path that leaves its scope normally or by `return` (NX0501). A path that leaves by `?` or `throw` is not counted. Handling is `?`, `match`, `catch`, `_ =`, `return`, passing it as an argument, or storing it in a field, element or payload. Moving it to another binding, directly or through parentheses or a `match` arm value, hands the duty to that binding. An expression statement of type `Result` is NX0501, a `match` included. The rule covers `let`, `var` and `take` parameters. It is reported at the `let` or `var`; for a parameter at the `return` or closing `}` that drops it, so that it is not a signature error; and for an unhandled `var` that is assigned over, at the assignment.
- **R11.** A member access on a `Result` value is NX0501 at the member, and counts as that result's one diagnostic.

### Constants

- A `const` initializer and an array length are built from literals, constants, operators, parentheses, numeric conversions, `len` of a constant array, and array, struct and case literals of such parts. Fields and elements of constant aggregates are constant too. Anything else is NX0701. **R12:** a cycle of constants is NX0701, once, at the initializer of the first constant on it in diagnostic order.
- Overflow and division by zero in them are NX0702. Every operation on typed integers is range-checked, so `const x: u8 = 200 + 100 - 100` is NX0702; a single literal that does not fit, as in `const x: u8 = 256`, stays NX0403. Untyped constants are evaluated exactly and checked at each use. An integer magnitude over 4,096 bits is NX0702: a limit of this compiler, not a rule of the language (accepted by the project owner, 18 December 2026). Floats use IEEE 754 `f32` and `f64`.
- **R15.** In a constant, `/` truncates toward zero and `%` takes the sign of the dividend. The reference does not say.
- `comptime assert` needs a constant `bool`: false is NX0703, not constant is NX0701.
- Arithmetic outside these places is not folded.

### Built-in members

The built-in table gains parameter types, with the element and error types of `View`, `ViewMut`, `Buffer`, `Option` and `Result` substituted. It gains no modes and no origins (slice 8). **R13.** A member that the appendix does not describe is NX0301, `u32.max` included, until a library slice defines it.

## Deferred lookups of slice 4

| Reason | Ends as |
|---|---|
| `unknown_receiver` | Resolved from the receiver's type, or NX0301 or NX0302. Silent after an error type. Handed off if the type is handed off |
| `leading_dot_case` | Resolved from the expected type, or NX0405, NX0301 or NX0401. Under `throw`, a wrong case or payload is NX0503 |
| `generic_type` | A generic parameter used as a value: NX0401. A member of the result of a generic call is looked up again with the substituted type, because slice 4 saw only `T`. A member of a value whose type stays `T`, of a generic `impl`, or a literal or pattern of generic type: handed off |
| `result_value` | NX0501 (R11) |
| `wrong_kind` | As a value: NX0401. A struct literal of a non-struct: NX0407. A constraint, conformance or `impl` interface that names no interface: handed off |
| `library_member` | NX0301 (R13) |
| `later_rule` | NX0503 (unknown case under `throw`), NX0407 (unknown field), NX0401 (alias cycle) |

A missing name is reported once for each module, type and name, as slice 4 does.

## Handoffs to slice 6

The checker returns them as a list of places with a reason, and a test asserts that nothing else is left open.

| Slice 5 does | Slice 6 does |
|---|---|
| Treats a generic parameter `T` as its own type, so `return 1` for a result `T` is NX0504 | Checks operators, conditions, methods and static members on `T` against constraints |
| Infers `T` of a generic function and substitutes it in the result: from typed arguments first, then from the expected result type; if only untyped literals fix it, as for any literal (NX0405 or R1). Two types for one `T` are NX0401 | Checks constraints (NX0601) and view type arguments (NX0602), and lists instances |
| Marks as handed off: fields, cases and literals that depend on the parameters of a user-declared generic struct or enum, members that only a generic or array `impl` supplies, and a `T` that no argument fixes | Substitutes user-declared generic types and brings generic `impl` methods into lookup |
| Leaves conformances and interfaces unchecked | Checks them |

## Proposed rulings for ADR 0011

The ADR stays **Proposed** until the owner reviews it. These are recommendations. Approving this spec lets slice 5 build the behaviour below; it does not accept the ADR.

| Question | Proposed ruling | Effect on slice 5 |
|---|---|---|
| E1. A corpus form for NX0306 | Defer until a corpus program needs it | None |
| E2. A junction as the source root | Keep following it: the user chose that path | None |
| E3. Built-in modes and parameter types | Slice 5 adds parameter types and generic results, slice 8 modes and origins. Amend the slice 4 sentence | Table and a table-driven test |
| E4a. Is an interface name a value type? | No. Writing one as the type of a value is NX0401 | Rejects the signature or annotation |
| E4b. A generic parameter as an expression | A type used as a value: NX0401. A member of it is handed off | As in the table above |
| E4c. `impl` for an array type | Amend the slice 4 spec to match the reference: arrays stay outside the member namespace | Such members are handed off |
| Name order in expressions | Search generic parameters before the module namespace, as type positions do, because they are the nearer declaration | Small change in `nex_names`, with a test |
| `FnInfo::self_generic` | Remove it: nothing reads it | Cleanup |
| A private import inside a binding cycle | Confirm: silent apart from NX0304 | None |

## Documents and corpus

- Reference: add R1 to R15 where they are language rules (R7 is a compiler limit).
- [Diagnostic codes](../contracts/diagnostic-codes.md): widen NX0401, NX0404, NX0407, NX0501, NX0701 and NX0702 to the cases above, add NX0408.
- [Architecture](../architecture.md): the implemented pipeline and the new target.
- Corpus: add a `pass/` program that converts an owned error with a `catch` block and transfers the file once, a `fail/` program with a mismatched fallback, and one program for each of R8, R10 and R11. Update `coverage.txt` and the case counts.

## Testing

- Every rule gets a unit test first: the accepted form, and the rejected one with its code and line.
- The corpus runner expects NX04xx, NX05xx and NX07xx. All `pass/` cases and the slice 6 and 8 `fail/` cases must stay silent here.
- A test-only dump of the type tables checks determinism and that every value expression of the accepted corpus has a type or a handoff.
- One error type imported under two names still propagates through `?`.
- "Public functions require explicit types": the grammar already requires parameter types and an omitted result means `void`, so the test is that `return 1` with no result type is NX0504.
- Depth and scaling tests for deep expressions, long `if` chains, long alias and constant chains and wide matches.
- The usual gate: build, `ctest`, `format-check`, and `tidy` once at the end.

## Left to the builder

The layout of the files in `compiler/analysis/`, the interner, the exhaustiveness algorithm, the work limit's value, the message wording, and the order in which the plan builds the rules.

## Rulings to check

R1 untyped literal default · R2 int and float literals do not cross · R3 no unary minus on unsigned · R4 no `ViewMut` to `View` · R5 `ViewMut` ranges, `str` indexing, spreads · R6 non-enum scrutinee · R7 match work limit · R8 self-containing types · R9 `catch` blocks · R10 which paths must handle a result · R11 member of a `Result` · R12 constant cycles · R13 undescribed built-in members · R14 type argument counts · R15 constant division · and the ADR 0011 proposals, above all E4a (no values of interface type) and the name order.
