# 0006 · Origin clause for returned views

**Accepted** · 13 December 2026 · Nex Draft 0.2

Amended by [ADR 0021](0021-feature-audit-rulings.md), ruling 9 (implemented, [ADR 0023](0023-call-loans.md)), and by [ADR 0038](0038-static-origin-and-receiver-borrows.md) (`from static` implemented, the receiver rule not). ADR 0038 makes a `read` or `edit` receiver a possible origin whatever its type holds. It also adds `from static`, which may be written where no parameter is eligible, so `from` is then no longer always an error there. `from` may also name any `read` or `edit` parameter, whatever its type holds; inference from parameters does not change. See the rows on eligible parameters below.

## Context

`Nex.md` proposes that a returned view inherits its source when a function takes one eligible borrowed input. With several plausible sources, "a public signature can identify one", which `select_field` does with `from input`. The text leaves several points open: what makes an input eligible, what happens with no source or with two, whether several sources are allowed, and how the clause interacts with `Option` and `Result`. Slice 8 builds the check and the conformance corpus needs rejected programs, so the rules are fixed here. The [grammar](../reference.md#functions-and-methods) already contains the clause: `-> T from name`, after the result type and before `throws`.

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| What does `from` name? | Exactly one parameter. A method may write `from self` | The clause is part of the public signature and is exported in the module interface, so callers are checked without reading the body |
| Which parameter can be an origin? | One that is `read` or `edit` and contains borrowable storage | A `take` parameter is an error. So is a `Copy` scalar parameter. A `take fn` receiver cannot be named by `from self` |
| A result with no borrowed content | `from` on it is an error | `-> usize from input` is rejected |
| One eligible parameter, no `from` | The result inherits that parameter | `payload` needs no clause |
| Two or more eligible parameters, view-bearing result | `from` is required | `select_field` needs it. A function with two view parameters and a view result is rejected until it names one |
| Zero eligible parameters, view-bearing result | Allowed only when every return path returns static data. In the first version that means string literals and array literals whose elements are all literals, including `[]`. A view derived from a local, or from an array literal with a non-literal element, is NX0202 | `fn name(e: DecodeError) -> str` that returns literals is accepted, and so is one that returns `[]`. Nothing can be named, so `from` is an error here |
| A `ViewMut` result | It needs an `edit` origin, named or inferred | `-> ViewMut<u8>` from a `read` parameter is rejected |
| Error types | The type in `throws(E)` holds no views | An `E` with a view-typed field is rejected, so an origin never has to name an error-side view |
| `Option` and `Result` | The origin covers the view inside them, on the success side | `Option<View<u8>>` and `-> View<u8> throws(E)` keep the dependency. Matching the result and taking subviews keep it too |
| Several sources | Not allowed in the first version | `from a, b` is a syntax error. Use a source identifier and a range, an owned value, or a consumer called while the input is still borrowed |

Two terms follow from `Nex.md` and are not new rulings. A *view-bearing result* is a `View<T>`, a `ViewMut<T>` or a `str`, alone or inside `Option` or `Result`. A struct that stores a view is an arbitrary stored borrow, which `Nex.md` leaves outside the first safe subset. A parameter *contains borrowable storage* when its type is a view, a `str`, a fixed array or an owner of contiguous storage such as `Buffer<T>` or `String`. The reference's [Views and origins](../reference.md#views-and-origins) section lists the exact type families.

## Alternatives and follow-up

Named lifetime parameters were not adopted. `Nex.md` aims for ordinary code that names none, and its plan is to count how often programmers need the clause and its workarounds before adding them. Requiring `from` on every view-returning function was rejected, because the common one-source case would carry noise. Inheriting from every eligible parameter was rejected. A caller could not reuse `scratch` in `select_field` while still reading the result, and that is the reason the clause exists. A list of origins, `from a, b`, is the likely first extension. The checker should count programs that it rejects only for lack of several origins. An explicit static origin such as `from static` was considered for the zero-parameter case. Inference from the return paths covers the string-literal case without new syntax, and a later slice can add the explicit form if programs need it.

## Resolved cases

Three cases were not settled by the original ruling. Each was resolved when the grammar was reviewed.

**Static origin.** A function that maps an error enum to its name takes no borrowable input and returns a string literal. The reference says a literal denotes borrowed static text, and that a literal backing a view must outlive every use. The original ruling required `from` for zero eligible parameters, but `from` must name an eligible parameter, so no signature could satisfy it and every such function was rejected. The decision allows zero eligible parameters when every return path returns static data, meaning a string literal or an array literal whose elements are all literals, as the reference's static data rule defines it. The array form is needed by the `payload([0])` tests in `Nex.md`. A path that returns a view derived from a local is the escape error NX0202, which the [registry](../contracts.md#diagnostic-codes) lists.

**Mutable result from a shared origin.** The original ruling tied the origin to `read` or `edit` but not to the mutability of the result. A `ViewMut` result from a `read` origin would give mutation through a shared borrow. The decision requires an `edit` origin.

**Views in the error type.** "Inside `Result`" could mean the success payload only, or both. An error enum with a `View<u8>` field would add a second view-bearing position with no way to name its origin. `Nex.md` favours small allocation-free error values. The decision is that `throws(E)` types hold no views. Relaxing it later is compatible.

## Verification

In slice 8, check that `payload` is accepted without a clause and that `select_field` is accepted with one, and that a caller can use `scratch` while the result is live. Reject two eligible parameters with no clause, a `take` origin, a `Copy` scalar origin, `from` on a result that borrows nothing, several origins, an unknown name, `from self` in a function with no receiver, a `ViewMut` result from a `read` origin and an error type that holds a view. Accept a zero-parameter function that returns only string literals, and reject one that returns a view of a local with NX0202. Check on every return path, including early returns and the error path, that the returned view comes from the declared origin. Check across modules that the origin is read from the interface. The grammar's accept and reject lines for the clause are the slice 1 check. The conformance corpus has programs for some of these cases in `tests/conformance/pass/` and `tests/conformance/fail/`, under the `rule.origin-*` and `rule.viewmut-edit-origin` ids in `tests/conformance/coverage.txt`.

## Amendment: view holders (13 December 2026)

The branch review found that the reference's "Views stored in structs" section lets a struct that is not `pub` declare a view field, while the decision above treats a struct that stores a view as an arbitrary stored borrow outside the first safe subset. The two are reconciled as follows. The decision stands for the first safe subset and for `pub` types. The reference keeps the narrow *view holder* form (a non-`pub` struct, a local binding created in the same function by a struct literal, which cannot be returned, passed, moved or stored) as a **Prototype** extension beyond `Nex.md`, labelled as such in the reference, with no corpus program. A later slice decides whether to keep it, once a checker can prove the narrow form, or to remove it. Nothing in the first safe subset depends on it.

The view holder amendments here are superseded by [ADR 0022](0022-view-cuts.md): no struct holds a view. Under it, the storage of a named constant is static data too.

## Amendment 15 December 2026

The [ADR 0009 amendment of 15 December 2026](0009-ownership-rulings.md#amendment-15-december-2026) widens the holder: a struct is a view holder when any field's type contains a view, including through `Option`, `Result`, an array or another holder, and the holder rules apply to it whether or not it is `pub`.
