# Interface contracts

The stable interfaces of the compiler and its test corpus.

- [Diagnostic codes](#diagnostic-codes)
- [Diagnostics and `nex check` output](#diagnostics-and-nex-check-output)
- [Package manifest and module paths](#package-manifest-and-module-paths)
- [Conformance corpus format](#conformance-corpus-format)

## Diagnostic codes

Status: registry for slices 1 to 6. The group 00 rows NX0001 and NX0002 were added in slice 2, NX0003 and NX0306 in slice 4, NX0408 in slice 5, and NX0603 to NX0605 in slice 6, and NX0606 with the view cuts. Slice 9 added group 10 and NX1001, slice 10 NX1002 and NX1003, and slice 11 NX1004. Step 2 of slice 12 added no code: it widened NX0206, NX0401, NX0405 and NX0602, and NX1002 no longer names `Vec` ([ADR 0050](decisions/0050-vec-and-allocator-lowering.md)). Each rejection rule in the language reference has a row.

### Scheme

A code is `NX` followed by four digits, `NXppnn`. `pp` is the phase group from the table below. `nn` runs from 00 to 99 within the group. The number says which part of the language a diagnostic is about, not the order in which the compiler reports it.

A code is never reused. A retired code keeps its row, and its Meaning starts with `Retired:`.

### Groups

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
| 10 | lowering |

### Registry

The corpus checker registers a code on each table row of this file that matches `^\| (NX[0-9]{4}) \|`. A second row for a code is a `registry` problem.

One row per code, in code order. `corpus_lint` reads every row that starts with `| NXnnnn |` and reports a second row for the same code.

A row means the rule is defined. It does not mean that it is implemented: `nex check` reports only codes of groups 00, 01, 03, 04, 05, 06 and 07 and the twelve codes of group 02 (NX0001 to NX0003, NX0101 to NX0105, NX0201 to NX0212, NX0301 to NX0306, NX0401 to NX0409, NX0501 to NX0505, NX0601 to NX0606 and NX0701 to NX0703), and NX1004 of group 10. Its type check reports NX0212 for a wrong or missing call marker ([ADR 0054](decisions/0054-call-site-edit.md), [ADR 0058](decisions/0058-call-site-take.md)). Since slice 6 it checks generic bodies against their constraints, constraints and views at every use, declared conformances, results that pass through type parameters, and the instances that a package reaches. Since slice 8 it reports NX0203, NX0210 and NX0211 from the control-flow graphs ([ADR 0018](decisions/0018-move-checking.md)), NX0207 for a place that is not mutable, NX0208 for a view where none may be or a view parameter in a mode it cannot have ([ADR 0022](decisions/0022-view-cuts.md)), and NX0206 for a missing or wrong origin ([ADR 0019](decisions/0019-loan-rulings.md), [ADR 0023](decisions/0023-call-loans.md)). One function at a time it also reports NX0201, NX0202, NX0203 under a loan, NX0204 and NX0209 ([ADR 0020](decisions/0020-loan-checking.md)), and NX0205 at a `return`. It follows a loan through the result of a call, and a view that a call may store, from the signature of the callee, so each of these codes can depend on one ([ADR 0023](decisions/0023-call-loans.md)). The group 00 rows are about reading the input, not about the language. NX0001 and NX0002 are defined in the [diagnostics contract](#diagnostics-and-nex-check-output) and NX0003 in the [package manifest contract](#package-manifest-and-module-paths). NX0104, NX0105, NX0408 and NX0605 are limits of this compiler and not rules of the language. NX0104 is defined in the [architecture](architecture.md#syntax-tree-and-recovery), NX0105 in the [diagnostics contract](#diagnostic-limit), NX0408 in [ADR 0012](decisions/0012-type-checking.md) and NX0605 in [ADR 0014](decisions/0014-generics.md).

| Code | Group | Meaning | Defined in |
|---|---|---|---|
| NX0001 | 00 driver and source input | A source file cannot be opened or read: it does not exist, is not a regular file, or access is denied, or a read stops short of the size measured before it | [Source input errors](#source-input-errors) |
| NX0002 | 00 driver and source input | A source file is too large for 32-bit byte offsets: 4 GiB or more | [Source input errors](#source-input-errors) |
| NX0003 | 00 driver and source input | Bad manifest or package: a `nex.toml` outside the accepted subset or with no `name`, a `nex.toml` that is not a regular file (or a link to one), a directory with neither `nex.toml` nor `src/`, a source root that does not exist, is not a directory or holds no `.nex` file, or a source path that goes through a linked directory | [NX0003](#nx0003-a-bad-manifest-or-package) |
| NX0101 | 01 lexical and syntax | Malformed token: a bad digit separator, a number that runs into a letter, invalid UTF-8, an unterminated string or comment, an unknown string escape, `0x` or `0b` with no digits, or a character that starts no token | [Lexical and syntax errors](reference.md#lexical-and-syntax-errors), [Source text and comments](reference.md#source-text-and-comments), [Literals](reference.md#literals) |
| NX0102 | 01 lexical and syntax | Unexpected token or syntax error, including a line break the grammar does not allow, a keyword or reserved word used as a name, and `from` with more than one name | [Lexical and syntax errors](reference.md#lexical-and-syntax-errors), [Syntactic grammar](reference.md#syntactic-grammar), [Newlines and statement continuation](reference.md#newlines-and-statement-continuation), [Origin of a returned view](reference.md#origin-of-a-returned-view) |
| NX0103 | 01 lexical and syntax | Expression statement that is not a call, a call followed by `?` or `catch`, or a `match` | [Lexical and syntax errors](reference.md#lexical-and-syntax-errors), [Statements](reference.md#statements) |
| NX0104 | 01 lexical and syntax | Nesting too deep: a limit of this compiler, 256 levels of nested constructs, not a rule of the language | [Syntax tree and recovery](architecture.md#syntax-tree-and-recovery) |
| NX0105 | 01 lexical and syntax | Further errors were not reported: a note, not an error, after the diagnostics that a limit of this compiler keeps, not a rule of the language | [Diagnostic limit](#diagnostic-limit) |
| NX0201 | 02 ownership and borrowing | Cannot mutate or invalidate an owner while a view binding of it is live: an `edit` or `take` argument or use of the owner while a `let` or `var` that holds a view of it is still used later. A view that the call forms from the owner inside its own arguments is only a mention, so it gives no NX0201. A `ViewMut` of views counts as a binding that holds what a call may have stored in it. So does a payload that a `match` lends to its binding, to be read or under `match edit` to be changed: it is a view of the scrutinee, up to the last use of the binding or of a view made from it ([ADR 0056](decisions/0056-match-payload-modes.md)) | [Whole-owner conflicts](reference.md#whole-owner-conflicts), [Edit exclusivity](reference.md#edit-exclusivity), [Loans through calls](reference.md#loans-through-calls), [Calls that can store a view](reference.md#calls-that-can-store-a-view) |
| NX0202 | 02 ownership and borrowing | A view must not outlive its owner: a view of a local or `take` parameter returned or used after its owner ends (storage of a named constant is static data and never ends), a non-static view returned by a function with no eligible parameter, a view of a temporary owner that is bound, assigned or returned, a view of what ends with the function that is stored, or passed beside a `ViewMut` of views, or a returned value with mixed origins where one origin is a local or a temporary | [A view must not outlive its owner](reference.md#a-view-must-not-outlive-its-owner), [No eligible parameter](reference.md#no-eligible-parameter), [Static data](reference.md#static-data), [Temporary owners](reference.md#temporary-owners), [Every return must match the origin](reference.md#every-return-must-match-the-origin), [Calls that can store a view](reference.md#calls-that-can-store-a-view) |
| NX0203 | 02 ownership and borrowing | Use of a moved value: after a move, after a `take` argument of the same call, after a `take` argument of a call that failed, after a merge of branches or loop passes, or after `close`. The same holds for a moved field until it is filled again, and a whole use of a value with moved fields is one report that names one of them. A later argument whose nested call moves a root that an earlier argument lends is also NX0203, and so is a move nested in a later operand while an indexed write, element read, range or spread still lends the root. A `Copy` argument is copied, not moved, so it never gives NX0203 | [Use after move](reference.md#use-after-move), [Moves across branches](reference.md#moves-across-branches), [Moves in loops](reference.md#moves-in-loops), [Consuming methods and close](reference.md#consuming-methods-and-close), [Take arguments of failing calls](reference.md#take-arguments-of-failing-calls), [Edit exclusivity](reference.md#edit-exclusivity), [Evaluation order](reference.md#evaluation-order) |
| NX0204 | 02 ownership and borrowing | Conflicting access in one call or indexed write: a `read` or `edit` argument followed by a `take` argument of one root, or two arguments of one root where at least one is `edit`; a view that a call returns inside the same expression counts as a mention of its owner; a later argument whose nested call edits a root that an earlier argument lends; or an edit nested in a later operand while an indexed write, element read, range or spread still lends the root. A `Copy` value that holds no view holds no borrow and conflicts with nothing | [Edit exclusivity](reference.md#edit-exclusivity), [Evaluation order](reference.md#evaluation-order) |
| NX0205 | 02 ownership and borrowing | A returned view of a `read` or `edit` parameter or receiver that is not the declared or inferred origin, a struct or a type parameter that no `from` names included, or a returned binding with mixed origins where none is a local or a temporary and one is not the declared origin. A local or temporary origin gives NX0202 instead | [Origin of a returned view](reference.md#origin-of-a-returned-view), [Every return must match the origin](reference.md#every-return-must-match-the-origin), [Views through results, options and match](reference.md#views-through-results-options-and-match) |
| NX0206 | 02 ownership and borrowing | Invalid or missing origin declaration: two or more parameters that visibly hold data, the receiver counted, with no `from`, a `from` that says neither `static` nor the name of an eligible parameter or of the receiver of an eligible method, `from` on a result that holds no view and no owner, `from` on a result that holds an owner naming something other than `static`, `self` or a parameter that is or holds an `Allocator`, an owner or a type parameter, two or more `Allocator` parameters and a result that holds an owner with no `from`, or a `ViewMut` result without an `edit` origin, including one that borrows from a struct with no `from` | [Two eligible parameters need from](reference.md#two-eligible-parameters-need-from), [The from clause names one eligible parameter](reference.md#the-from-clause-names-one-eligible-parameter), [ViewMut results need an edit origin](reference.md#viewmut-results-need-an-edit-origin), [No eligible parameter](reference.md#no-eligible-parameter), [Results that hold an owner](reference.md#results-that-hold-an-owner) |
| NX0207 | 02 ownership and borrowing | Mutation of a place that is not mutable: assigning to a `let`, `const` or `read` parameter, passing one as an `edit` argument, forming a `ViewMut` from one, or assigning to an `edit` `ViewMut` parameter. So is doing one of these to a payload that a plain `match` lends to its binding, a `match edit` on a place that is not mutable, a temporary included and whatever its arms bind, and assigning to a `match edit` binding whose payload holds a view ([ADR 0056](decisions/0056-match-payload-modes.md)). So is changing `self` as a whole in its `drop` block: passing it as an `edit` argument or calling an `edit fn` on it ([ADR 0057](decisions/0057-drop-block.md)). So is writing an element reached through a shared `View<T>` or `str`, even one held by a `var` binding, and forming a `ViewMut` from such a binding itself or from an element or subview of one | [Access modes and call sites](reference.md#access-modes-and-call-sites), [Forming a ViewMut](reference.md#forming-a-viewmut) |
| NX0208 | 02 ownership and borrowing | Disallowed view-holding type or parameter: a struct field whose type contains a view, directly or through `Option`, `Result` or an array, an enum payload, an array or `Vec` element, or an error type of `throws` or of an explicit `Result<T, E>`, wherever that type is written; a parameter or receiver that is a view, or an `Option` or `Result` of one, with `take`; a `ViewMut` one without `edit`, a wrapped one in any mode; or a `View` or `str` one, wrapped or not, with `edit` | [Views stored in structs](reference.md#views-stored-in-structs), [Edit parameters that hold views](reference.md#edit-parameters-that-hold-views), [Error types hold no views](reference.md#error-types-hold-no-views) |
| NX0209 | 02 ownership and borrowing | A read use of an owner while a `ViewMut` of it is live. A binding that `match edit` lends a payload to counts as one of the scrutinee, and a plain `match`, or a `match edit` that lends nothing, as a read of it ([ADR 0056](decisions/0056-match-payload-modes.md)) | [Edit exclusivity](reference.md#edit-exclusivity), [Whole-owner conflicts](reference.md#whole-owner-conflicts) |
| NX0210 | 02 ownership and borrowing | Partial move: a non-`Copy` field moved out where it may not be (a nested field, a field of a temporary, of an element or of a value that the function only borrows; [ADR 0055](decisions/0055-field-moves-and-replace.md) allows the others), any field of a struct with a `drop` block, in the block and in its own `take fn` too ([ADR 0057](decisions/0057-drop-block.md)), the operand of `?` or `catch` on a field or element included, or a binding of a whole `match` scrutinee that the function owns | [Partial moves](reference.md#partial-moves), [Implicit transfer sites](reference.md#implicit-transfer-sites), [Handling a result with match](reference.md#handling-a-result-with-match) |
| NX0211 | 02 ownership and borrowing | Move of a non-`Copy` value that the function does not own: out of a `read` or `edit` parameter, including the operand of `?`, `catch` or `_ =` on one, or out of an element by indexing; a binding of a whole `match` scrutinee that is lent or an element; a payload that a `match` or a `match edit` lends to its binding, whoever owns the scrutinee (`match take` and a `match` on a temporary give it to the arm, [ADR 0056](decisions/0056-match-payload-modes.md)); returning, or otherwise moving, an `edit` parameter of type `ViewMut<T>`; or `self` in its `drop` block, also by a `take fn` on it ([ADR 0057](decisions/0057-drop-block.md)) | [Implicit transfer sites](reference.md#implicit-transfer-sites), [Bounds-checked indexing and get](reference.md#bounds-checked-indexing-and-get) |
| NX0212 | 02 ownership and borrowing | A call marker is wrong or missing: `edit` or `take` written at a call argument whose parameter does not have that mode, one of a case constructor, a conversion, `print`, `assert`, `expect.equal` or `expect.error` included; `take` before a `Copy` value, a constant or a value with no name; or no `take` before a named non-`Copy` argument of a `take` parameter. Where that argument can never be moved, such as a `read` parameter, an element or a field of a struct with a `drop` block, the missing `take` is not reported: the move is, as NX0210 or NX0211. Given by the type check, and not where the callee is unknown or the number of arguments is wrong; a missing or needless `take` on an argument for a `take` parameter is not given where the argument type is unknown either. `edit` may be left out on an argument for an `edit` parameter, except by `replace` | [ADR 0054](decisions/0054-call-site-edit.md), [ADR 0058](decisions/0058-call-site-take.md) |
| NX0301 | 03 names and modules | Unresolved name: a name, module member, import, enum case or field that does not exist, a name that a re-exporting module neither declares nor imports, a `static fn` called through a value, a `match` arm that names a case that does not exist, or an attribute name the first version does not know, such as `@frobnicate` | [Unresolved names](reference.md#unresolved-names), [Arms must name cases of the scrutinee type](reference.md#arms-must-name-cases-of-the-scrutinee-type), [Attributes](reference.md#attributes), [Imports and re-exports](reference.md#imports-and-re-exports), [Name lookup](reference.md#name-lookup), [Names usable without an import](reference.md#names-usable-without-an-import) |
| NX0302 | 03 names and modules | Use of a private item from another module: a declaration, import, field or method without `pub`, including a field named in a struct literal, and a name that a module imports without `pub` and another module uses through it, and a method that matches an interface signature but is private to another module than the one that declares the conformance, reported at the interface name | [Private items across modules](reference.md#private-items-across-modules), [Struct literals](reference.md#struct-literals), [Imports and re-exports](reference.md#imports-and-re-exports), [Conformance](reference.md#conformance) |
| NX0303 | 03 names and modules | Duplicate declaration: two declarations of one name in one scope. A module scope holds an import that clashes with a declaration, or two imports that bind one name. A block holds a `let`, `var` or `const` that reuses a name, including a body-level binding that reuses a parameter name. One declaration holds two parameters of one function, two generic parameters or two bindings of one pattern. A type holds two members of one name: fields, cases and methods, those of every `impl` for it included. A struct holds a second `drop` block, reported at its word with a note at the first ([ADR 0057](decisions/0057-drop-block.md)). A second declaration of one interface for one type, by `: I` and `impl I for`, or by two impls, reported at the interface name of the later one | [Duplicate declarations](reference.md#duplicate-declarations), [Scope](reference.md#scope), [Unqualified lookup](reference.md#unqualified-lookup), [Conformance](reference.md#conformance) |
| NX0304 | 03 names and modules | Import cycle: modules that import one another in a ring, including a module that imports itself | [Import cycles and ambiguous roots](reference.md#import-cycles-and-ambiguous-roots), [Modules](reference.md#modules) |
| NX0305 | 03 names and modules | Ambiguous root: an import whose first path name could refer to two things, such as a module of this package and a dependency package with the same name, or a module `std` of this package and the standard library. No corpus program yet | [Import cycles and ambiguous roots](reference.md#import-cycles-and-ambiguous-roots), [Modules](reference.md#modules) |
| NX0306 | 03 names and modules | A source file of a package has a path that is not a module path: a folder name or the file stem is not an identifier, or is a keyword or a reserved word. It is found while the package is read, before parsing, and has a path and no range | [Module paths](#module-paths), [Modules](reference.md#modules) |
| NX0307 | 03 names and modules | A public signature names a type or an interface that its callers cannot name: a private struct, enum or interface in the signature of a `pub` function or method, in a `pub` field, a case, a conformance or a constraint of a type that callers can name, in a `pub` interface, in the type of a `pub const` or in the type arguments of a `pub type` alias. It rejects the signatures, so no constant or body is checked. The type of a `pub const` is checked once the constants are typed, and rejects nothing | [Types in public signatures](reference.md#types-in-public-signatures) |
| NX0401 | 04 types | Type mismatch: a value of one type where another is expected, two distinct nominal types and integers of another type included; two operands that the operator takes, two `for` bounds or two arguments for one generic `T` of different types; a `for` bound that is not an integer; a wrong number of arguments or type arguments; a call of something that is no function, or a module, type, constraint, type parameter or uncalled function used as a value; an argument that a built-in function does not take; `get` on an element that is not `Copy`, or a spread of something that is no fixed array, or of one whose elements are not `Copy`; an interface written as a value type; a struct or enum that contains itself by value, or a cycle of type aliases; a `match` on a value that is no enum, `Option` or `Result`, or an arm of another enum or with a wrong number of payload patterns; `catch` on a value that is no `Result`, a fallback of the wrong type, or a `catch` block that can end with no value; the name of anything that is neither an interface nor `Copy` or `Ordered` in a constraint, a conformance or an `impl` position; a call through the name of an interface (`Factory.create()`), which names no implementation; a use of a method name that two constraints of a type parameter give with different signatures; `get` on elements of a type parameter that is not `Copy`; `clone` or `extend` on a `Vec` whose elements are not `Copy`; a method of a type parameter named without a call | [Fundamental types](reference.md#fundamental-types), [Nominal type identity](reference.md#nominal-type-identity), [Mixed integer operand types](reference.md#mixed-integer-operand-types), [Conditions and operand types](reference.md#conditions-and-operand-types), [Forming a view](reference.md#forming-a-view), [For ranges](reference.md#for-ranges), [Ordered and Copy constraints](reference.md#ordered-and-copy-constraints), [catch with a fallback value](reference.md#catch-with-a-fallback-value), [Exhaustive match](reference.md#exhaustive-match), [Arms must name cases of the scrutinee type](reference.md#arms-must-name-cases-of-the-scrutinee-type), [Operations a constraint justifies](reference.md#operations-a-constraint-justifies), [Conformance](reference.md#conformance) |
| NX0402 | 04 types | Non-exhaustive `match`: a case, including `.err` of a `Result`, has no arm | [Exhaustive match](reference.md#exhaustive-match) |
| NX0403 | 04 types | Invalid numeric conversion: a narrowing, sign-changing or integer to float conversion, an integer literal that does not fit its type, a float literal that rounds to infinity in its type, or a literal array length that does not fit `usize` | [Integer types and conversions](reference.md#integer-types-and-conversions), [Narrowing and sign-changing conversions](reference.md#narrowing-and-sign-changing-conversions), [Integer literals](reference.md#integer-literals), [Float literals](reference.md#float-literals), [The width of usize](reference.md#the-width-of-usize) |
| NX0404 | 04 types | Invalid operand or condition type: a condition, a `comptime assert` included, that is not `bool`, an operator on a type it does not apply to, unary `-` on an unsigned integer, ordering or arithmetic on `bool` (the operand rule admits only integers and floats for those), indexing a `str` or another type that has no elements, or an operation in a generic body that no constraint justifies: `<`, `<=`, `>` or `>=` on a `T` that is not `Ordered`, any use of `==` on a `T`, a condition, index, `for` bound or built-in argument of type `T`, and returning a `T` that is not `Copy` from a `read` or `edit` parameter or from a part of one or of `self` | [Conditions and operand types](reference.md#conditions-and-operand-types), [Bounds-checked indexing and get](reference.md#bounds-checked-indexing-and-get), [Compile-time assertions](reference.md#compile-time-assertions), [Operations a constraint justifies](reference.md#operations-a-constraint-justifies) |
| NX0405 | 04 types | Type cannot be inferred from its context: `let xs = []`, or a `let` or `var` with an integer or float literal and no annotation. A type argument that nothing fixes, in a generic call, a struct literal, a case or a static call of a generic type: `first([])`, `Box.count()`, `let p = Pick.none`, `var v = Vec.new()`. A parameter that nothing fixes is an error even where the signature never mentions it, and so is a `catch |e|` handler whose failure type nothing fixes, and any type that the checker could not give by the end of the outermost use ("nothing here gives this a type"). Reported once for each use, at the use | [Generic types](reference.md#generic-types), [Types](reference.md#types), [Integer literals](reference.md#integer-literals), [Float literals](reference.md#float-literals) |
| NX0406 | 04 types | Invalid index: an index that is not `usize`, a constant index or constant range bound outside a fixed array, or constant range bounds with `a > b`, even when both bounds are within the fixed array | [Bounds-checked indexing and get](reference.md#bounds-checked-indexing-and-get) |
| NX0407 | 04 types | Invalid struct literal: a required field missing, a field named twice, an unknown field, or a literal of something that is no struct | [Struct literals](reference.md#struct-literals) |
| NX0408 | 04 types | A `match` is too large to check for missing cases: a limit of this compiler, 100,000 units of work, one for each row placed in a specialized matrix, not a rule of the language | [Type checking](decisions/0012-type-checking.md) |
| NX0409 | 04 types | A bare name as a whole arm of `match edit` or `match take`: the scrutinee has a name already. A plain `match` still binds it | [ADR 0056](decisions/0056-match-payload-modes.md) |
| NX0501 | 05 errors and results | Unhandled result: an expression statement of type `Result`, a binding or `take` parameter of type `Result` that some path leaves unhandled, a `var` assigned over while its result is unhandled, or a member access on a `Result`. A type argument bound to a `Result` that the generic does not handle: the generic function, method, struct or enum drops a value of that parameter, directly or through another generic that it calls, and the use binds the parameter to a `Result`. It is reported at the use, with the place that drops the value as a related location (none when the drop is a call through a constraint to a generic method, which takes no `Result` argument). For the parameters of a struct or enum it is reported once for each module and type instance, at its first use in the source | [Discarded results](reference.md#discarded-results), [Results through type parameters](reference.md#results-through-type-parameters) |
| NX0502 | 05 errors and results | Misuse of `?`: on a value that is not a `Result`, outside a fallible function (a `test` block is the one other place `?` is accepted, with any error type), or with an error type that does not match and that no `from` case takes, including an error type of another module | [The propagation operator](reference.md#the-propagation-operator), [Error types from other modules](reference.md#error-types-from-other-modules) |
| NX0503 | 05 errors and results | Misuse of `throw`: outside a `throws(E)` function, or with a case or payload that does not match `E` | [throw and return forms](reference.md#throw-and-return-forms) |
| NX0504 | 05 errors and results | Invalid return form or value: a `Result` returned from a `throws` function, a bare `return` or a path with no value where one is needed, or a value of the wrong type | [throw and return forms](reference.md#throw-and-return-forms) |
| NX0505 | 05 errors and results | A `from` case of an enum that holds the same type as another `from` case of that enum, through an alias too, or a type that mentions a type parameter ([ADR 0044](decisions/0044-error-conversion-from-cases.md)) | [Error types from other modules](reference.md#error-types-from-other-modules) |
| NX0601 | 06 generics and constraints | Generic constraint not satisfied: a type argument that is not `Copy`, `Ordered` or a declaring type of the interface that its parameter needs, at a call, a struct literal, a case or a static call, and at a generic type written in a signature, a field, a payload or a `let` | [Ordered and Copy constraints](reference.md#ordered-and-copy-constraints) |
| NX0602 | 06 generics and constraints | A view-bearing type argument: a user-declared generic function instantiated with `View`, `ViewMut`, `str`, or an `Option` or `Result` of one, or a user-declared generic struct or enum written or used with one (`Box<View<u8>>`, `Box<Option<View<u8>>>`). Also an `Allocator`, or an `Option` or `Result` that holds one and is or may be `Copy`, as a type argument of `Vec`, `View`, `ViewMut`, `replace` or a user-declared generic, written or inferred. Reported at the call, the literal or the written type, and before NX0601. The built-in `Option` and `Result` themselves keep holding views and allocators | [Generics over views](reference.md#generics-over-views) |
| NX0603 | 06 generics and constraints | A declared conformance that a type does not meet: for each method of the interface, the type has no method of that name, or one with another receiver, parameters, modes, result, `throws`, generic parameters or origin of a returned view. Reported once for each method, at the interface name of the `: I` clause or `impl I for` declaration | [Conformance](reference.md#conformance) |
| NX0604 | 06 generics and constraints | `Ordered` or `Copy` declared for a type, by `struct V: Ordered`, `enum E: Copy` or `impl Ordered for V`. They are satisfied by the types that the reference lists and by no declaration, until `Ordered` has a compare method and `@derive(Copy)` exists. Reported at the constraint name | [Ordered and Copy constraints](reference.md#ordered-and-copy-constraints) |
| NX0605 | 06 generics and constraints | More than 10,000 generic instances are reached: a limit of this compiler, not a rule of the language. A generic function that calls itself with a larger type, or a type that holds itself with a larger argument, has no end. Reported once, at the call, literal or field type that would add instance 10,001. The step that lists instances runs only when no other diagnostic exists, so this one can stay hidden until they are fixed | [Generics](decisions/0014-generics.md) |
| NX0606 | 06 generics and constraints | An `impl` whose target has type arguments (`Box<u8>`, `View<u8>`, `Option<u8>`) or is an array, also through an alias. `impl I for File`, `str`, `String` and a plain struct or enum stay. Reported at the target type. A conformance declared by such an `impl` still counts when a constraint is checked | [Generic types](reference.md#generic-types) |
| NX0701 | 07 constants and compile-time | A `const` initializer, an array length or the condition of a `comptime assert` is not a compile-time expression, or constants or lengths need each other in a cycle. So is one that builds a struct with a `drop` block, by itself or as a part of another value, through the default of a field too, read or not: a constant has no end at which the block could run. That is reported at the struct literal ([ADR 0057](decisions/0057-drop-block.md)) | [Objects](reference.md#objects), [Overflow and constants](reference.md#overflow-and-constants), [Compile-time assertions](reference.md#compile-time-assertions) |
| NX0702 | 07 constants and compile-time | Constant evaluation fails: integer overflow or integer division by zero in a `const` initializer, an array length or a `comptime assert` condition, a computed length that does not fit `usize`, or an integer of over 4,096 bits (a limit of this compiler) | [Overflow and constants](reference.md#overflow-and-constants), [Traps and runtime failure](reference.md#traps-and-runtime-failure) |
| NX0703 | 07 constants and compile-time | A `comptime assert` whose condition is false | [Compile-time assertions](reference.md#compile-time-assertions), [Traps and runtime failure](reference.md#traps-and-runtime-failure) |
| NX1001 | 10 lowering | Not lowered yet: a construct that has no typed IR, such as a float, a generic function, type or `drop` block or a use of one, a constant whose type has cleanup, or a built-in outside the scope of slice 9. It is a limit of this compiler, not a rule of the language. Reported once for each function, at the first such construct. A build also reports each part of an `@export(C)` that is legal and not built yet: at the type for `bool`, a float, `ViewMut`, a view of an element other than `u8`, a `@repr(C)` struct or enum, a view or an explicit `Result` as the result, an `edit` parameter, an error that is not an enum without payloads, and a view without `throws`; at the attribute for an export in a package with `main`. Reported only where a package is lowered: `nex check` alone does not report it | [Slice 9 scope](https://github.com/negexx/nex/blob/765a180/docs/changes/slice-9-lowering.md#spec), [ADR 0035](decisions/0035-c-exports.md) |
| NX1002 | 10 lowering | Not supported in native code yet: typed IR that the native backend does not build, which is a `String`, `expect.equal`, `expect.error`, the failure of a test by an error, a value of more than 2,147,483,647 bytes, a constant of more than 64 MiB, or a function with more than 512 MiB of local values. It is a limit of this compiler, not a rule of the language. A type counts also where a reference or view leads to it. Reported once for each function, at the first such place, and only where a package is built natively: `nex check` does not report it | [Slice 10 scope](changes/slice-10-native-backend.md#spec) |
| NX1003 | 10 lowering | A `main` that no program can start at: a second top-level `main` in the package, a `main` that is not `fn main()`, `fn main() -> i32` or `fn main() throws(E)`, or a `main` in a package that has `lib.nex`. Reported at the name of the function, and only where a package is lowered for `nex build`: `nex check` does not report it | [The main function](reference.md#the-main-function), [Libraries and executables](reference.md#libraries-and-executables) |
| NX1004 | 10 lowering | An `@export` that breaks a rule of the attribute. At the attribute: it is not on a top-level function, its argument is not the one `C`, or it is a repeat. At the name of the function: that is not `pub`, is generic, has a C name that another export has, or has a reserved one (a C or C++ keyword, `std`, a name that starts with `_` or `nex_rt_`, a name of `<stdint.h>` or `<stddef.h>`, those that Windows adds to it included, an entry point, or a C runtime function on the fixed list). At the type: a parameter or result that C has no type for, such as `str`, an array, a struct or enum without `@repr(C)`, or a `void` parameter. Reported by `nex check` and `nex build` | [ADR 0035](decisions/0035-c-exports.md), [Attributes](reference.md#attributes) |

## Diagnostics and `nex check` output

Status: stable interface, added with slice 2. The checker that produces diagnostics grows in slices 3 to 8. This file fixes how a diagnostic is shaped, how it is written as text and as JSON, and what `nex check` prints and returns, so that editors, scripts and the conformance runner can rely on it from the first slice.

The machine-readable form is [`diagnostics.schema.json`](diagnostics.schema.json) (JSON Schema draft-07). The tests validate real `nex check --json` output against it. Codes come from the [registry](#diagnostic-codes) ([ADR 0004](decisions/0004-diagnostic-codes.md)). Messages and help text may change between releases. Codes may not.

### A diagnostic

| Part | Meaning |
|---|---|
| code | `NX` and four digits, as registered. The only part a tool should match on |
| severity | `error`, `warning` or `note` |
| message | One sentence for a person |
| primary location | The place the diagnostic is about: a byte range in a source file, or only a path when it is about a file or a directory as a whole |
| related locations | Zero or more other byte ranges, each with its own message, for example where a conflicting view starts, or the place in a generic body that drops a value that a `Result` type argument would reach (NX0501). The name resolver and the type checker fill it; in the type checker, since slice 6, for NX0501 only |
| help | Optional advice for a person |

Locations are byte ranges of an immutable source snapshot. A range is half open, so its end is the position just after its last byte, and an empty range marks a point.

### Positions

A position has three numbers.

- `offset`: the byte offset from the start of the file, counting from 0. A byte order mark counts its three bytes.
- `line`: counting from 1. A line ends with LF or CR LF. A CR that is not followed by LF does not end a line.
- `column`: counting from 1, in cells. A cell is one code point (Unicode scalar value) or, where the text is not valid UTF-8, one ill-formed byte, which a person sees as one U+FFFD. A byte order mark at the start of the file takes no column. An offset inside a multi-byte code point has the column of that code point. An offset on the line terminator (the CR or the LF of a CR LF, or an LF) and the offset at the end of the text have the column just after the last cell of the line. A CR that is not part of a CR LF is an ordinary cell.

A file is at most 4294967295 bytes, so `offset` is at most 4294967295. `line` and `column` are at most the file size plus one, so at most 4294967296: a file of 4294967294 ASCII bytes and one ill-formed byte has an end column of 4294967296, and a file of 4294967295 LF bytes has an empty last line 4294967296. Clients keep them in 64 bits.

### JSON document

`nex check --json` writes exactly one JSON document and a final LF to standard output, in UTF-8, and nothing else there.

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "invalid UTF-8 byte sequence",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 14, "line": 2, "column": 5 },
          "end": { "offset": 15, "line": 2, "column": 6 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
```

A file with a syntax error gets the same shape. This is the document for a file whose second line is `const = 2`:

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0102",
      "severity": "error",
      "message": "expected a name, found `=`",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 18, "line": 2, "column": 7 },
          "end": { "offset": 19, "line": 2, "column": 8 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
```

- `schema_version` is the integer 1. Any change to the shape of the document, including an added field, makes it 2. A client compares it for equality and refuses a version it does not know.
- Every object has exactly the members the schema lists. `related` is always an array and `help` is always present, as a string or `null`.
- `location.path` is the path as the user gave it, or, inside a package directory, that path without the `/` and `\` at its end, `/` and the file's path in the package with `/` (a root such as `/` or `C:\` keeps its one separator). It is `null` when the span could not be resolved. `location.range` is `null` when the diagnostic is about a file or directory as a whole, which is a path-only diagnostic (NX0001, NX0002, NX0003 for a path, and NX0306), or when the span could not be resolved. An NX0003 for a line of the manifest has the range of that line. The schema requires `range` to be `null` whenever `path` is `null`.
- Strings are valid UTF-8. A byte in a message or path that is not valid UTF-8 is written as U+FFFD, and the characters below U+0020 and DEL are escaped, so the document is always valid JSON. Other characters, C1 controls and bidirectional controls included, are written as they are: JSON is data, and a tool that shows a string from it on a terminal must sanitise it as the text form does.
- Diagnostics are listed in the order the checker reports them, and the same input always gives the same order:
  - Errors of reading a package come without any other: one for a bad manifest or source root, else one for each bad source file, in byte order of the file's path in the package.
  - Lexical and syntax errors come by module path (byte order), and inside a file by start offset of the primary range, a lexical diagnostic before a syntax diagnostic at the same offset.
  - Name errors come by module path, then by start offset, and so do type errors (groups 04, 05 and 07).

  An `NX0105` note of the [diagnostic limit](#diagnostic-limit) follows the diagnostics that its limit kept: after those of its file for lexical and syntax errors, last for name and type errors. It points at the first diagnostic that was left out. A check with no problems gives `"diagnostics": []`.

### Text

The text form is for people and is not a stable interface beyond what is stated here. It follows the layout the tests pin, in the style of `rustc`.

```text
error[NX0101]: invalid UTF-8 byte sequence
 --> src/a.nex:2:5
  |
2 | let �( = 1
  |     ^
note: first use
 --> src/b.nex:1:1
  |
1 | x
  | ^
  = help: replace the byte
```

The code line shows the source with ill-formed bytes and control characters replaced by U+FFFD, one per byte or character, so a source file cannot inject terminal escapes. Controls are the C0 and C1 controls, DEL, and the display-spoofing characters U+061C, U+200E, U+200F, U+2028, U+2029, U+202A to U+202E and U+2066 to U+2069. A tab in source stays a tab and is kept in the caret padding, so the caret lines up. The same replacement applies to the headline, help text, note text and every path, tab and newline included, so a message stays on its line. Trailing blanks of any line, message text included, are dropped; a blank here is an ASCII space or tab, so a trailing U+00A0 stays. The carets line up under the range on its first line, one per cell (a cell is a logical column, not a display width: a double-width character or a combining character shifts the caret on a terminal that draws it as two columns or none), and a range that continues past the end of that line is marked to the end of that line. The line numbers share one width.

A long line is shown through a window: the 80 cells before the range, the range, and enough after it to make 240 cells, with `...` where cells were left out at either end. The arrow line gives the true position. A diagnostic about a whole file has an arrow line with only the path and no snippet. A range that cannot be resolved has the arrow line `--> (location unavailable: <reason>)` and no snippet.

### `nex check`

`nex check [--json] [--max-errors=<n>] [--emit=interface|deps|cfg|instances|ir] <path>` checks a file or a package: its syntax, names, types, result handling, required constants, constraints, conformances and the rules of `@export` (NX1004).

| `<path>` | Meaning |
|---|---|
| A file | A standalone package of one module, named by the file stem. Only `std.fs` can be imported |
| A directory | A package, as the [package manifest contract](#package-manifest-and-module-paths) says. A directory that is not a package is NX0003 |

A path that does not exist is NX0001. A directory was NX0001 before slice 4.

| Part | Behaviour |
|---|---|
| Standard output | With `--json`, the document above. With `--emit`, the printed form, and only when the check has no error. `--emit=ir` also prints it beside `NX1001` errors, which the check itself does not report. Otherwise nothing |
| Standard error | Without `--json`, the text of every diagnostic. A usage error message and the usage line. An internal failure message (`nex: internal error: <what>`, `nex: cannot set binary mode on the standard streams` or `nex: cannot write to standard output`, for the JSON document and for a printed form). For a control-flow graph that fails the verifier, `<what>` names the graph, the rule, the block where there is one, and the problem, and nothing is printed to standard output. A fault of the lowering for `--emit=ir` prints nothing there either. Nothing else |
| Exit status | `0` when no diagnostic has severity `error`, `1` when one does, `2` for a usage error, `70` for an internal failure (an exception reaches `main`, a write to standard output or error fails, binary mode cannot be set, a control-flow graph built for `--emit=cfg` fails the verifier, or the lowering for `--emit=ir` fails, as when its IR does not verify). A usage error and an internal failure write no JSON document |

The arguments are `nex check`, the options, then the path. The options are `--json`, `--max-errors=<n>` and `--emit=<form>`, in any order, each at most once, and all before the path. `<n>` is the [diagnostic limit](#diagnostic-limit): decimal digits, `0` for none. `<form>` is `interface`, `deps`, `cfg`, `instances` or `ir`. Any other form of the command is a usage error: a missing command, an unknown command, no file, more than one file, an option twice, an option after the file, a value of `--max-errors` that is empty, is not decimal digits or does not fit the host's `size_t`, another value of `--emit`, `--emit` with `--json`, or any other argument that starts with `-` (`--max-errors <n>` with a space included), so a file called `-x` is written `./-x` (there is no `--` terminator).

`--emit=interface` prints the public items of every module, each signature with its origin as `from name`, inferred or written, or `from static` where written, and a line `drop` in a `pub` struct that has a `drop` block, without its body, `--emit=deps` the modules that each module imports or relies on for an `impl` (see [dependency edges and the checked interface](#dependency-edges-and-the-checked-interface)), `--emit=cfg` the [control-flow graph](decisions/0015-control-flow-form.md) of every function and method body, `test` block and field default, and `--emit=instances` one line for each generic instance that the package reaches ([reference](reference.md#instances)). `--emit=ir` prints the typed IR of every function and method body, `test` block and field default that is lowered. All five are text for people and tests, and none is a stable format. A check that stops at an error of reading, parsing, names, types or ownership prints its diagnostics as usual and no printed form.

A body that `--emit=ir` does not lower yet gives one `NX1001` error on standard error, at the first construct that has no IR, and the exit status is then `1`. The IR of the others is printed all the same, and a function that is not lowered has at most a line that ends in `(no body)`. The [diagnostic limit](#diagnostic-limit) counts these errors as it does those of types. `NX1001` is a limit of this compiler and not a rule of the language, so `nex check` without `--emit=ir` never reports it.

Known limit on Windows in slice 2: the path argument is read through the process's ANSI code page, by an explicit conversion (`MultiByteToWideChar` with `CP_ACP` and `MB_ERR_INVALID_CHARS`, in `nex::native_path`), so it is the same under the MSVC standard library and libstdc++. A byte that the page cannot map makes the file unreadable and gives NX0001, with the system's reason. The `path` in a diagnostic is always the argument bytes, never the converted text. A path with a character outside the active code page cannot be given at all, because the argument itself was already rewritten when the process started. Giving `nex.exe` a UTF-8 code page manifest is the planned fix and is not part of slice 2. The reason text of NX0001 is the operating system's own message and may not be UTF-8 on Windows. Bytes that are not valid UTF-8 in either are shown as U+FFFD.

The check runs in stages, and one run gives one document or one text, whatever the number of problems.

1. It reads the manifest and the source files. An error here (NX0001, NX0002, NX0003 or NX0306) stops the check.
2. It lexes and parses every file. A recovered syntax error does not hide the diagnostics after it (a region that failed to parse gets at most one syntax diagnostic, never one per token; one mistake can still give more than one diagnostic, because the recovery has known limits). Any lexical or syntax error (NX0101 to NX0104) in any file stops the check after all files are parsed.
3. It resolves names: declarations, imports and import cycles, signatures, then bodies (NX0301 to NX0305). An error in a function header or in a field or payload type stops before the bodies. One failed name is reported once, and each module reports a name missing from one place once, at its first mention.
4. With no name error it checks types: signatures, then constants and bodies, patterns and result handling (NX0212, NX0307, NX0401 to NX0409, NX0501 to NX0505, NX0601 to NX0604 and NX0701 to NX0703). A rejected signature stops before any body. Constraints, conformances and generic bodies are checked in this stage. Afterwards the instances that the package reaches are listed (NX0605), only when no diagnostic exists.
5. With no type error it checks ownership, one function, test block or field default at a time (NX0201 to NX0205 and NX0207 to NX0211); headers give NX0206 and NX0208.

A check that gives `0` has no syntax, name, type, constraint, conformance or ownership error that this version can find, and nothing more. A loan through the result of a call, and a view that a call may store, are followed from the signature of the callee ([ADR 0020](decisions/0020-loan-checking.md) and [ADR 0023](decisions/0023-call-loans.md)).

### `nex build`

`nex build [--release] [--emit=ir|asm|llvm-ir] [-o <path>] <path>` writes diagnostics as text on standard error; it has no `--json` and no `--max-errors`. It reports what `nex check` reports and, where the check passes, `NX1001`, `NX1002` and `NX1003`; `--emit=ir` never reports `NX1002`, as it stops before the backend. With `--emit` the printed form goes to standard output, and a package with an error prints none.

A package without `main` becomes a library. One with exports comes with its C header, `<name>.h` beside `<name>.lib` ([ADR 0035](decisions/0035-c-exports.md)): the name of the output with the extension `.h`, also with `-o`. The two are replaced together, and a failure that is reported changes neither, except that an earlier header that cannot be put back is named with the `.old` file that holds it. An earlier file is replaced by the header only if it starts with the line `/* Generated by nex build. Do not edit: a build replaces this file. */`. A library without exports gets no header; where one of an earlier build lies beside it, the build warns and keeps it. `--emit` writes no file.

The exit status is `0` on success, also with a warning about a file of an earlier build that could not be removed or about a header that is left beside a library without exports; `1` when a diagnostic is an error or the output cannot be made, also where the file at the path of the PDB or of the header is not one that a build may replace; `2` for a usage error, for a package with no name and no `-o`, for an output path that cannot be converted or made absolute, for an output, a PDB or a header that is a file of the package, for a program named `.pdb` in a build without `--release`, for a library with exports named `.h`, for a header that would be named `stdint.h` or `stddef.h` in any case, for `--emit` with `-o`, for an argument with a character that the Windows code page lacks, and for a `nex` built without the native backend; and `70` for an internal failure.

### Diagnostic limit

A file that is wrong in every byte would otherwise give one diagnostic for each, so the checker keeps a limited number of diagnostics: 1,000 unless `--max-errors=<n>` says otherwise, and `0` means no limit. The limit counts lexical and syntax diagnostics for each file, and name or type diagnostics once for the whole package. It is a limit of this compiler and not a rule of the language. It was added with slice 3, and it changes neither the shape of the document nor `schema_version`.

- The ones kept are the first `n` in the order above, lexical and syntax counted together.
- When some are left out, one more diagnostic follows them: code `NX0105`, severity `note`, message `N further errors were not reported` (`1 further error was not reported` for one), with the primary range of the first diagnostic left out. When none is left out there is no such note, so a file with exactly `n` diagnostics has none. In a package, each file over the limit has its own note.
- The limit changes nothing else: every file is lexed and parsed to its end, and the exit status is the same, because a limit of one or more keeps at least one error.
- The errors of reading (`NX0001`, `NX0002`, `NX0003`, `NX0306`) are not limited or counted.

### Source input errors

These are the errors of reading the input: the group 00 codes of the [registry](#diagnostic-codes) and NX0306. Every one has a path and no range, except an NX0003 for a line of the manifest. The `<path>` of a file in a package is the one that the [package manifest contract](#package-manifest-and-module-paths) gives.

| Code | When | Primary location | Message |
|---|---|---|---|
| `NX0001` | A file does not exist, is not a regular file or cannot be read (a link under the source root that is named `*.nex` and has no target is such a file), or the source root or any folder below it cannot be listed (reported at the source root) | The path, no range | `cannot read <path>: <reason>`, where the reason is the operating system's text, the literal `the file ended before its measured size` when a read stops short of the size taken before it (the file changed or an I/O error cut the read), or the literal `not a regular file` for a device, FIFO or socket that the driver sees as one (a device name such as `NUL` on Windows can instead give the operating system's own text) |
| `NX0002` | A file is 4 GiB or more, so a byte offset would not fit 32 bits | The path, no range | `<path> is too large: <size> bytes, the limit is 4294967295` |
| `NX0003` | A bad manifest or package: see [its cases](#nx0003-a-bad-manifest-or-package) | A line of the manifest, or a path with no range | Free text |
| `NX0306` | A source file's path is not a [module path](#module-paths) | The file, no range | Free text |

Malformed UTF-8 in a file that was read is NX0101, reported at the lead byte of the first ill-formed sequence (or at the stray byte itself), with a range of one byte, and only for that first one: the file gets one invalid-UTF-8 diagnostic, whether the byte is in code, in a comment or in a string. NX0101 also covers every other malformed token (a bad digit separator, an unterminated string and so on), and each of those is its own diagnostic. Since slice 3 the lexer reports it, at the same place as the slice 2 reader did; the driver no longer checks the bytes itself. The syntax codes NX0102, NX0103 and NX0104 are in the [registry](#diagnostic-codes). `corpus_lint` matches an expected diagnostic by code and line, and the conformance runner by code, severity `error`, file and the line of the range, never by message. A path-only diagnostic has no line, so the runner cannot yet expect NX0306: see the [open question in the corpus contract](#known-gaps).

### Dependency edges and the checked interface

`--emit=deps` prints one line for each module: its path, then `->` and the modules that it imports or relies on for an `impl`, sorted and without repeats. A module relies on the module of an `impl` when it calls a method that the `impl` declares, or gives a type to a parameter whose interface constraint the type meets through it, and a `: I` clause relies on the `impl` that supplies one of its methods. These edges need not be imports, and may form a ring.

The checked interface is what a cache of checked modules compares ([ADR 0041](decisions/0041-module-boundaries.md)). It is one text for each module (`Analysis::checked_interface`, with `Options::keep_interface`), separate from the printed form of `--emit=interface`, not a stable format, and read by nothing yet. It holds:

- the signatures of `pub` functions, methods and interfaces, with parameter names and modes, and the origin of a returned view, written or inferred;
- every `impl`, and the `pub` items: aliases, re-exports and constants with their values;
- every struct and enum, private ones included, as an alias or a signature can lead to one: whether it is `pub`, its `pub` fields, the type and place of every other field, every default as written, whether a field that is not `pub` has no default, whether it contains borrowable storage, which of its parameters it holds by value and whether a struct has a `drop` block ([ADR 0057](decisions/0057-drop-block.md));
- the attributes of items and members;
- for a generic parameter, its constraints and whether a generic body requires that its argument is not a `Result`;
- a constant value that holds a float or an integer over 64 bits also as written, and where a module has a field default or such a value, the values of its private constants too.

Types are expanded through aliases. A rule that reads another module adds its fact here. What another module declares, a re-export or a type in a signature, is named and not copied, so a comparison has to cover the texts of every module that the module depends on, directly or through another (the edges of `--emit=deps`). Not held, because the rules are not built: must-finish types, view structs, `from` cases and optional parameters. A default or such a value is held as written, so a change of a constant of another module that it reads does not show.

## Package manifest and module paths

Status: stable interface, added with slice 4. It fixes what `nex check` accepts as a package: the manifest `nex.toml` and the names of the source files. The decisions are in [ADR 0011](decisions/0011-names-and-modules.md). Codes come from the [registry](#diagnostic-codes). Messages may change between releases. Codes may not.

### What the path of `nex check` names

| `<path>` | Meaning |
|---|---|
| A file | A standalone package of one module, named by the file stem. Only `std.fs` can be imported. Any file name is accepted |
| A directory with `nex.toml` | That package |
| A directory without `nex.toml` but with a directory `src/` | An unnamed package with source root `src` |
| Any other directory | NX0003 |

`nex.toml` must be a regular file or a link to one. Anything else with that name, such as a directory or a link whose target does not exist, is NX0003.

### `nex.toml`

```toml
[package]
name = "records"
source = "src"      # optional, this is the default
```

The reader accepts a strict subset of TOML, meant to mean the same in TOML. The file is UTF-8 without a byte order mark. A line ends with LF or CR LF. No control character other than tab may appear, in comments too: that is U+0000 to U+001F except tab and the line ending, and U+007F.

Each line is one of these:

```text
line    = ws [ comment ]
        | ws "[package]" ws [ comment ]
        | ws key ws "=" ws string ws [ comment ]
ws      = { space | tab }
key     = "name" | "source"
string  = '"' { any character except '"', "\" and tab } '"'
comment = "#" { any character }
```

- `[package]` appears once, before any key.
- `name` is required, once. It is an ASCII identifier that is not a keyword or a reserved word, and not `_`. `nex build` names its output after it. `nex check` checks it and does not use it otherwise.
- `source` is optional, once. It is the source root, relative to the package directory, with `/`. It is not empty, has no empty, `.` or `..` segment (so it neither starts nor ends with `/`), and holds no `\` or `:`. The default is `src`.

**Decided, not implemented (ADR 0021).** The `source` key is removed, so sources live in `src/`. The rules of this contract that name `source` or `<source>` then mean `src`. Today `nex check` still accepts the key as above.

### NX0003: a bad manifest or package

One NX0003 ends the check: nothing else is read or parsed. A wrong line is reported before a missing name, and only the first wrong line is reported. In the table, `<path>` is the argument of `nex check` as given.

| Case | Primary location |
|---|---|
| A line that is not valid UTF-8, or holds a control character, or a CR that no LF follows | That line of `<path>/nex.toml`, without its ending |
| A line that is not blank, a comment, `[package]` or `key = "value"`: another table, text after `[package]`, a key with no `=`, a byte order mark on line 1 | That line |
| A key other than `name` and `source` | That line |
| A key before `[package]` | That line |
| `[package]`, `name` or `source` given twice | The second line |
| A value that is not a string in double quotes, or holds `\` or a tab, or text after the value that is not a comment | That line |
| A `name` that is not an identifier | That line |
| A `source` that breaks the rule above | That line |
| No `name`, for example an empty file or no `[package]` | `<path>/nex.toml`, no range |
| `nex.toml` exists and is not a regular file, for example a directory or a link whose target does not exist | `<path>/nex.toml`, no range |
| A directory with neither `nex.toml` nor `src/` | `<path>`, no range |
| A source root that does not exist or is not a directory | `<path>/<source>`, no range |
| A folder of the source path that is a link to a directory or to nothing ([links](#module-paths)) | That folder, no range |
| A source root with no `.nex` file under it | `<path>/<source>`, no range |

A manifest, a source root or a source file that exists and cannot be read is NX0001. A manifest or source file of 4 GiB or more is NX0002. See the [diagnostics contract](#source-input-errors).

### Module paths

Every file under the source root whose name ends in `.nex` (lower case) is a source file of the package. Other files are ignored, and so is a directory whose name ends in `.nex` (the files inside it are still found). A link whose name ends in `.nex` and whose target does not exist is not ignored: it is NX0001 at its path. The `<path>` argument may itself be a link to a directory, which is followed.

**Links.** A link here is a symbolic link or, on Windows, a junction (a volume mounted on a folder is a junction too). Other reparse points, such as cloud placeholders, are not links. The rules are the same with every standard library.

| Where the link is | What `nex check` does |
|---|---|
| The `<path>` argument, to a directory | Follows it |
| A folder of the source path (`src`, or any part of `source`), to a directory | NX0003 at that folder: `source path goes through a linked directory`. Nothing is read through it |
| A folder of the source path, to nothing | NX0003 at that folder: `source root does not exist` |
| Under the source root, to a directory | Skipped: it is not entered and its name is no module, even when it ends in `.nex` |
| Under the source root, a name ending in `.nex`, to a file | A source file, named by the link |
| Under the source root, a name ending in `.nex`, to nothing or in a cycle | NX0001 at the link |
| Under the source root, any other link to a file or to nothing | Ignored |
| `nex.toml`, to a file | Read |
| `nex.toml`, to nothing | NX0003 at `<path>/nex.toml` |
| A folder of the source path that cannot be followed, such as a cycle | NX0001 at that folder |

A folder under the source root that cannot be listed is NX0001 at the source root. A link that cannot be queried is NX0001 too: at the folder in the source path, at the source root under it. A link to a file as a part of the source path is left to the checks of the source root (not a directory).

**Decided, not implemented (ADR 0021).** A skipped linked directory is warned about. Today it is skipped silently, and no code is assigned to the warning. Files in `tests/` and `benches/` will import the package as an outside user does; this contract does not cover those folders yet.

**This is not confinement.** The rules look at the tree as it is when each path is queried. A link made between the query and the read is followed, and a regular-file link may point anywhere. Do not rely on them to keep a build from reading outside the package.

**What is tested.** Junctions on Windows, with MSVC, clang-cl and GCC (`nex_linked_*` and `nex_dangling_*`): the argument, each position in the source path, nested folders, cycles, dangling links and a folder whose listing is refused. Symbolic links have tests in `package_command_test` that skip where the process may not create them, so they have not run on the development machine, and nothing has run on Linux.

The module path is the file's path from the source root without `.nex`, with `.` for `/`: `network/http.nex` is module `network.http`. Every segment must be an ASCII identifier that is not a keyword or a reserved word, and not `_`. A file whose path breaks this is NX0306, located at `<path>/<source>/<file>` with no range. Every such file is reported, together with the files that cannot be read, in byte order of their paths, and then the check stops before parsing.

A diagnostic in a package file has the path `<path>/<source>/<file>`, with `/`. In every path of this contract that begins with `<path>/`, the `/` and `\` at the end of the argument are not repeated: `pkg/` gives `pkg/nex.toml`. A root such as `/` or `C:\` keeps its one separator.

## `Vec` and `Allocator` in native code

Status: internal to the compiler and its runtime, not a stable ABI ([ADR 0050](decisions/0050-vec-and-allocator-lowering.md), rows 12 to 14). `runtime/nex_rt.hpp` defines it, and it may change with any release of the compiler. Nothing outside `nex` and `nex_rt` may rely on it.

| Type | Layout on a 64-bit target |
|---|---|
| `Vec<T>` | 32 bytes, align 8: data pointer, length, capacity in elements, provider pointer. The data is null where there is no block, which is always so for elements of size zero |
| `Allocator` | One pointer, to a provider of two functions, `allocate(size, align)` and `release(block, size, align)` |

A request is never of 0 bytes and its alignment is at most 16. A library whose code grows, clones, extends, inserts into or removes from a `Vec` calls `memcpy` or `memmove`, which the C host that links it supplies, from any C runtime.

## Conformance corpus format

Status: slice 1 contract. The checker is `tests/conformance/tools/corpus_lint.cpp` (the entry point) with `corpus_lint.hpp` (the implementation).

The corpus states, for each program, whether a conforming implementation accepts it or rejects it with a named diagnostic on a named line. The language rules are in `docs/reference.md`. The format checker does not parse Nex and does not decide whether a program is accepted. No complete Nex compiler exists yet. `nex check` parses every program, resolves its names and, since slice 6, checks its types, results, required constants, constraints and conformances, and the corpus runner (below) checks that. Since slice 8 it also checks moves, origins of returned views, loans and view lifetimes, also through calls, and the runner requires the ownership codes that it gives. A case rejected for a later rule is only shown to be free of the errors that are checked. The native corpus test, built only with `NEX_ENABLE_LLVM=ON`, lists every accepted program: it is built and, where it has a function, run and compared with the interpreter, or it is named with the first `NX1001` or `NX1002` that stops it (`tests/native/corpus_list.hpp`).

Nex source accepts LF and CRLF line endings. Every tool that reads the corpus accepts both. A CR counts as a line ending only before an LF, so a lone CR at the end of a line stays in the text. A UTF-8 byte order mark at the start of a case file, of `coverage.txt` or of the registry is ignored.

### Layout

```
tests/conformance/
  pass/           programs a conforming implementation accepts
  fail/           programs it rejects, each with a diagnostic
  coverage.txt    manifest of ids the corpus must cover
  README.md
  tools/          corpus_lint and its fixtures (never scanned)
```

A runner scans only `pass/` and `fail/`.

A case is one of:

- `<name>.nex` directly in `pass/` or `fail/`: a single-file case.
- a directory `<name>/` whose files are `src/**/*.nex`: a one-revision case.
- a directory `<name>/` whose files are `rev1/src/**/*.nex` and `rev2/src/**/*.nex`: a two-revision case.

The case id is its path below `pass/` or `fail/`.

Layout rules, each breach is `bad-layout`:

- An entry directly in `pass/` or `fail/` is a `.nex` file or a directory. A symbolic link, or any other entry, is `bad-layout`.
- A directory case mixes no layouts: either every file is under `src/`, or every file is under `rev1/src/` or `rev2/src/` and both revisions have a `.nex` file.
- Every file in a directory case is a `.nex` file. Subdirectories are allowed. A symbolic link, or any entry that is neither a file nor a directory, is `bad-layout`.
- `pass/` and `fail/` must exist. `coverage.txt` must exist as a regular file: a directory, a symbolic link or any other entry in its place is `bad-layout`. The registry path must also be a regular file, and a symbolic link in its place cannot be read.
- Every file and directory name below `pass/` and `fail/`, at any depth, matches `[A-Za-z0-9_.-]+`: ASCII letters, digits, underscore, dot and hyphen. A space, any other punctuation and any non-ASCII character make the name `bad-layout`, and the message gives the name. So a path in an `expect:` value is plain ASCII with no space, and it sorts the same on every system.

### Header

The header file is the case file. For a directory case it is the first `.nex` file in byte-wise order of its path relative to the case directory, using `/`. For a two-revision case that file is under `rev1/`.

The header is the run of consecutive lines at the start of the header file that begin with `//! `. Each header line has the form `//! key: value`.

A `//! ` line that is not in the header block is `late-header`. That is a later `//! ` line in the header file, or any `//! ` line in another file of the case. Late header lines are not read.

| Key | Count | Value |
|---|---|---|
| `expect:` | exactly once | the expected outcome, see below |
| `covers:` | at least once | comma-separated manifest ids; a line may list several |
| `runs: slice N` | optional, `pass/` only | `slice`, then N, a positive integer: the implementation slice that first runs the program |

Unknown keys, a header line with no `key:`, an empty `covers:` value, and a repeated `expect:` or `runs:` are `bad-header`. A `runs:` line in `fail/` is `bad-runs`.

### Expected outcome

| Case | Value | Meaning |
|---|---|---|
| `pass/` | `expect: ok` | accepted |
| `fail/`, single file | `expect: NXnnnn line N` | rejected with code NXnnnn on line N of the case file |
| `fail/`, directory | `expect: NXnnnn <path>:N` | rejected with code NXnnnn on line N of `<path>`, given relative to the case directory with `/`, for example `src/b.nex` or `rev2/src/b.nex` |
| `fail/`, directory | `expect: NX0306 <path>` | rejected with NX0306 at `<path>`, with no line, for example `src/my-file.nex` |

NX0306 is about a file's name, so it has no range. It is the only code written without a line, and it has no other form: a line form for NX0306, or a path alone for another code, is `bad-expect`.

- `NXnnnn` is a code in the registry, see `docs/contracts.md`.
- A single-file case accepts any file name, so it cannot expect NX0306.
- `N` is a physical line of the file, from 1 to the file's line count. Header lines count. A final line without a newline counts; a trailing newline adds no line. A CRLF is one line break.
- `pass/` with any diagnostic value is `pass-not-ok`. `fail/` with `ok` is `fail-needs-code`.

### Coverage manifest

`tests/conformance/coverage.txt` holds one `<id> <description>` per line. Lines starting with `#` and blank lines are ignored.

- An id matches `[a-z][a-z0-9_.-]*` and is listed once.
- The description is not empty.
- Every id needs at least one program that covers it, and every id in a `covers:` line must be listed.

A line that does not have a valid id and a description is `bad-layout`.

### Tool

```
corpus_lint <conformance-dir> <registry>
```

- Exit 0 when the corpus is clean.
- Exit 1 when there are problems, when the arguments are wrong (usage error, message on stderr), or when the conformance directory is missing or an input file cannot be read (message on stderr). An input cannot be read when it cannot be opened, is not a regular file, or a read ends before the file's size, because a failed read can look like the end of the file.
- Each problem is one line: `path:line: [id] message`. `path` is relative to the conformance directory with `/`. Problems about `expect:`, `covers:` and `runs:` are reported on that header line of the header file. Manifest problems use `coverage.txt`. Registry problems use the registry path with `/` separators. File-level problems use line 1.
- Problems are printed in a fixed order: registry, then `coverage.txt`, then the cases in `pass/` and then `fail/`, each directory in byte order of its name, and the files inside a directory case in byte order of their relative path; then uncovered manifest entries. The header file is the first file of a case, so its problems, including those about `expect:`, `covers:` and `runs:`, come before the problems of the files after it.
- A failing run ends with `corpus_lint: N problem(s)`.
- A clean run prints one line per manifest entry, in `coverage.txt` order, then the summary:

```
covered <id>: <n> program(s)
corpus_lint: ok (<p> pass, <f> fail, <m> manifest entries)
```

`<n>` counts the distinct programs that list the id. `<p>` and `<f>` count the case entries in `pass/` and `fail/` that have a valid layout.

#### Problem ids

| Id | Reported when |
|---|---|
| `bad-layout` | an entry in `pass/` or `fail/` is not a `.nex` file or a directory; a directory case breaks the layout rules; a file or directory name is outside `[A-Za-z0-9_.-]+`; `pass/` or `fail/` is missing; `coverage.txt` is missing or is not a regular file; a manifest line has no valid id or no description |
| `bad-header` | a header line has no `key:` or an unknown key; `covers:` is empty or has an empty id; `expect:` or `runs:` is repeated |
| `late-header` | a `//! ` line is outside the header block |
| `missing-expect` | the header has no `expect:` line |
| `missing-covers` | the header has no `covers:` line |
| `bad-expect` | the value is not `ok` and not one of the three forms; a line form for NX0306 or a path alone for another code; a line form in a directory case, or a path form in a single-file case |
| `bad-runs` | `runs:` is not `slice N` with N a positive integer, or it is in `fail/` |
| `pass-not-ok` | a `pass/` program expects a diagnostic |
| `fail-needs-code` | a `fail/` program expects `ok` |
| `unregistered-code` | the expected code is not in the registry |
| `bad-path` | a directory case names a path that is not one of its `.nex` files |
| `line-out-of-range` | N is 0 or larger than the line count of the named file |
| `unknown-cover` | a `covers:` id is not in the manifest |
| `duplicate-id` | a manifest id is listed twice; the second line is reported |
| `uncovered-entry` | a manifest id has no covering program |
| `registry` | a registry code has a second row; the second row is reported |

A program that has other header problems still counts toward coverage through its `covers:` lines, so one bad header does not also produce `uncovered-entry`.

### Runner

Slice 3 and slice 4 run `nex check` on every case: `tests/e2e/run_corpus_case.cmake`, registered by `tests/e2e/CMakeLists.txt` as one `nex_corpus_<id>` CTest test per case (the name is `nex_corpus_` and the case id with each `/` written as `_` and nothing else changed, so a single-file case keeps its `.nex`: `nex_corpus_pass_min_generic.nex`, and a directory case has no suffix: `nex_corpus_pass_multi_module_decoder`). The runner is a CMake script and is not part of `corpus_lint`.

- A single-file case is one run, `nex check --json <file>`. A directory case is one run of its directory as a package, or, with `rev1/` and `rev2/`, one run of each revision on its own.
- A `fail/` case whose code `nex check` gives (NX0101 to NX0103, NX0201 to NX0212, NX0301 to NX0307 and NX04xx, NX05xx, NX06xx, NX07xx and NX1004; not NX0605, a limit) must produce, in the run that holds the named file, exactly one diagnostic: that code, severity `error`, in that file, on line N (with a `null` range for NX0306), and exit status 1. Every other run is clean: an empty `diagnostics` array and exit status 0. A case that expects any other later code is only shown to be clean.
- Every run is made twice and must give the same status and byte-identical standard output and standard error. The document validates against [the schema](diagnostics.schema.json), and standard error is empty. For every file of the case `nex_syntax_dump` also runs twice, exits 0 and prints a tree (its output starts with `tree file=`).
- A run that reaches its end writes a stamp, `ran.stamp`, with its case, run count and file count.

Four more tests make sure that the case tests are all there and all ran: `nex_corpus_count` (299 cases in 315 files on the disk), `nex_corpus_registered` (one test per case on the disk, running that case, none disabled, none `WILL_FAIL`, none extra), and `nex_corpus_setup` with `nex_corpus_executed`, the setup and the cleanup of the CTest fixture `nex_corpus` (every case left a stamp with the right counts). A filtered run, such as `ctest -R nex_corpus_pass_min_generic` (a regex, which matches that test), fails `nex_corpus_executed` by design, because it is not a run of the corpus. `ctest -R nex_corpus` runs the corpus alone and is the corpus-only run. An empty selection fails through `noTestsAction: error` of the test presets. Nothing inside CTest can see a run that excludes every corpus test (`-E nex_corpus`).

The checks have negative controls, so that a runner that accepted everything would show. The 55 `nex_runner_*` tests run the real runner on five fixture cases (`tests/e2e/fixtures/corpus`), one type error (`tests/e2e/fixtures/corpus_types`) and one ownership error (`tests/e2e/fixtures/corpus_ownership`): 12 tests in which the runner accepts the faithful double on the five cases and the real tools on all seven, and 43 in which it must fail, for the message of that fault. One shows that a type code that is not given fails, and one that an ownership code that is not given fails; the other 41 put a double (`nex_corpus_double`) in place of the tools, with one fault each (a severity of `warning` or `note`, missing or extra diagnostics, a wrong code, file, line or exit status, a range on the NX0306 fixture, invalid, empty or `{}` JSON, text on standard error, a nondeterministic output, a dump tool that prints nothing, nothing like a tree, exits 1 or differs between runs). The 20 `nex_gate_*` tests do the same for `nex_corpus_registered` and `nex_corpus_executed`.

### Known gaps

- No case expects a path-only code other than NX0306. A case has no manifest and every file of it is read, so NX0002 and the NX0003 of a manifest cannot be written as a case.

- NX0305 (ambiguous root) has no program. The form with a dependency package cannot be a case, because a case has no manifest or dependency package. The form with a module `std` that imports a path starting with `std` could be one, and none was written. `NamesImports.PackageModuleStdMakesStdImportsNx0305` covers it.
