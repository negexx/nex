# Diagnostic codes

Status: registry for slice 1. Each rejection rule in the language reference has a row.

## Scheme

A code is `NX` followed by four digits, `NXppnn`. `pp` is the phase group from the table below. `nn` runs from 00 to 99 within the group. The number says which part of the language a diagnostic is about, not the order in which the compiler reports it.

A code is never reused. A retired code keeps its row, and its Meaning starts with `Retired:`.

## Groups

| Group | Part of the language |
|---|---|
| 00 | driver and source input |
| 01 | lexical and syntax |
| 02 | ownership and borrowing |
| 03 | names and modules |
| 04 | types |
| 05 | errors and results |
| 06 | generics and constraints |
| 07 | constants and compile-time |
| 08 | attributes and foreign layout |
| 09 | tests |

## Registry

One row per code, in code order. `corpus_lint` reads every row that starts with `| NXnnnn |` and reports a second row for the same code.

A row means the rule is defined in the language reference. It does not mean that any compiler implements the rule, because no compiler exists yet.

| Code | Group | Meaning | Defined in |
|---|---|---|---|
| NX0101 | 01 lexical and syntax | Malformed token: a bad digit separator, a number that runs into a letter, invalid UTF-8, an unterminated string or comment, an unknown string escape, or a character that starts no token | Not named in the reference. The rules are in [Source text and comments](../language/reference.md#source-text-and-comments), [Literals](../language/reference.md#literals) and [Punctuation tokens](../language/reference.md#punctuation-tokens) |
| NX0102 | 01 lexical and syntax | Unexpected token or syntax error, including a line break the grammar does not allow, a keyword or reserved word used as a name, and `from` with more than one name | [Syntactic grammar](../language/reference.md#syntactic-grammar), [Newlines and statement continuation](../language/reference.md#newlines-and-statement-continuation), [Origin of a returned view](../language/reference.md#origin-of-a-returned-view) |
| NX0103 | 01 lexical and syntax | Expression statement that is not a call, a call followed by `?` or `catch`, or a `match` | Not named in the reference. The rule is in [Statements](../language/reference.md#statements) |
| NX0201 | 02 ownership and borrowing | Cannot mutate or invalidate an owner while a view of it is live | [Whole-owner conflicts](../language/reference.md#whole-owner-conflicts) |
| NX0202 | 02 ownership and borrowing | A view must not outlive its owner: a view of a local or `take` parameter returned or used after its owner ends, or a non-static view returned by a function with no eligible parameter | [A view must not outlive its owner](../language/reference.md#a-view-must-not-outlive-its-owner), [No eligible parameter](../language/reference.md#no-eligible-parameter), [Static data](../language/reference.md#static-data) |
| NX0203 | 02 ownership and borrowing | Use of a moved value: after a move, after a `take` argument of the same call, after a merge of branches or loop passes, or after `close` | [Use after move](../language/reference.md#use-after-move), [Moves across branches](../language/reference.md#moves-across-branches), [Moves in loops](../language/reference.md#moves-in-loops), [Consuming methods and close](../language/reference.md#consuming-methods-and-close), [Edit exclusivity](../language/reference.md#edit-exclusivity) |
| NX0204 | 02 ownership and borrowing | Conflicting access in one call: a `read` or `edit` argument followed by a `take` argument of one root, or two arguments of one root where at least one is `edit` | [Edit exclusivity](../language/reference.md#edit-exclusivity) |
| NX0205 | 02 ownership and borrowing | A returned view has an origin other than the declared or inferred one | [Origin of a returned view](../language/reference.md#origin-of-a-returned-view), [Every return must match the origin](../language/reference.md#every-return-must-match-the-origin), [Views through results, options and match](../language/reference.md#views-through-results-options-and-match) |
| NX0206 | 02 ownership and borrowing | Invalid or missing origin declaration: two or more eligible parameters with no `from`, a `from` that does not name an eligible parameter or the receiver of an eligible method, `from` on a result that holds no view, or a `ViewMut` result without an `edit` origin | [Two eligible parameters need from](../language/reference.md#two-eligible-parameters-need-from), [The from clause names one eligible parameter](../language/reference.md#the-from-clause-names-one-eligible-parameter), [ViewMut results need an edit origin](../language/reference.md#viewmut-results-need-an-edit-origin) |
| NX0207 | 02 ownership and borrowing | Mutation of a place that is not mutable: assigning to a `let`, `const` or `read` parameter, passing one as an `edit` argument, forming a `ViewMut` from one, or assigning to an `edit` `ViewMut` parameter | [Access modes and call sites](../language/reference.md#access-modes-and-call-sites), [Forming a ViewMut](../language/reference.md#forming-a-viewmut) |
| NX0208 | 02 ownership and borrowing | Disallowed view-holding type or escape: a view in a `pub` struct, an enum payload, an array or `Buffer` element, or an error type of `throws`; an `edit` parameter that holds a view; or a view holder used as a parameter, returned, stored in another value or moved | [Views stored in structs](../language/reference.md#views-stored-in-structs), [View holders stay local](../language/reference.md#view-holders-stay-local), [Edit parameters that hold views](../language/reference.md#edit-parameters-that-hold-views), [Error types hold no views](../language/reference.md#error-types-hold-no-views) |
| NX0209 | 02 ownership and borrowing | A read use of an owner while a `ViewMut` of it is live | [Edit exclusivity](../language/reference.md#edit-exclusivity), [Whole-owner conflicts](../language/reference.md#whole-owner-conflicts) |
| NX0210 | 02 ownership and borrowing | Partial move: a non-`Copy` field moved out of its struct, or a pattern that binds a non-`Copy` payload | [Partial moves](../language/reference.md#partial-moves), [Implicit transfer sites](../language/reference.md#implicit-transfer-sites), [Handling a result with match](../language/reference.md#handling-a-result-with-match) |
| NX0211 | 02 ownership and borrowing | Move of a non-`Copy` value that the function does not own: out of a `read` or `edit` parameter, or out of an element by indexing | [Implicit transfer sites](../language/reference.md#implicit-transfer-sites), [Bounds-checked indexing and get](../language/reference.md#bounds-checked-indexing-and-get) |
| NX0301 | 03 names and modules | Unresolved name: a name, module member, import, attribute, enum case or field that does not exist, a `static fn` called through a value, or a `match` arm that names a case that does not exist | [Unresolved names](../language/reference.md#unresolved-names), [Arms must name cases of the scrutinee type](../language/reference.md#arms-must-name-cases-of-the-scrutinee-type), [Name lookup](../language/reference.md#name-lookup), [Names usable without an import](../language/reference.md#names-usable-without-an-import) |
| NX0302 | 03 names and modules | Use of a private item from another module: a declaration, import, field or method without `pub`, including a private field named in a struct literal | [Private items across modules](../language/reference.md#private-items-across-modules), [Struct literals](../language/reference.md#struct-literals) |
| NX0303 | 03 names and modules | Duplicate declaration: two items or bindings with one name in one module or one scope, including conflicting imports | Not named in the reference. The rule is in [Scope](../language/reference.md#scope), [Definitions and uniqueness](../language/reference.md#definitions-and-uniqueness), [Unqualified lookup](../language/reference.md#unqualified-lookup) and [Phases of translation](../language/reference.md#phases-of-translation) |
| NX0304 | 03 names and modules | Import cycle | Not named in the reference. The rule is in [Modules](../language/reference.md#modules) and [Phases of translation](../language/reference.md#phases-of-translation) |
| NX0305 | 03 names and modules | Ambiguous root: a dotted path whose first name could refer to two packages or modules | Not named in the reference. The rule is in [Modules](../language/reference.md#modules) |
| NX0401 | 04 types | Type mismatch: two distinct nominal types, an integer of another type in an operator, argument or binding, two arguments of different types for one generic `T`, a `catch` fallback of the wrong type, or a `match` arm of another enum or with a wrong number of payload patterns | [Nominal type identity](../language/reference.md#nominal-type-identity), [Mixed integer operand types](../language/reference.md#mixed-integer-operand-types), [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints), [catch with a fallback value](../language/reference.md#catch-with-a-fallback-value), [Arms must name cases of the scrutinee type](../language/reference.md#arms-must-name-cases-of-the-scrutinee-type) |
| NX0402 | 04 types | Non-exhaustive `match`: a case, including `.err` of a `Result`, has no arm | [Exhaustive match](../language/reference.md#exhaustive-match) |
| NX0403 | 04 types | Invalid numeric conversion: a narrowing, sign-changing or integer to float conversion, or an integer literal that does not fit its type | [Integer types and conversions](../language/reference.md#integer-types-and-conversions), [Narrowing and sign-changing conversions](../language/reference.md#narrowing-and-sign-changing-conversions), [Integer literals](../language/reference.md#integer-literals) |
| NX0404 | 04 types | Invalid operand or condition type: a condition that is not `bool`, an operator on a non-scalar type, or an operation in a generic body that no constraint justifies | [Conditions and operand types](../language/reference.md#conditions-and-operand-types), [Operations a constraint justifies](../language/reference.md#operations-a-constraint-justifies) |
| NX0405 | 04 types | Type cannot be inferred from its context: `let xs = []`, or a `let` or `var` with a bare integer literal and no annotation | [Types](../language/reference.md#types), [Integer literals](../language/reference.md#integer-literals) |
| NX0406 | 04 types | Invalid index: an index that is not `usize`, or a constant index or constant range bound outside a fixed array | [Bounds-checked indexing and get](../language/reference.md#bounds-checked-indexing-and-get) |
| NX0407 | 04 types | Invalid struct literal: a required field missing, a field named twice, or an unknown field | [Struct literals](../language/reference.md#struct-literals) |
| NX0501 | 05 errors and results | Unhandled result: a call or binding of a `Result` that is never handled | [Discarded results](../language/reference.md#discarded-results) |
| NX0502 | 05 errors and results | Misuse of `?`: on a value that is not a `Result`, outside a fallible function, or with an error type that does not match | [The propagation operator](../language/reference.md#the-propagation-operator) |
| NX0503 | 05 errors and results | Misuse of `throw`: outside a `throws(E)` function, or with a case or payload that does not match `E` | [throw and return forms](../language/reference.md#throw-and-return-forms) |
| NX0504 | 05 errors and results | Invalid return form or value: a `Result` returned from a `throws` function, a bare `return` or a path with no value where one is needed, or a value of the wrong type | [throw and return forms](../language/reference.md#throw-and-return-forms) |
| NX0601 | 06 generics and constraints | Generic constraint not satisfied at a call | [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints) |
| NX0602 | 06 generics and constraints | A view-bearing type argument: a user-declared generic function instantiated with `View`, `ViewMut`, `str`, a view holder, or an `Option` or `Result` of one, reported at the call | [Generics over views](../language/reference.md#generics-over-views) |
| NX0701 | 07 constants and compile-time | A `const` initializer is not a compile-time expression | [Objects](../language/reference.md#objects), [Overflow and constants](../language/reference.md#overflow-and-constants) |
| NX0702 | 07 constants and compile-time | Constant evaluation overflows: a `const` initializer or an array length overflows | [Overflow and constants](../language/reference.md#overflow-and-constants), [Traps and runtime failure](../language/reference.md#traps-and-runtime-failure) |
| NX0703 | 07 constants and compile-time | A `comptime assert` whose condition is false | [Contracts](../language/reference.md#contracts), [Traps and runtime failure](../language/reference.md#traps-and-runtime-failure) |
