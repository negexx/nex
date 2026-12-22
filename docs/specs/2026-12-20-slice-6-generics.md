# Slice 6: generics with constraints

**Status** · Approved by the project owner, 20 December 2026. The approach, the two pull requests, the `Ordered` ruling and conformance of built-in types were decided by the owner on 20 December 2026. Slice 6 of the [master plan](2026-12-12-nex-master-plan.md), mode standard.

## Intent

Slice 5 types everything that does not depend on a type parameter and hands the rest to this slice ([ADR 0012](../decisions/0012-type-checking.md), section 7). Today `nex check` accepts wrong programs there: a `u8` field of `Box<u8>` returned as `u16`, `<` on an unconstrained `T`, a call of `min` with a struct, or `impl Closable for Log { }` where `Log` has no `close`. After this slice nothing is handed off: generic code is checked, and the generic instances that a package reaches are listed.

## Goals

1. Every handoff of slice 5 ends as a type, a check or a diagnostic. The handoff list is gone.
2. A generic body is checked once, against its declared constraints.
3. A generic call, type or literal is rejected when a type argument misses a constraint. `min` over a type without ordering is rejected at the call.
4. A declared conformance to an interface is checked. Matching methods without a declaration do not conform.
5. `nex check --emit=instances` lists the reachable instances.

## Non-goals

- Code generation and specialization (slice 13). Ownership, moves, borrows and origins (slice 8). Control-flow graphs (slice 7).
- A compare method for `Ordered`, and `@derive(Copy)`.
- New syntax. `compiler/frontend/` does not change.
- Timing or work counters in the checker.

## Anti-goals

A diagnostic on a valid program. One mistake reported twice. A second checker that types code again.

## Constraints

C++23 under the [C++ standard](../contracts/cpp-style.md). No new dependency. Deterministic output. No walk recurses on the input. The quadratic bounds that slice 5 measured for generic calls must not get worse. Builds, tests and `tidy` use at most 3 parallel jobs.

## Approaches

| Option | Trade-off |
|---|---|
| A. Substitute and check inside the slice 5 checker | One place types code. Many edits to slice 5, so more merge conflicts with slice 7 |
| B. A second pass over the finished tables | Leaves slice 5 alone, but an unknown type spreads through everything computed from it, so the pass would re-type most bodies |

**Chosen: A**, by the project owner. A temporary merge problem is better than two checkers for good. Checking each concrete instance separately, as C++ templates do, was ruled out: the master plan requires checking against constraints.

Instances are listed by a separate step after checking, over what the checker recorded.

## Generic types

