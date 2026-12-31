# 0012 · Type checking

**Accepted** by the owner on 22 December 2026 · written 19 December 2026 · Slice 5, type checking. The acceptance includes the spec's rules R14 and R15.

Amended by [ADR 0021](0021-feature-audit-rulings.md), rulings 4 and 7. Not implemented.

This record fixes the decisions that slice 5 took inside the approved [spec](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-18-slice-5-types.md) and [plan](https://github.com/negexx/nex/blob/765a180/docs/plans/2026-12-18-slice-5-types.md), and the rulings made while building it. It describes the code of the slice. `nex check` now checks syntax, names, types, result handling and required constants. At that time there was no generic constraint checker, no ownership checker and no code generation. Nothing here is a benchmark. Where this record and the spec differ, the spec is the approved text.

## Context

Slice 4 stops at names. A member of a value of unknown type is deferred, and a program with a type error exits 0. Slice 7 needs the type of every expression. Slice 6 needs to know what was left open for it.

## Decision

### 1. The checker is a library of its own

`nex_analysis` in `compiler/analysis/` (namespace `nex::analysis`) links `nex_names`, `nex_frontend`, `nex_support` and `nex_options`, and nothing else. It never touches the file system. `compiler/frontend/` did not change. Typing is bidirectional and local: an expected type flows down, a synthesized type flows up, and nothing is unified over a whole function. No walk recurses on the input.

The driver runs it after a resolution with no error, so `nex check` stops at the first stage that reports: reading, parsing, names, then types. Within types, a rejected signature stops before any body. Type diagnostics are ordered by module path and start offset, and `--max-errors` limits them once for the package.

### 2. The lookup interface

The checker asks `nex_names` and does not copy its rules. `names::Queries` (`compiler/names/queries.hpp`) answers read-only questions about a finished resolution: the member of a type, visibility from a module, the end of an alias chain, the symbol of a written type, the parameters and `self` of a function, the symbol declared at a site and the target of an `impl`. A use that slice 4 resolved is taken as it is. The built-in table gained parameter types.

### 3. Side tables

The syntax tree does not change. `Analysis` holds an interned `TypeTable`, so two types are the same exactly when their IDs are equal, and one `ModuleTypes` for each module, keyed by syntax IDs:

| Table | Key | Holds |
|---|---|---|
| `expressions` | `ExprId` | The type, and the type it is converted to where a view is formed |
| `targets` | `ExprId` of a call, member, case or literal | What it names |
| `patterns` | `PatternId` | The case that a pattern names |
| `paths` | `ExprId` of a path | The target and type of each segment |
| `bindings` | `let`, `var`, `for`, pattern, `catch` or parameter | The type of the binding |

(Slice 6 removed the handoffs, see [ADR 0014](0014-generics.md).) It also holds the diagnostics, whether a signature was rejected, and the **handoffs**: the places left to slice 6, each with a module, a span and a reason (`generic_operation`, `generic_member`, `generic_impl_member`, `generic_literal`, `unfixed_parameter`, `unchecked_interface`, `unevaluated_constant`). Two types say nothing: `error`, which is already reported, and `handed_off`.

### 4. Decisions of the plan

| # | Decision |
|---|---|
| D1 | Where a diagnostic sits: NX0401 at the argument, initializer, operand or operator that has the wrong type; NX0402 at `match`; NX0403 at the literal or conversion; NX0404 at the operator or the condition; NX0405 at the initializer or the `.case`; NX0406 at the index or bound; NX0407 at the named field, or at the literal for a missing one; NX0408 at `match`; NX0502 at `?`; NX0503 at `throw`; NX0504 at `return` or the closing `}`; NX0702 at the operator or initializer; NX0703 at `comptime`. |
| D2 | `error` and `handed_off` are compatible with every type and never cause a diagnostic. |
| D3 | Integer constants are exact, so `18446744073709551615 + 1 - 1` is a `u64` value. A magnitude over 4,096 bits is NX0702: a limit of this compiler, accepted by the project owner on 18 December 2026. |
| D4 | An array constant is kept as its elements and spreads and is never expanded. A length that does not fit 64 bits is NX0702. |
| D5 | The match work limit is 100,000; one unit is one row placed in a specialized matrix. A matrix that a row already covers takes no more rows, and they cost nothing. `Options` can lower it for tests. |
| D6 | A signature diagnostic is one in a place of decision D9 of [ADR 0011](0011-names-and-modules.md) (a parameter, result or `throws` type, a struct field or an enum payload), an alias target, or a containment or alias cycle. After one, no body, module constant or `comptime assert` is checked. |
| D7 | A struct or enum type carries its type arguments, so `Pair<u8>` and `Pair<u32>` are different types. Whatever needs substitution is handed off. |
| D8 | Spec R14: a written type has exactly the type arguments its name takes. Otherwise NX0401 at the written type, and the type is `error`. Every written type goes through one function. |
| D9 | Spec R15: constant `/` truncates toward zero and `%` takes the sign of the dividend. An untyped constant is checked only where it is used: a value that does not fit is NX0403 at the use. |

### 5. NX0408, a `match` too large

The search for a missing case is exponential on adversarial patterns. Past 100,000 units of work (D5) the `match` is reported with NX0408 and is not judged. It is a limit of this compiler, like NX0104, and not a rule of the language.

### 6. Rulings made while building

These are cases that the spec and the reference left open. The [reference](../reference.md) now says most of the language rules among them, labelled Draft. Some are recorded here only, such as the rulings on `E.bad()`, `.none()`, an `.ok` with no parentheses and `str(s)`.

- **Containment through an alias (R8).** Aliases are transparent for containment. The declarations of a containment cycle are its structs and enums, so `type R = [S; 1]` with `struct S { x: R }` is reported at the field. "At the alias target" applies to alias cycles.
- **A wrong return value for a generic `T`** is NX0504, as every wrong return value is.
- **Cases that are no function.** `E.bad()`, `.none()` and `Option.none()` are NX0401, a call of something that is no function. For `Result<void, E>`, `.ok()` and an `.ok` with no parentheses are both accepted.
- **View sites.** A site is a place of the implicit conversion of an owner or a static array literal to a view. Range forms and calls form views anywhere. An unannotated `let` or `var` initializer is a site: `catch` fallbacks and `match` arms there may form a view, from static data or an owner, once the success value or an earlier typed arm has given the view type. `_ =`, assignment, `take` parameters, fields and payloads are not sites. So the order of arms matters there: `.some(_) => view, .none => owner` is accepted, and the reverse is NX0401.
- **Results (R10).** Naming a result as a call argument handles it, even if a later argument returns, as in `two(r, g() catch { return })`. A value of a handed-off type that is bound to a declared `Result` binding carries the duty.
- **Constant `&&` and `||`** short-circuit. The right operand is still typed and must be a constant form, but is not evaluated. A constant index outside an array is found by typing, so NX0406 applies in the skipped operand too.
- **Literals and operands.** A literal array length over `u64` is NX0403. A negated literal is one value, so `-0` on an unsigned type is accepted. An operand that the operator does not take, such as a `bool` in arithmetic or ordering or a `str`, is NX0404, and two operands that the operator takes but that differ are NX0401. A `for` bound that is no integer is NX0401. A call of a type that is no scalar, such as `str(s)`, is NX0401.
- **Order of constants and lengths.** There is one need graph over constants, lengths and field defaults, built from the syntax and typed one strongly connected set at a time, needs first. Typing is the authority on what is needed. Where it reads something that is not typed yet, that becomes a need, what read it is typed again once it is, and the whole try is then dropped with all that it found. The next try has the need from the start. The first try that misses nothing is the result. A cycle of constants is one NX0701 at the initializer of its first constant in diagnostic order, and a cycle of lengths alone is one at its first length. A cycle of field defaults alone is no diagnostic until a constant reads it. A value that typing does not need makes a cycle only where evaluation reads it: there is none through the skipped operand of `&&` or `||`, or through a default that no constant reads.
- **Field defaults.** A default is always type-checked. It has to be a constant only where constant evaluation reads that field: `const d: S = S { }` is accepted when a default of `S` calls a function, and reading that field of `d` in a constant is NX0701. An overflow in a default that no constant reads is not reported.
- **`comptime assert`** of a condition that is not `bool` is NX0404.
- **Arms that no value reaches.** The owner approved on 19 December 2026 that such an arm is on no path. It is found once, when the `match` is judged, by the search of exhaustiveness.cpp run again with each row keeping its arm, under the same work limit (D5). The search is exact for case and wildcard patterns, and takes every type to have a value, so an arm that only a type with no value would keep out is taken to be reached. Where the `match` is not judged (§7, or an error in it) or the search passes the limit, every arm is taken to be reached. A case that no arm names costs more here than in the search for a missing case, so a `match` can be judged exhaustive and still pass the limit for this. An unreached arm is typed and reports its own diagnostics. For result handling it is read apart from the paths: a result held by a binding that it declares has to be handled, and what it does with a binding from outside, a result assigned to it included, is not looked at.

### 7. What slice 6 has to know

**Done in slice 6.** [ADR 0014](0014-generics.md) built every point below, and the handoff list, `Handoff`, `HandoffReason` and the open lengths no longer exist: an unfixed parameter is NX0405, a length that reads a value that nothing fixes is NX0405 or NX0701, lengths and assertions through generic parameters are evaluated, exhaustiveness looks into generic payloads, and what was joined and left open is compared. The text below is kept as the record of what slice 5 handed over.

- `first([])`, where nothing fixes `T`, is handed off as `unfixed_parameter`. Slice 6 must turn it into an error.
- An array length or a `comptime assert` that reads a handed-off value, directly or through constants, lengths or struct fields, is not evaluated. It has no diagnostic and an `unevaluated_constant` entry at the length or the condition. What is no constant form, a call of a function or a method among them, is NX0701 all the same, wherever it stands in the expression or in an initializer on the way to the value. The array of such a length is still an array: it has its element type and an open length (`TypeData::open_length`), so containment, element checks, indexing, ranges, spreads and view conversion are checked, and it is compatible with any length of the same element type. Only what depends on the length waits: a comparison of lengths, a constant bound against it, `len` in a constant, and in a constant an index from the end or past the elements. Slice 6 must evaluate these lengths after substituting, report them, and check the lengths that were accepted here. A constant that only holds a handed-off value has no such entry.
- Where values are joined into one type, the joined type takes each length that one of them knows and the others leave open, so two known lengths that differ are NX0401 in whatever order they stand. This holds for the elements and spreads of an array literal, the arms of a `match`, the fallback of a `catch`, the bindings of a type parameter, and what `Option.some`, `ok` and `err` take from an expected type. The view conversion recorded for an earlier arm, or for a `catch` fallback, can keep the open length, so slice 6 takes the length from the expression's type. The elements of a literal are joined under a declared element type too. So are the values assigned to a variable that was declared without a type, or to an element of it: its binding takes the lengths that they know, so slice 6 checks its initializer against the binding, and an expression typed before may keep the open length. A variable with a written type keeps it. Other values that are not joined, such as two arguments for a parameter of a declared type, are each accepted against an open length until slice 6 evaluates it. A type parameter of the receiver's type and one of the method are two types.
- A leading type that is left to slice 6, or a part of it that is, takes nothing from later values, and the joined type keeps it. The later values are still compared with each other, so `[h, x, y]`, `[h, 1, true]` and `[h, "a", x]`, where `h` is left to slice 6 and `x` and `y` differ in length, are NX0401. This holds for the elements and spreads of an array literal, the arms of a `match`, the arguments of the parameters of a generic function that are written with one type, and the values assigned to a variable or an element whose type holds such a part, compound assignments included. The comparison changes how no value is typed, and no recorded type: what an array literal, a `match`, or a `some`, `ok` or `err` case says of the parts that its own type leaves to slice 6 is kept beside the types, and only these comparisons read it. A number is compared where it is a literal, arithmetic or a constant of a number; an array that literals make, and what an index, a `match` or a call gives of literals, is not. A case written with a dot is NX0401 beside a value of a type that has no cases, as `.some(x)` beside `x`. The first value assigned to a variable or an element is compared with what the initializer says of it, so `var z = [h, x]` and then `z[0] = y` is NX0401. In a `match` that is all left to slice 6 and stands where a view is formed, the arms that can be viewed, an array, `Buffer`, view or `str`, are not compared with one another, since `let z = match k { .one => h, .two => x, .three => y }` is valid where `h` is a view; one of them and an arm that cannot be viewed, as `x` and `true`, are NX0401. Where literals alone give a value an i64, u64 or f64, that type is not compared, since nothing need have given it. A leading type in error takes nothing either, and it is reported already.
- Exhaustiveness for generic payloads that wrap `T` is not checked. With `enum Box<T> { full(Option<T>), empty }`, a `match` on a `Box<u8>` whose only arm is `.full(.some(v))` is accepted: a case pattern on a handed-off payload leaves the whole `match` unjudged. The handoff entries point at the pattern, not at the `match`.
- `Handoff::at` is the name of a member or case that is looked up, and spans from the type parameter to that name where the path goes through a type parameter. For the other reasons it is what is left open: an expression, a call or the name of an interface.

## Consequences

Slice 7 reads types and targets from the tables and needs no lookup of its own. Name resolution changed for the rulings proposed for [ADR 0011](0011-names-and-modules.md): generic parameters are searched before the module namespace in expressions, `FnInfo::self_generic` is gone, and the built-in table has parameter types. That record was accepted on 29 December 2026.

Known gaps of this version:

- A `const` whose value holds a default that is not constant is accepted while no constant reads that field.
- `nex check` accepts a `ViewMut<T>` formed from a literal, as it accepts one formed from a `View<T>` or `str`. Slice 8 must report each as NX0207.
- A member access of a result that was handled before it is reported in straight-line code, once for what a `var` was last given. What it was last given is counted in source order and is not merged where branches join, so an access in one branch can suppress the report of an access in another. The program is still rejected.
- An untyped float constant is held as `f64` and rounded again for `f32`, so at an exact `f32` rounding tie it can differ from the same literal written directly as `f32`: after `const n = 3.4028235677973366e38`, `const y: f32 = n` is NX0403, while the literal is accepted.
- What has to be of one type is compared where it is joined or assigned, and as far as what the checker keeps of each value says it. Slice 5 accepted these, where `h` was left to slice 6 and `x` and `y` differ in length: two variables that are tied only by a value, as `var u = z` before `z = x` and then `u = y`; `z.a = x` and `z.a = y` for a field of a generic struct; assignments at two depths, as `var z = [h]`, then `z[0] = x` and `z = [y]`; two cases that hold different types, as `[h, .some(x), .some(y)]`, or `var z = Option.some(h)` and then `z = .some(x)` and `z = .some(y)`; what a struct literal or a case of a user enum holds; a number that literals give through an array, an index, a `match` or a call, as `[h, [1, 2][0], true]`; a number that does not fit what a later value says, as `[h, 300, byte]`; two arms that can be viewed, at a view site, that no one view takes, such as a `[u8; 2]` and a `[bool; 2]`; and `var z = match k { .one => h, .two => x, .three => x }` and then `z = y`, where the initializer is such a site. Slice 6 types what `h` stood for, so there is no value left to slice 6 and these are compared as any others are; this list was not checked one case at a time.
- A generic call that matches a type naming a type parameter twice, such as a parameter of type `Pair<T, T>`, matches it leaf by leaf. Each call then costs up to the size of that type after aliases are expanded, less the parts that are the same on both sides and name no type parameter.
- A generic call that matches a type naming the parameters in an order far from the declared one, such as the bit-reversed order, can cost all of them. An order that only interleaves two halves was linear in the programs measured.
- n such calls with n type parameters take quadratic time in both cases, and memory grows linearly.
- Constant expressions with many needs that typing alone finds one after the other cost quadratic time.
- The quadratic costs are in the [backlog](../backlog.md).
- [ADR 0014](0014-generics.md) supersedes section 7 and every known gap of this record that came from a handed-off type: the handoff list is gone and slice 6 reports what it left open. That record also holds the cost of a field that names many parameters.
