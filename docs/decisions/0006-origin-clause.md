# 0006 · Origin clause for returned views

**Accepted** · 13 December 2026 · Nex Draft 0.2

## Context

`Nex.md` proposes that a returned view inherits its source when a function takes one eligible borrowed input. With several plausible sources, "a public signature can identify one", which `select_field` does with `from input`. The text leaves several points open: what makes an input eligible, what happens with no source or with two, whether several sources are allowed, and how the clause interacts with `Option` and `Result`. Slice 8 builds the check and the conformance corpus needs rejected programs, so the rules are fixed here. The [grammar](../language/reference.md#functions-and-methods) already contains the clause: `-> T from name`, after the result type and before `throws`.

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| What does `from` name? | Exactly one parameter. A method may write `from self` | The clause is part of the public signature and is exported in the module interface, so callers are checked without reading the body |
| Which parameter can be an origin? | One that is `read` or `edit` and contains borrowable storage | A `take` parameter is an error. So is a `Copy` scalar parameter. A `take fn` receiver cannot be named by `from self` |
| A result with no borrowed content | `from` on it is an error | `-> usize from input` is rejected |
| One eligible parameter, no `from` | The result inherits that parameter | `payload` needs no clause |
| Zero eligible parameters, or two or more, with a view-bearing result | `from` is required | `select_field` needs it. A function with two view parameters and a view result is rejected until it names one |
| `Option` and `Result` | The origin covers the view inside them | `Option<View<u8>>` and `-> View<u8> throws(E)` keep the dependency. Matching the result and taking subviews keep it too |
| Several sources | Not allowed in the first version | `from a, b` is a syntax error. Use a source identifier and a range, an owned value, or a consumer called while the input is still borrowed |

Two terms follow from `Nex.md` and are not new rulings. A *view-bearing result* is a `View<T>`, a `ViewMut<T>` or a `str`, alone or inside `Option` or `Result`. A struct that stores a view is an arbitrary stored borrow, which `Nex.md` leaves outside the first safe subset. A parameter *contains borrowable storage* when its type is a view, a `str`, a fixed array or an owner of contiguous storage such as `Buffer<T>` or `String`. The reference's section on views and origins lists the exact type families.

## Alternatives and follow-up

Named lifetime parameters were not adopted. `Nex.md` aims for ordinary code that names none, and its plan is to count how often programmers need the clause and its workarounds before adding them. Requiring `from` on every view-returning function was rejected, because the common one-source case would carry noise. Inheriting from every eligible parameter was rejected. A caller could not reuse `scratch` in `select_field` while still reading the result, and that is the reason the clause exists. A list of origins, `from a, b`, is the likely first extension. The checker should count programs that it rejects only for lack of several origins.

## Open case

These cases are not settled by the ruling. The reference and the grammar leave them undecided.

### Static origin

Some functions return a view of static data and take no borrowable input. An example is a function that maps an error enum to its name and returns a string literal. The reference says a literal denotes borrowed static text, and that a literal backing a view must outlive every use. The ruling says zero eligible parameters with a view-bearing result require `from`, but `from` must name an eligible parameter, so no signature can satisfy it. The ruling as written rejects every such function. The options are a reserved origin for static storage such as `from static`, inference of a static origin when every return path yields static data, or a rule that such APIs fill a caller-supplied destination. The grammar accepts only a parameter name or `self` after `from`.

### Mutable result from a shared origin

The ruling ties the origin to `read` or `edit` but not to the mutability of the result. `-> ViewMut<u8> from input` with a `read` parameter would give mutation through a shared borrow. A proposal is to require an `edit` origin for a `ViewMut` result. This needs a decision before the checker.

### Views in the error type

"Inside `Result`" can mean the success payload only, or both payloads. An error enum with a `View<u8>` field would be a second view-bearing position with no way to name its origin. `Nex.md` favours small allocation-free error values, so a proposal is that `throws(E)` types hold no views.

## Verification

In slice 8, check that `payload` is accepted without a clause and that `select_field` is accepted with one, and that a caller can use `scratch` while the result is live. Reject two eligible parameters with no clause, a `take` origin, a `Copy` scalar origin, `from` on a result that borrows nothing, several origins, an unknown name and `from self` in a function with no receiver. Check on every return path, including early returns and the error path, that the returned view comes from the declared origin. Check across modules that the origin is read from the interface. The grammar's accept and reject lines for the clause are the slice 1 check. The conformance corpus gets programs for these cases in a later step. The three open cases have no tests until they are decided.