- A field, method, case payload or pattern of `Box<u8>` has the types of the declaration with the arguments in place. This covers `match` exhaustiveness.
- A method of an `impl` whose target has type arguments, or is an array type, is found on that exact type only. This covers built-in targets such as `Buffer<u8>`. Its name must not be that of another member of the type: a field, a method of the body or of another `impl`, or a built-in member such as `len` (NX0303).
- A struct literal, a case or a static call of a generic type (`Box.of(x)`) infers the type's arguments as a generic call does: from the expected type, or from the values, together with the method's own. An argument that nothing fixes is NX0405, even one that the signature never mentions. The same holds for a generic call such as `first([])`.
- A static method that only `impl ... for Box<u8>` has is reached through a name that fixes the arguments: an alias (`type Bytes = Box<u8>`), then `Bytes.make()`.
- Array lengths and `comptime assert` conditions that slice 5 could not evaluate are now evaluated and reported.
- The [known gaps](../decisions/0012-type-checking.md#consequences) of slice 5 that come from handed-off types are rejected.

## Type constraints

A constraint is `Copy`, `Ordered` or an interface. A name of anything else in a constraint, conformance or `impl` position is NX0401. A type parameter satisfies exactly the constraints that it declares.

| Constraint | Satisfied by |
|---|---|
| `Copy` | The types marked Yes in [copy types](../language/reference.md#copy-types). No struct, since `@derive(Copy)` does not exist yet |
| `Ordered` | `i8` to `i64`, `u8` to `u64`, `isize`, `usize`. Not `f32` or `f64`: that is the explicit policy for floats |
| An interface `I` | A type that declares `I`, by `: I` or by `impl I for` it |

- A type argument that misses a constraint is NX0601, at the call, the written type or the literal.
- A view-bearing type argument of a user-declared generic function, struct or enum is NX0602, reported before NX0601. `Option` and `Result` are built in and keep holding views.

| Written type | Outcome |
|---|---|
| `Box<View<u8>>` | NX0602 |
| `Box<Option<View<u8>>>` | NX0602 |
| `Option<View<u8>>` | Accepted |
| `Result<View<u8>, IoError>` | Accepted |

- Declaring `Ordered` or `Copy` for any type (`struct V: Ordered`, `impl Ordered for V`) is NX0604. The owner ruled this for `Ordered` until a compare method exists.

## Inside a generic body

Only what the constraints give is accepted.

| On a value of type `T` | Needs |
|---|---|
| `<`, `<=`, `>`, `>=` | `T: Ordered` |
| `return` of it from a `read` or `edit` parameter, or from a part of one or of `self` | `T: Copy` |
| `get` on elements of `T` | `T: Copy` |
| A method call `x.f()` or a static call `T.f()` | A constraint interface with that signature |

An operator, condition or built-in argument that no constraint justifies is NX0404. A member that no constraint supplies is NX0301. Where two constraints give one method name with different signatures, a use of that name is NX0401.

Every other move of a `T` is left to slice 8, which treats a `T` without `Copy` as not `Copy`.

A call through a constraint has the parameter types, modes, result and `throws` of the interface signature, so result handling and `?` apply as usual.

A static call needs an implementation: `T.f()` through a constraint, or `Type.f()` on a type that has it. A call through the interface's own name, `Factory.create()`, is NX0401.

## Results through type parameters

A type argument may be a `Result`, and the duty to handle it must survive inside the generic:

```nex
fn sink<T>(take value: T) { }

fn example(take file: File) {
    sink(file.close())      // NX0501: sink drops its T
}
```

The body is still checked once. It is checked for result handling as if every value of a bare `T` were a `Result`, and what that would report is recorded as a condition on `T`: this `T` must not be a `Result`. No diagnostic is raised there.

- A call, type or literal that makes such a `T` a `Result` is NX0501, reported there, with the place in the body that drops it as a related location.
- A generic that passes its `T` on as that parameter takes on the condition, so the conditions are solved over the whole call graph, recursion included.
- `_ = value`, `return`, passing the value on and storing it handle it, as for any `Result`. So `sink` written as `_ = value` accepts one.
- A call through a constraint to a generic method cannot take a `Result` as a type argument (NX0501), because the implementation is not known.

## Conformance

The same rules hold for built-in and user-declared types. For each method signature of a declared interface the type needs one method of that name (from its body, from an `impl`, or built into the type) with:

- the same receiver (`read`, `edit`, `take` or `static`),
- the same number of parameters, with the same types and modes,
- the same result type and the same `throws`,
- the same number of generic parameters, with the same constraints in order.

Parameter names and attributes do not matter.

**Privacy.** The method must be visible from the module that declares the conformance: it is `pub`, built in, or declared in that module. A private method of another module is NX0302 at the interface name. So a module can conform its own private methods, which are then callable through the interface, and no other module can expose them.

A missing or different method is NX0603, once per method, at the interface name of the declaration. A second declaration of one interface for one type is NX0303. A broken conformance still counts for constraints, so one mistake is reported once. `from` clauses in interfaces are compared by slice 8.

### Built-in types

The built-in table of `nex_names` records the receiver mode and the parameter modes of each method, as the [described signatures](../language/reference.md#described-signatures) give them: `close` is `take`, `clear`, `try_reserve`, `push_reserved` and `try_push` are `edit`, the value that the last two store is a `take` parameter, `File.open` is `static`, and the rest are `read`. So this is accepted:

```nex
import std.fs.{File, IoError}

interface Closable {
    take fn close() throws(IoError)
}

impl Closable for File { }
```

A method that needs a `Copy` element (`get`) counts only where the element is `Copy`. A field such as `len` never satisfies a method. In this slice only conformance reads the modes. Slice 8 enforces them.

## Instances

An instance is a generic function, method or type with concrete type arguments.

- **Roots** are all code and declarations that are not generic: functions and their signatures, methods (those of concrete `impl`s too), test blocks, fields, payloads and constants. A package needs no `main`.
- The listing follows calls from the roots, including calls through constraints and calls inside instances.
- A type instance is reached when a root or a reached instance has a value or a written type of it, or when it is a field or payload of a reached type instance.
- Only instances of the package's own declarations are listed, not `Option<u8>` or `Buffer<u8>`.
- `--emit=instances` prints one line for each instance, module-qualified and sorted. It is text for people, not a stable format. It cannot be combined with `--json`, as for the other forms. Without it nothing is printed.
- Instances are told apart by their declaration and argument types, never by their text. A line spells module-qualified arguments and is cut as type names in messages are, at 200 bytes, since a few nested arguments can spell exponentially long. Lines that would then be equal are numbered in the order their instances were first reached, which is the same on every run.
- `nex check` computes the set even without `--emit`, because the set need not end: a generic function may call itself with a larger type, and `struct L<T> { next: Buffer<L<Option<T>>> }` holds one. Past 10,000 instances, what asked for the next one (a call, a literal or a field type) is NX0605, a limit of this compiler.

```text
fn lib.min<u32>
method lib.Box<u8>.get
type lib.Box<u8>
```

## What slice 7 sees

The type tables stay keyed as they are. A generic body's types name its type parameters. New, additive fields record the type arguments of each generic use. In a program with no diagnostic no recorded type is `handed_off` and no length is open. The `TypeKind` enumerators stay, so code that switches on them still builds; inference may still use `handed_off` inside. Whichever of slices 6 and 7 merges second adapts to the first. Changes to `compiler/names/` and `tools/nex/check.*` stay small and additive, since `refactor/slice-4` also touches them.

## Components

| Part | Change |
|---|---|
| `compiler/analysis/` | Substitution, constraint and conformance checks, the instance step. Handoffs and what only they needed are removed |
| `compiler/names/` | A query for the constraints of a generic parameter and the signatures of an interface. Receiver and parameter modes in the built-in table (ADR 0011, E3) |
| `tools/nex/` | `--emit=instances` |

## Delivery

Two pull requests, each passing the whole gate.

1. **Generic types.** The "Generic types" section. No handoff for a generic type, literal, pattern or `impl` remains.
2. **Constraints.** Everything else. The handoff list is removed. Corpus and documents are completed.

## Documents and corpus

- Reference: amend [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints), which today lets a struct satisfy `Ordered` by declaring it. Add conformance and its privacy rule, the body rules, results through type parameters, static calls through an interface name, NX0602 for generic types and the instance limit.
- [Diagnostic codes](../contracts/diagnostic-codes.md): widen NX0302, NX0303, NX0401, NX0404, NX0405, NX0501, NX0601 and NX0602. Add NX0603, NX0604 and NX0605.
- ADR 0014 records the decisions taken while building. Update the architecture and the roadmap.
- The corpus runner expects NX06xx. New cases: `min` with `f64`, a satisfied interface constraint, a missing method, conformance by accident, a declared `Ordered`, `File` as `Closable`.

## Testing

Test first, the accepted and the rejected form of each rule with code and line.

- The three master plan boxes and [SEM3](../backlog.md#semantic-checks): every former handoff resolved or diagnosed, a valid ordered scalar, a missing constraint, an unsupported operator, a forbidden view, and the exact instance set of a hand-checked fixture.
- The known gaps of ADR 0012, each now rejected.
- The built-in modes against the reference, table-driven. A built-in method with the wrong mode in the interface is NX0603.
- Scaling tests for many instances, deep substitution, the instance limit and arguments that spell past 200 bytes.
- A private method conformed from its own module (accepted) and from another (NX0302).
- A `Result` as a type argument: dropped directly, through two generics and through recursion (NX0501); handled (accepted).
- The four written types of the view table.
- The slice 5 test of a static call through an interface name now expects NX0401.
- Build, `ctest`, `format-check`, and `tidy` once at the end of each pull request.

## Left to the builder

File layout, the substitution and instance data structures, message wording, the order inside each pull request, and the order of the instance listing.

## Rulings to check

These are proposals of this spec that the reference does not settle. The owner reviewed them on 20 December 2026; G1, G4 and G8 now hold the changes that the review asked for.

| # | Ruling |
|---|---|
| G1 | NX0602 also applies to generic structs and enums, so `Box<View<u8>>` is rejected, while the built-in `Option` and `Result` keep holding views. The reference names generic functions only |
| G2 | `Ordered` gives the four order comparisons, not `==` or `!=` |
| G3 | A conforming method matches the signature exactly. A method that cannot fail does not satisfy a `throws` signature |
| G4 | A method without `pub` satisfies an interface only where the conformance is declared in the method's own module |
| G5 | `get` satisfies an interface only for a `Copy` element, and a built-in field satisfies no method |
| G6 | `Copy` cannot be declared by conformance, as `Ordered` cannot |
| G7 | Every non-generic function is a root, called or not |
| G8 | The instance limit is 10,000, with printed names cut at 200 bytes and equal lines numbered |
| G9 | A method of an `impl` for `Box<u8>`, an array or a `Buffer` may not take the name of another member of that type. Today such a program is accepted and the field or built-in wins |
