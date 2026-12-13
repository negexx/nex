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
| NX0101 | 01 lexical and syntax | Malformed token: a bad digit separator, a number that runs into a letter, invalid UTF-8, an unterminated string or comment, an unknown string escape, or a character that starts no token | [Source text and comments](../language/reference.md#source-text-and-comments), [Literals](../language/reference.md#literals), [Punctuation tokens](../language/reference.md#punctuation-tokens) |
| NX0102 | 01 lexical and syntax | Unexpected token or syntax error, including a line break the grammar does not allow, a keyword or reserved word used as a name, and `from` with more than one name | [Syntactic grammar](../language/reference.md#syntactic-grammar), [Newlines and statement continuation](../language/reference.md#newlines-and-statement-continuation) |
| NX0103 | 01 lexical and syntax | Expression statement that is not a call, a call followed by `?` or `catch`, or a `match` | [Statements](../language/reference.md#statements) |
| NX0201 | 02 ownership and borrowing | Cannot mutate or invalidate an owner while a view of it is live | [Whole-owner conflicts](../language/reference.md#whole-owner-conflicts) |
| NX0202 | 02 ownership and borrowing | A view must not outlive its owner, including a view of a local returned from its function | [A view must not outlive its owner](../language/reference.md#a-view-must-not-outlive-its-owner), [Static data](../language/reference.md#static-data) |
| NX0203 | 02 ownership and borrowing | Use of a moved value: after a move, after a merge of branches or loop passes, or after `close` | [Use after move](../language/reference.md#use-after-move), [Moves across branches](../language/reference.md#moves-across-branches), [Moves in loops](../language/reference.md#moves-in-loops), [Consuming methods and close](../language/reference.md#consuming-methods-and-close) |
| NX0204 | 02 ownership and borrowing | Conflicting access in one call: two arguments of one owner, one of them passed for an `edit` parameter | [Edit exclusivity](../language/reference.md#edit-exclusivity) |
| NX0205 | 02 ownership and borrowing | A returned view has an origin other than the declared or inferred one | [Origin of a returned view](../language/reference.md#origin-of-a-returned-view) |
| NX0206 | 02 ownership and borrowing | Invalid or missing origin: `from` names something that is not an eligible parameter, `from` is on a result with no borrowed content, two or more eligible parameters have no `from`, a `ViewMut` result has no `edit` origin, or a view result has no eligible parameter and a return path is not static data | [Origin of a returned view](../language/reference.md#origin-of-a-returned-view) |
| NX0207 | 02 ownership and borrowing | Mutation of a place that is not mutable: assigning to a `let`, `const` or `read` parameter, passing one as an `edit` argument, or forming a `ViewMut` from it | [Access modes and call sites](../language/reference.md#access-modes-and-call-sites) |
| NX0208 | 02 ownership and borrowing | Disallowed view-holding type: a view in a `pub` struct, an enum payload, an element type or an error type of `throws`, or a view holder that is returned, passed or moved | [Views stored in structs](../language/reference.md#views-stored-in-structs), [Origin of a returned view](../language/reference.md#origin-of-a-returned-view) |
| NX0209 | 02 ownership and borrowing | A live exclusive `ViewMut` blocks every other use of its owner | [Edit exclusivity](../language/reference.md#edit-exclusivity) |
| NX0210 | 02 ownership and borrowing | Partial move: a non-`Copy` field moved out of its struct | [Partial moves](../language/reference.md#partial-moves) |
| NX0211 | 02 ownership and borrowing | Move of a non-`Copy` value that the function does not own: out of a `read` or `edit` parameter, or out of an element by indexing | [Implicit transfer sites](../language/reference.md#implicit-transfer-sites), [Bounds-checked indexing and get](../language/reference.md#bounds-checked-indexing-and-get) |
| NX0301 | 03 names and modules | Unresolved name: a name, module member, import, attribute, or enum case that does not exist, or a static function called with a receiver | [Name lookup](../language/reference.md#name-lookup), [Names usable without an import](../language/reference.md#names-usable-without-an-import) |
| NX0302 | 03 names and modules | Use of a private item from another module: a declaration, import, field or method without `pub` | [Private items across modules](../language/reference.md#private-items-across-modules) |
| NX0303 | 03 names and modules | Duplicate declaration: two items or bindings with one name in one module or one scope, including conflicting imports | [Definitions and uniqueness](../language/reference.md#definitions-and-uniqueness), [Scope](../language/reference.md#scope) |
| NX0304 | 03 names and modules | Import cycle | [Modules](../language/reference.md#modules) |
| NX0305 | 03 names and modules | Ambiguous root: a dotted path whose first name could refer to two packages or modules | [Modules](../language/reference.md#modules) |
| NX0401 | 04 types | Type mismatch, including two distinct nominal types, an integer of another type, two arguments of different types for one generic `T`, and a `catch` fallback of the wrong type | [Nominal type identity](../language/reference.md#nominal-type-identity), [Integer types and conversions](../language/reference.md#integer-types-and-conversions), [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints), [catch with a fallback value](../language/reference.md#catch-with-a-fallback-value) |
| NX0402 | 04 types | Non-exhaustive `match`: a case, including `.err` of a `Result`, has no arm | [Exhaustive match](../language/reference.md#exhaustive-match) |
| NX0403 | 04 types | Invalid numeric conversion: a narrowing, sign-changing or integer to float conversion, or an integer literal outside its type | [Integer types and conversions](../language/reference.md#integer-types-and-conversions) |
| NX0404 | 04 types | Invalid operand or condition type: a condition that is not `bool`, or an operator on a non-scalar type | [Conditions and operand types](../language/reference.md#conditions-and-operand-types), [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints) |
| NX0405 | 04 types | Type cannot be inferred from its context, as in `let xs = []` | [Types](../language/reference.md#types) |
| NX0406 | 04 types | Invalid index: an index that is not `usize`, or a constant index outside a fixed array | [Bounds-checked indexing and get](../language/reference.md#bounds-checked-indexing-and-get) |
| NX0407 | 04 types | Invalid struct literal: a field without a default missing, a field named twice, or an unknown field | [Struct literals](../language/reference.md#struct-literals) |
| NX0501 | 05 errors and results | Unhandled result: a call or binding of a `Result` that is never handled | [Discarded results](../language/reference.md#discarded-results) |
| NX0502 | 05 errors and results | Misuse of `?`: on a value that is not a `Result`, outside a fallible function, or with an error type that does not match | [The propagation operator](../language/reference.md#the-propagation-operator) |
| NX0503 | 05 errors and results | Misuse of `throw`: outside a `throws(E)` function, or with a case or payload that does not match `E` | [throw and return forms](../language/reference.md#throw-and-return-forms) |
| NX0504 | 05 errors and results | Invalid return form: a `Result` returned from a `throws` function, or a path with no value in a function that needs one | [throw and return forms](../language/reference.md#throw-and-return-forms) |
| NX0601 | 06 generics and constraints | Generic constraint not satisfied at a call | [Ordered and Copy constraints](../language/reference.md#ordered-and-copy-constraints) |
| NX0701 | 07 constants and compile-time | A `const` initializer is not a compile-time expression | [Objects](../language/reference.md#objects) |
| NX0702 | 07 constants and compile-time | Constant evaluation overflows in a `const` initializer or an array length | [Traps and runtime failure](../language/reference.md#traps-and-runtime-failure), [Undefined behavior](../language/reference.md#undefined-behavior) |
| NX0703 | 07 constants and compile-time | A `comptime assert` whose condition is false | [Contracts](../language/reference.md#contracts), [Traps and runtime failure](../language/reference.md#traps-and-runtime-failure) |
