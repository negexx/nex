# Nex language reference

Draft 0.2 · 13 December 2026 · Language design

Nex compiles typed, ownership-checked programs to native code. Begin with [a small program](#the-main-function) or look up a rule below. **Core** describes chosen semantics. **Draft** details are proposed for the first grammar and conformance tests. **Later** marks future work. No working Nex compiler is assumed.

A paragraph that starts **Decided, not implemented (ADR 0021).** states a ruling of the [feature audit rulings](decisions/0021-feature-audit-rulings.md), which the owner accepted. The text around it still gives what `nex check` does and what the conformance corpus expects. Where the two differ, the note is the future rule.

[Overview](../Nex.md) · [Feature decisions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) · [ADR 0003](decisions/0003-language-surface.md)

## Basic concepts

The order follows the [cppreference language index](https://cppreference.com/cpp/language). Each topic describes Nex semantics. Where Nex omits a C++ mechanism, the entry explains the alternative.

| Topic | What to look up |
|---|---|
| [Comments](#comments) | Line, block and documentation comments |
| [ASCII chart](#ascii-chart) | All 128 codes and common escapes |
| [Punctuation](#punctuation) | Operators, delimiters and statement boundaries |
| [Names and identifiers](#names-and-identifiers) | Spelling, reserved words and the wildcard |
| [Types](#types) · [Fundamental types](#fundamental-types) | Scalars, aggregates, type identity and inference |
| [Objects](#objects) · [Scope](#scope) · [Lifetime](#lifetime) | Initialization, borrowing, moves and destruction |
| [Definitions and uniqueness](#definitions-and-uniqueness) | The Nex counterpart to the one-definition rule |
| [Name lookup](#name-lookup) | Modules, methods and receiver permissions |
| [Qualified](#qualified-lookup) · [Unqualified](#unqualified-lookup) · [Argument-dependent lookup](#argument-dependent-lookup) | How the compiler chooses a declaration |
| [As-if rule](#as-if-rule) · [Evaluation order](#evaluation-order) | Observable behavior, evaluation order and optimization |
| [Undefined behavior](#undefined-behavior) | Rejection, recoverable failure, traps and foreign obligations |
| [Memory](#memory) · [Multithreading](#multithreading) | Allocation, aliasing and thread transfer |
| [Character sets and encodings](#character-sets-and-encodings) | UTF-8, bytes and source locations |
| [Phases of translation](#phases-of-translation) | From source files to checked native programs |
| [The main function](#the-main-function) | Entry points, error reporting and exit status |
| [Modules](#modules) | Files, imports, visibility and re-exports |
| [Contracts](#contracts) | Preconditions, assertions and typed failure |
| [Splice specifiers](#splice-specifiers) | Why Nex has no direct equivalent and what could replace it |

The sections below fix the rules a conformance program is judged by. Each rule has its own heading and an example, either in these sections or in the earlier sections and the grammar that the last rows name.

| Rule | Section |
|---|---|
| Access modes, mutable places, `Copy` types | [Access modes and call sites](#access-modes-and-call-sites) · [Copy types](#copy-types) · [Replace](#replace) |
| Moves and use after move | [Implicit transfer sites](#implicit-transfer-sites) · [Use after move](#use-after-move) · [Moves across branches](#moves-across-branches) · [Moves in loops](#moves-in-loops) |
| Exclusive access, `close`, cleanup | [Edit exclusivity](#edit-exclusivity) · [Consuming methods and close](#consuming-methods-and-close) · [Take arguments of failing calls](#take-arguments-of-failing-calls) · [Cleanup order](#cleanup-order) · [Unused values](#unused-values) · [Partial moves](#partial-moves) · [The drop block](#the-drop-block) |
| Views, last use and conflicts | [Forming a view](#forming-a-view) · [Forming a ViewMut](#forming-a-viewmut) · [Returning a ViewMut](#returning-a-viewmut) · [Uses of a view](#uses-of-a-view) · [Borrow lifetime and last use](#borrow-lifetime-and-last-use) · [Whole-owner conflicts](#whole-owner-conflicts) (`NX0201`) · [A view must not outlive its owner](#a-view-must-not-outlive-its-owner) (`NX0202`) · [Temporary owners](#temporary-owners) · [Loans through calls](#loans-through-calls) · [Calls that can store a view](#calls-that-can-store-a-view) |
| Returned views and static data | [Inferred origin](#inferred-origin) · [Two eligible parameters need from](#two-eligible-parameters-need-from) · [The from clause names one eligible parameter](#the-from-clause-names-one-eligible-parameter) · [ViewMut results need an edit origin](#viewmut-results-need-an-edit-origin) · [Error types hold no views](#error-types-hold-no-views) · [Every return must match the origin](#every-return-must-match-the-origin) · [No eligible parameter](#no-eligible-parameter) · [Static data](#static-data) · [Views through results, options and match](#views-through-results-options-and-match) |
| Stored views | [Views stored in structs](#views-stored-in-structs) · [Edit parameters that hold views](#edit-parameters-that-hold-views) |
| Errors and results | [The propagation operator](#the-propagation-operator) · [throw and return forms](#throw-and-return-forms) · [Discarded results](#discarded-results) · [Handling a result with match](#handling-a-result-with-match) · [catch with a fallback value](#catch-with-a-fallback-value) |
| Names, types and matching | [Unresolved names](#unresolved-names) · [Nominal type identity](#nominal-type-identity) · [Struct literals](#struct-literals) · [Exhaustive match](#exhaustive-match) · [Arms must name cases of the scrutinee type](#arms-must-name-cases-of-the-scrutinee-type) · [Match binding modes](#match-binding-modes) · [Private items across modules](#private-items-across-modules) |
| Numbers and indexing | [Integer types and conversions](#integer-types-and-conversions) · [Mixed integer operand types](#mixed-integer-operand-types) · [Narrowing and sign-changing conversions](#narrowing-and-sign-changing-conversions) · [Integer literals](#integer-literals) · [The width of usize](#the-width-of-usize) · [Overflow and constants](#overflow-and-constants) · [Float literals](#float-literals) · [Bounds-checked indexing and get](#bounds-checked-indexing-and-get) · [For ranges](#for-ranges) · [Conditions and operand types](#conditions-and-operand-types) |
| Generics | [Generic types](#generic-types) · [Ordered and Copy constraints](#ordered-and-copy-constraints) · [Operations a constraint justifies](#operations-a-constraint-justifies) · [Generics over views](#generics-over-views) · [Conformance](#conformance) · [Results through type parameters](#results-through-type-parameters) · [Instances](#instances) |
| Files, names and scope | [Modules](#modules) · [Imports and re-exports](#imports-and-re-exports) · [Error types from other modules](#error-types-from-other-modules) · [Import cycles and ambiguous roots](#import-cycles-and-ambiguous-roots) · [Libraries and executables](#libraries-and-executables) · [Duplicate declarations](#duplicate-declarations) |
| Contracts, syntax and reporting | [Compile-time assertions](#compile-time-assertions) · [Lexical and syntax errors](#lexical-and-syntax-errors) · [Statements](#statements) · [Attributes](#attributes) · [One diagnostic per program](#one-diagnostic-per-program) |
| Traps and stubs | [Traps and runtime failure](#traps-and-runtime-failure) · [Names usable without an import](#names-usable-without-an-import) · [Described signatures](#described-signatures) |
| Decided, not implemented ([ADR 0021](decisions/0021-feature-audit-rulings.md)) | [Loop forms](#loop-forms) · [Array repeat](#array-repeat) · [Self and ordered user types](#self-and-ordered-user-types) · [Unsafe code and the C boundary](#unsafe-code-and-the-c-boundary) |

Also see [typed errors](#typed-errors), [tests and diagnostics](#tests-and-diagnostics), [one diagnostic per program](#one-diagnostic-per-program), [ownership and access modes](#ownership-and-access-modes), [views and origins](#views-and-origins), [errors, results and discarded values](#errors-results-and-discarded-values), [types and matching rules the corpus relies on](#types-and-matching-rules-the-corpus-relies-on), [traps and runtime failure](#traps-and-runtime-failure), the [grammar](#grammar) and the [stub declarations the corpus assumes](#appendix-stub-declarations-the-corpus-assumes).

## Comments

**Draft.** A line comment begins with `//` and ends before the next newline or at end of file. A block comment starts at `/*` and ends at its matching `*/`. Allow nesting so temporarily commenting out a block works. An unterminated comment is rejected (NX0101) and reported at its opening delimiter. Treat comments as token separators and preserve line boundaries for diagnostics.

```nex
/// Returns the number of bytes, including any trailing data.
fn size(input: View<u8>) -> usize {
    /* The descriptor already stores the length. */
    return input.len // No scan
}
```

A `///` group documents the following declaration. Inside a string, `"https://example.com"` contains no comment. A formatter should retain comments even on otherwise empty lines.

## ASCII chart

Read the column as the high hexadecimal digit and the row as the low digit. For example, column `0x4_` and row `1` give `0x41`, uppercase A. ASCII occupies one byte per character in UTF-8.

| Low nibble | 0x0_ | 0x1_ | 0x2_ | 0x3_ | 0x4_ | 0x5_ | 0x6_ | 0x7_ |
|---|---|---|---|---|---|---|---|---|
| **0** | `NUL` | `DLE` | `SP` | `0` | `@` | `P` | `GRAVE` | `p` |
| **1** | `SOH` | `DC1` | `!` | `1` | `A` | `Q` | `a` | `q` |
| **2** | `STX` | `DC2` | `"` | `2` | `B` | `R` | `b` | `r` |
| **3** | `ETX` | `DC3` | `#` | `3` | `C` | `S` | `c` | `s` |
| **4** | `EOT` | `DC4` | `$` | `4` | `D` | `T` | `d` | `t` |
| **5** | `ENQ` | `NAK` | `%` | `5` | `E` | `U` | `e` | `u` |
| **6** | `ACK` | `SYN` | `&` | `6` | `F` | `V` | `f` | `v` |
| **7** | `BEL` | `ETB` | `'` | `7` | `G` | `W` | `g` | `w` |
| **8** | `BS` | `CAN` | `(` | `8` | `H` | `X` | `h` | `x` |
| **9** | `HT` | `EM` | `)` | `9` | `I` | `Y` | `i` | `y` |
| **A** | `LF` | `SUB` | `*` | `:` | `J` | `Z` | `j` | `z` |
| **B** | `VT` | `ESC` | `+` | `;` | `K` | `[` | `k` | `{` |
| **C** | `FF` | `FS` | `,` | `<` | `L` | `\` | `l` | `PIPE` |
| **D** | `CR` | `GS` | `-` | `=` | `M` | `]` | `m` | `}` |
| **E** | `SO` | `RS` | `.` | `>` | `N` | `^` | `n` | `TILDE` |
| **F** | `SI` | `US` | `/` | `?` | `O` | `_` | `o` | `DEL` |

`SP` means space, `GRAVE` a backtick, `PIPE` the vertical bar and `TILDE` the tilde. `HT`, `LF`, `CR` and `ESC` are tab (09), line feed (0A), carriage return (0D) and escape (1B) respectively. The chart maps bytes, independently of which punctuation the language accepts.

## Punctuation

**Draft.** Prefer the longest valid token. Treat the closing angle brackets of nested generic types contextually. A newline ends a complete statement outside continuation contexts. Continue inside call arguments and array literals, after an unfinished operator other than `>` or `!`, and before a chained dot. A function header may also break before `->` or `throws`. A closing brace or end of file may finish a statement. Use one statement per line. The exact rules are in [newlines and statement continuation](#newlines-and-statement-continuation) and [ADR 0005](decisions/0005-statement-continuation.md).

| Form | Meaning |
|---|---|
| `( )` · `[ ]` · `{ }` | Calls and grouping, arrays and indexing, blocks and named fields |
| `,` · `:` · `;` | Item separator, type or field separator, element/count boundary in `[u8; 16]` |
| `.` | Select a member of a module, type or instance |
| `.get` · `.missing_length` | Enum case inferred from a known expected type |
| `->` · `=>` | Function result type, match arm or proposed expression body |
| `<T>` · `T: A + B` | Type arguments and intersection of constraints |
| `=` · `+=` · `-=` · `*=` · `/=` · `%=` | Initialization or assignment and compound update |
| `+ - * / %` · `== != < <= > >=` | Arithmetic and comparison |
| `!` · `&&` · two vertical bars | Boolean negation, short-circuit conjunction and disjunction |
| `..` · `^1` | Half-open range or slice and proposed from-end indexing |
| `?` · `_` | Propagate failure and discard a value explicitly |
| `@` | Attribute introducer, as in `@repr(C)` |

In `input[1..]` the missing upper bound is the length. With the proposed end-relative syntax, `input[^1]` requires a nonempty input and `^0` is the end boundary. A spread such as `[..a, ..b]` constructs storage and copies elements. **Draft.** A spread takes a fixed array and adds its length; a spread of anything else is rejected (NX0401), and so is one whose elements are not `Copy` (see [evaluation order](#evaluation-order)). See [collections](https://github.com/negexx/nex/blob/765a180/docs/language/features.md#collections-and-views).

**Decided, not implemented (ADR 0021).** `&`, `|`, `^`, `~`, `<<`, `>>` and their assignments become bitwise and shift operators, as in the [operator reference](proposals/language/operators.md). `^n` still counts from the end at the start of a bound. A shift or bitwise operator needs parentheses when mixed with arithmetic or a different one.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let kind = (header >> 4) & 0x0F
let last = data[^1]
```

## Names and identifiers

**Draft.** Begin with ASCII A–Z, a–z or underscore. Continue with these or a decimal digit. Names are case-sensitive. `UserId` and `user_id` are distinct. Reserve standalone `_` for intentional discard or an ignored pattern position. It never binds a readable variable.

```nex
const max_bytes = 1_024
let actual_size = input.len
var remaining = actual_size
_ = write_statistics()
```

**Naming convention.** Use `PascalCase` for structs, enums, interfaces, type aliases and type parameters. Use `snake_case` for functions, methods, variables, fields, modules, constants, value parameters, attributes and enum cases. Built-in names such as `u32`, `bool` and `str` stay lowercase.

| Kind | Examples |
|---|---|
| Types and type parameters | `HttpRequest`, `IoError`, `Reader`, `T` |
| Values and operations | `request`, `read_header`, `File.open`, `file.close` |
| Constants and value parameters | `max_bytes`, `u32.max`, `n` in `[T; n]` |
| Enum cases | `Method.get`, `.missing_length`, `.some(value)`, `.none`, `.ok(data)`, `.err(error)` |

Capitalization is a style convention. The compiler resolves names by declaration and scope. Visibility comes from `pub`. A linter may suggest a rename. Formatting preserves identifier spelling.

Words used in declarations and control flow such as `fn`, `let`, `var`, `const`, `if`, `return`, `throw` and `throws` cannot serve as ordinary names there. Treat `test` contextually before a test description. The exhaustive token list belongs to the full grammar.

## Types

**Core.** A struct or enum declaration creates a distinct nominal type. Two identical field layouts do not imply interchangeability. A transparent alias denotes the same type. A function's public contract includes its modes, result, error type and any returned borrow origin.

```nex
struct UserId { value: u64 }
struct OrderId { value: u64 }
type Bytes = View<u8>

fn find(id: UserId) throws(LookupError) {
    // ...
}
```

`find(OrderId { value: 7 })` fails during checking. The compiler may infer locals and literals from local context. `payload([])` has a known element type when `payload` accepts `View<u8>`. Reject `let xs = []` without sufficient context. An interface constraint such as `T: Ordered + Copy` permits only operations justified by its declared bounds.

### Fundamental types

| Type | Meaning |
|---|---|
| `bool` | `true` or `false`. No integer truthiness |
| `i8`, `i16`, `i32`, `i64` | Signed integers with the stated bit width |
| `u8`, `u16`, `u32`, `u64` | Unsigned integers with the stated bit width |
| `isize`, `usize` | Signed and unsigned target-sized integers, 64 bits on the first targets |
| `f32`, `f64` | Binary floating point. NaNs require a deliberate ordering policy |
| `void` | Successful completion with no user payload. Omitted function result means `void` |

The initial width set is a draft minimum. Use `usize(byte)` for an explicit widening conversion. Integer overflow traps in ordinary runtime arithmetic. Named checked, wrapping and saturating operations express different policies. Never infer a portable wire layout from the native representation.

`[T; n]`, tuples, `View<T>`, `ViewMut<T>`, `str`, `String`, `Option<T>` and `Result<T, E>` are aggregate or library abstractions. `void` in `Result<void, E>` permits a payload-free success, spelled `.ok()`.

**Draft.** A written type has exactly the type arguments its name takes: one for `View`, `ViewMut`, `Vec` and `Option`, two for `Result`, one for each generic parameter of a struct or enum, and none for any other name, an alias and a type parameter included. Anything else is rejected (NX0401) at the written type.

**Draft.** A struct or enum cannot contain itself by value, directly or through arrays, `Option`, `Result`, or other structs and enums. Containment through a `Vec<T>` or a view is allowed. An alias is transparent here: a type reached through an alias is contained. A cycle of type aliases is rejected too. Both are NX0401: once for each group of structs and enums that contain one another by value, at the field type or payload type that leads round a containment cycle, and once for each group of aliases that name one another, at the alias target of an alias cycle. It is reported in the first declaration on a cycle of the group in diagnostic order. The declarations of a containment cycle are its structs and enums, so in `type R = [S; 1]` with `struct S { x: R }` the diagnostic is at the field. Both are signature errors (see [one diagnostic per program](#one-diagnostic-per-program)).

## Objects

**Core.** An object is a value occupying storage during its lifetime. A name is a binding to a value or borrowed access. A move changes who owns cleanup. It can still move physical bytes. Direct initialization of a fresh result of the destination type creates one logical object.

```nex
const capacity: usize = 4_096
let requested = read_size()
var available = capacity
available -= requested
```

Assume `read_size` returns `usize` and `requested` fits. `const` requires a compile-time initializer, `let` fixes a binding even when computed at runtime, and `var` permits updates. A `let` owner may still be consumed. A mutable binding never grants permission to mutate a shared borrow. Do not read uninitialized values.

### Scope

Parameters live in the outermost scope of the function body, so they are in scope throughout the body. A local enters scope after its initializer. Blocks restrict visibility to their lexical extent. A name in a nested scope may shadow an outer name, a parameter included. Duplicate bindings in the same scope are rejected (NX0303, see [duplicate declarations](#duplicate-declarations)). That includes a `let`, `var` or `const` in the outermost scope of a body that reuses a parameter's name. A method may use bare fields and distinguish shadowed ones with `self.field`. Inside a method a bare field name means `self.field`, so a view formed from it has the receiver as its origin (see [origin of a view](#origin-of-a-view)).

```nex
struct Counter {
    count: usize,

    fn is_empty() -> bool {
        return count == 0
    }

    edit fn set(count: usize) {
        self.count = count
    }
}
```

**Decided, not implemented (ADR 0021).** A bare name that could be both a field and something outside the method, such as a module function or constant, is rejected. Write `self.name` or rename.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
const count: usize = 1

struct Counter {
    count: usize,

    fn is_empty() -> bool {
        return count == 0            // rejected: a field and a module constant
    }
}
```

### Lifetime

A borrow may end at its last use. Cleanup of an initialized owner occurs in reverse initialization order on scope exit, including early return and propagated failure. Ownership transfer cancels the previous owner's cleanup. Partial initialization cleans up only completed parts. No field can be moved out of a type with custom cleanup, which is a struct with a [`drop` block](#the-drop-block).

```nex
let bytes = payload(packet)?
let size = bytes.len
packet.clear()
print(size)
```

Assume `packet` grants exclusive access. Moving `print(bytes.len)` after `clear()` instead of saving the size is rejected. A borrowed result inherits one eligible source. With multiple candidates, write `-> View<u8> from input throws(DecodeError)`. Track this dependency through results, options, matches and subslices. A literal backing a view must survive every use of that view. Reject escapes from temporary or local storage that cannot meet that obligation.

A single field may be moved out of a struct that the function owns, except from a type with a `drop` block (see [partial moves](#partial-moves)).

## Definitions and uniqueness

**Draft.** A definition introduces a type, function, constant or implementation in its owning module. Use a package identity, module path and declaration name to identify an item. Two functions named `parse` in one module conflict even if their parameters differ in the initial subset. The same name in two modules is valid.

Importing or re-exporting an item creates another binding to the same declaration. It cannot produce a second type or method body. A concrete type and interface pair admits one applicable implementation. Repeated generic instantiations with the same definition and arguments must agree across translation units. Diagnose conflicting native export names separately before linking. Nex source files do not textually include one another.

### Duplicate declarations

**Draft.** Two declarations of one name in one scope are rejected (NX0303), reported at the second declaration in source order. The scopes are:

- A module, for its functions, types, constants, aliases, interfaces and imports. An import and a declaration of the same name conflict, and so do two imports that bind the same name.
- A block, for its `let`, `var` and `const` bindings. The outermost block of a function body also holds the function's parameters, so a body-level `let`, `var` or `const` that reuses a parameter's name is a conflict, reported at the later declaration, which is the binding. A nested block may shadow an outer name, a parameter included, and that is not a conflict.
- One declaration, for the parameters of a function (two parameters with one name), the generic parameters of a function, a struct or an enum, and the bindings of one pattern.
- One type, for its members: fields, enum cases, the methods of its body and the methods of every `impl` for it in the package, in one namespace. So a field and a method cannot share a name, and two files cannot both add `show` to one type. Across files the second is the later one by module path. No `impl` has a target with type arguments or an array (NX0606, see [generic types](#generic-types)). The signatures of an interface form its own member namespace.

Functions are not overloaded, so a second `parse` with other parameters is a duplicate. The same name in two modules is not.

```nex
fn parse(input: View<u8>) -> u8 {
    return input[0]
}

fn shadow() {
    let n: usize = 1
    {
        let n: usize = 2                // accepted: an inner block may shadow
        print(n)
    }
    print(n)
}

fn shadow_param(n: usize) {
    {
        let n: usize = 2                // accepted: a nested block may shadow a parameter
        print(n)
    }
    print(n)
}
```

```text
fn parse(input: View<u8>, i: usize) -> u8 {   // rejected (NX0303): parse is already declared in this module
    return input[i]
}

fn twice() {
    let n: usize = 1
    let n: usize = 2                          // rejected (NX0303): n is already bound in this block
}

fn reuse(n: usize) {
    let n: usize = 1                          // rejected (NX0303): n is already bound by the parameter
}

import records.{version}
import other.{version}                        // rejected (NX0303): version is already bound by the first import
```

## Name lookup

**Core.** Resolve a name before checking its use. A known receiver type and its declared interfaces determine the available methods. The signature controls access. Unmarked parameters and instance methods default to `read`. `edit` requires exclusive access and `take` receives ownership. Calling code uses ordinary arguments.

```nex
inspect(packet)    // fn inspect(packet: Packet)
reset(packet)      // fn reset(edit packet: Packet)
submit(packet)     // fn submit(take packet: Packet)
inspect(packet)    // Rejected for a non-Copy packet
```

### Qualified lookup

| Expression | Search |
|---|---|
| `records.payload(bytes)` | Public declarations of an imported module |
| `fs.File.open(path)?` | Associated function of the type selected from `fs` |
| `File.open()?` | Associated function with no arguments, if that signature exists |
| `file.close()?` | Instance method, consuming when declared `take fn close()` |
| `self.count` | Member of the current instance |
| `Method.get` or `.get` | Explicit or contextually inferred enum case |

Resolve the left side of `.` first. A type selects associated members such as `File.open(path)`. A value selects fields and instance methods such as `file.close()`. A module selects exported names. A `static fn` has no receiver, so `file.open(path)` is invalid when `open` is static. Instance methods receive an implicit `self` with their declared permissions.

### Unqualified lookup

Search the nearest lexical bindings first, then the implicit receiver in a method, then the generic parameters in scope, then module declarations and explicit imports, then the small prelude. The implicit receiver offers its **fields** only. A method is not found by a bare name: write `self.name()`. A `static fn` has no receiver. A name in a type position is searched in the generic parameters, then module declarations and imports, then the prelude, and locals and fields do not hide it. Conflicting imports are rejected (NX0303) and reported at the second import (see [duplicate declarations](#duplicate-declarations)). A parameter named `count` wins over the field, so use `self.count` when both are needed. A contextual case like `.get` needs a known enum.

**Decided, not implemented (ADR 0021).** In a method, a name that is both a field and something outside the method (a module declaration, an import or a prelude name) is rejected. A parameter or local still wins over the field.

### Argument-dependent lookup

**Omitted.** Passing a value of type `images.Image` to `save(image)` never implicitly imports `images.save`. Use `images.save(image)` or explicitly import `save`. This avoids changes to free-function lookup when a dependency adds an unrelated declaration. There is no automatic conversion from a visible free function to an instance method.

## As-if rule

**Core.** The compiler may reorder or remove work only when it preserves the specified observable behavior. This includes I/O, observable cleanup, the first failure or trap reached, and the ordering obligations of future synchronization operations. Optimized and debug builds share the same arithmetic and ownership semantics.

```nex
send(connect()?, read_message()?)?
```

Evaluate arguments and field initializers from left to right. If `connect` fails, skip `read_message`. If the second call fails, release the acquired connection before propagating. Enter `send` only when both operands succeed. Boolean conjunction and disjunction short-circuit.

A bounds check may disappear after a proof of safety. Constructing a fresh packet into its result storage avoids a separate temporary. Returning a named packet can still require relocation. Verify physical costs in generated code.

### Evaluation order

**Draft.** These rules fix what an accepted program may observe: which calls run, in what order, and which trap or failure comes first. A part of an expression that is evaluated is evaluated once.

| Form | Order |
|---|---|
| Call | The receiver, then the arguments from left to right, each one completely before the next. The call starts after the last one. A `take` argument moves its binding when it is evaluated, not when the call starts |
| Case and array literal | The payload values or elements from left to right. A spread is evaluated in its place among the elements |
| Struct literal | The fields written, in the order written, then the defaults of the omitted fields in the order the struct declares them |
| Binary operator | The left operand, then the right operand, then the operation. `&&` and the other short-circuit operator evaluate the right operand only when the left one does not decide the result |
| Index `v[i]` | `v`, then `i`, then the bounds check, then the element |
| Range `v[a..b]` | `v`, then `a`, then `b`, then the range check. A from-end bound is counted from the length of `v` after both bounds are evaluated |
| `match` | The scrutinee, once. The arms are tried in the order written, and only the first one that matches runs |
| `?` and `catch` | The operand first. On `.err`, `?` leaves at once and nothing after it is evaluated, and `catch` evaluates its fallback or block, only then |
| `if` | The condition, then one branch. The condition of an `else if` is evaluated only when the ones before it are false |
| `for i in a..b` | `a`, then `b`, once each, before the first pass |

An operand whose value is copied or moved takes that value when it is evaluated. A later part of the same expression that changes the binding does not change it. Parentheses add no evaluation step. The base of an index or a range is lent, not copied: the element is read, or the view formed, after the index or bounds are evaluated.

The order of an assignment depends on its target.

- A target with an index in it, as in `p[i] = v`, `g[i][j] = v` or `g[i].a = v`: the base, then each index with its bounds check from the left, then the right side, then the write. An index out of range therefore traps before the right side runs.
- A target with no index, as in `x = v` or `s.a = v`: the right side, then the target. In `make().a = next()`, `next` runs before `make`.
- A compound assignment, `+=`, `-=`, `*=`, `/=` or `%=`: the target with its checks, then its current value, then the right side, then the operation and the write.

A read of an element or a range lends its base from before the first index or bound until the element or view exists. A write to an element lends its base to edit from before the index is evaluated until the element is written. The base may still be read in that span, as in `p[0] = p[1]`. An index or a right side that edits the base is rejected (NX0204), and one that moves it is rejected (NX0203). Where a named view lends the base, as in `v[empty_out(packet)]`, the conflict is NX0201, reported at the edit or the move itself. In a loop, a later pass that uses a base moved in this way is still NX0203.

A spread copies the elements of its source, so it is allowed only when they are `Copy` ([ADR 0017](decisions/0017-slice-8-rulings.md), clarification 10). A spread of other elements is rejected (NX0401), as in `fn f(a: [Vec<u8>; 1]) -> [Vec<u8>; 1] { return [..a] }`, whether the source is a parameter, a local, a temporary, a literal or a constant. Arrays, and enums with a payload case, are not `Copy`, so neither can be spread as an element, in a constant too. A type parameter is `Copy` only where it declares `Copy`.

**Draft.** A spread lends its source to the literal until the elements are copied, so in `[..a, change(a)]` the edit between is rejected (NX0204). An index or a bound that edits or moves the base of a read, as in `a[grow(a)]` where `grow` edits `a`, is rejected: NX0204 for an edit, NX0203 for a move ([ADR 0017](decisions/0017-slice-8-rulings.md)). Each is reported at the element, index or bound that contains the edit or move.

```nex
fn bump(edit x: u8) -> u8 {
    x = 10
    return 1
}

fn order(edit p: Vec<u8>) -> u8 {
    var x: u8 = 1
    let sum = x + bump(x)        // 2: the left operand is read before the call
    x = 1
    x += bump(x)                 // x is 2: the current value is read before the right side
    p[0] = p[1]                  // accepted: p may be read while it is lent to the write
    p[p.len - 1] = sum
    return x
}
```

```text
fn clear_and_byte(edit packet: Vec<u8>) -> u8 {
    packet.clear()
    return 0
}

fn store_first(edit p: Vec<u8>) {
    p[0] = clear_and_byte(p)     // rejected (NX0204): the right side edits p while p is lent to the write
}
```

## Undefined behavior

**Core goal.** Safe programs should have defined outcomes, including for invalid data. The following distinctions constrain optimization and testing.

| Situation | Outcome |
|---|---|
| Reading a moved non-copyable file or escaping a local view | Reject before running |
| Overflow in a required constant or a provably invalid constant index | Compile-time diagnostic |
| Missing input or an unsuccessful file operation | Recoverable typed error from the relevant API |
| Dynamic out-of-bounds indexing or ordinary integer overflow | Trap, including in release mode. No cleanup guarantee on a fatal trap |
| Calling `get` outside the collection | `.none` under that API's contract |
| Foreign code supplies an invalid pointer despite a documented storage obligation | Outside the safe guarantee. The adapter depends on the caller honoring the contract |

An optimizer cannot assume away the specified trap on a reachable failing path. Safe Nex cannot validate arbitrary foreign provenance. Validate lengths and nullable empty inputs before constructing a view. Keep the remaining trusted assumptions documented at that boundary.

## Memory

A fixed array owns inline elements. A `Vec<T>` owns growable storage and carries access to a compatible allocator. A `View<T>` borrows a contiguous range and a `ViewMut<T>` grants exclusive access. Borrow conversion can form a pointer and length without copying elements. Constructing an owned vector from borrowed elements requires explicit storage and a valid copy or transfer policy.

A live borrowed range blocks invalidating actions on its owner. Use a checked split operation to obtain disjoint exclusive ranges. A scoped allocator must outlive all owners relying on it. The first implementation restricts allocator handles to stable providers. No tracing collector or automatic reference counting is required.

**Implemented (slice 12, step 2, [ADR 0050](decisions/0050-vec-and-allocator-lowering.md)).** `nex check` checks the `Allocator` type, `Vec.new`, `Vec.new_in` and the operations of `Vec` in the [described signatures](#described-signatures), and `nex build` compiles them for Windows x86-64, except where an element holds a `String`. The only provider that a Nex program can get is `Allocator.heap()`, the heap of the process: nothing in Nex makes another. Scoped allocators ([ADR 0049](decisions/0049-scoped-allocators-tied-owners.md)) are not built. No speed is measured.

### Multithreading

**Later.** Begin with single-threaded safe code. A worker transfer must prove exclusive ownership, no outstanding conflicting borrows and transferability of reachable resources. A handle tied to its creating thread stays there even if it has exactly one owner.

A future scoped worker must finish before borrowed storage expires. Shared mutation needs a synchronization contract, including visibility, cancellation and cleanup. Atomic orderings, thread-local initialization and a complete concurrent memory model remain open. No concurrent safety result is claimed.

## Character sets and encodings

**Draft.** Read source as UTF-8. Reject malformed sequences at their source byte range. Accept LF and CRLF as line endings and keep raw byte offsets for diagnostics. Derive line and display coordinates from the original source snapshot. Restrict identifiers to the spelling above initially. Comments and strings may contain non-ASCII text.

```nex
let text = "café"
let bytes = text.bytes()
```

A string literal denotes borrowed static UTF-8 text. The final precomposed character occupies two bytes, giving five bytes total. A `str` slice must start and end on character boundaries. A bound inside a character traps when the slice runs, also where the slice would be empty (see [traps](#traps-and-runtime-failure)). Bytes are arbitrary, so validating `str.from_utf8(bytes)?` may scan the input. `String` owns the storage. The draft escape set includes `\n`, `\r`, `\t`, `\0`, `\\` and `\"`. Raw multiline strings are a later convenience.

**Decided, not implemented (ADR 0021).** One-line raw strings `r"..."` and raw multiline strings `"""` are added, as [literals](#literals) says.

## Phases of translation

1. Read the selected entry point, package metadata and reachable UTF-8 source snapshots.
2. Tokenize and parse declarations, expressions and test items. Retain source ranges.
3. Resolve module paths, names and visibility. Report duplicates and cycles.
4. Type-check signatures and bodies. Resolve access modes, contextual literals and generic requirements. Evaluate required constants with target widths.
5. Build control flow. Track initialization, moved values, borrows and returned origins, including error paths.
6. Lower checked operations, cleanup and results to typed Nex IR. Select reachable specializations and preserve source locations.
7. For native output, verify generated LLVM IR, emit objects and link the selected target. A check-only job stops before code generation.

These are semantic dependencies. The compiler may cache or interleave work when the result agrees with a clean build. See [compiler architecture](architecture.md).

## The main function

**Core.** A hosted application has one designated top-level `main`. It needs no `pub`. A zero-argument `fn main() throws(E)` lets ordinary propagation reach the program boundary. The runtime adapter handles the final result.

```nex
import std.fs.{File, IoError}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

`File.open` is associated with a type. `file.close()` consumes the open file through its `take` receiver. A failed open skips the close. A failed close also consumes the file. The callee handles the resource once on each path. The old binding cannot trigger a second close. A fallback destructor may release an unclosed resource but cannot propagate a flush failure.

| Hosted signature | Process outcome |
|---|---|
| `fn main()` | Normal completion returns status 0 |
| `fn main() -> i32` | Return the explicit process status |
| `fn main() throws(E)` | Fall through for success and status 0. Propagated failure gives status 1 |

**Implemented (Windows x86-64).** `nex build` makes a program that follows the table above; [ADR 0029](decisions/0029-native-runtime.md) (accepted) says what it writes on an error or a trap.

**Draft adapter.** Complete ordinary cleanup first. On error, attempt to write a short static error name to standard error. Reporting failure must not mask status 1. Neither a heap allocation nor exception unwinding is required by this convention. Traps stay fatal. A library requires no entry point, and a package with neither `main` nor `lib.nex` is accepted as a library (see [libraries and executables](#libraries-and-executables)). Freestanding startup is target-specific.

**Decided, not implemented (ADR 0021).** A freestanding mode waits. Every program is hosted for now, and adding the mode later breaks nothing.

## Modules

**Draft.** One source file defines one module. Resolve local dotted paths from the package source root. `src/network/http.nex` maps to `network.http`. `import network.http` binds `http`. A standalone file may act as a target without a manifest. It is one module, named by its file stem, and it can import only `std.fs`. Dependencies are declared separately for package builds.

The manifest `nex.toml` names the package and its source root, `src` by default. See the [package manifest](contracts.md#package-manifest-and-module-paths). Every `.nex` file below the source root is a module. Each folder name and file stem there must be an identifier that is not a keyword or a reserved word, else the file is rejected (NX0306).

```nex
// src/version.nex
pub fn version() -> u32 {
    return 1
}
```

```nex
// src/lib.nex of the records package
pub import version.{version}
```

```nex
// Another package's src/main.nex
import records as rec

fn main() {
    print(rec.version())
}
```

- Plain declarations and ordinary imports are private to the file. `pub` exposes members to importing modules. Fields and methods have their own visibility.
- `lib.nex` publishes the package's public declarations and re-exports. External packages cannot navigate directly to an unexposed implementation file.
- `import records.{version as current}` binds a selected name. `pub import decoder` exposes a whole module. No wildcard imports or automatic argument-based lookup.
- Diagnose ambiguous roots (NX0305), name collisions (NX0303), missing members (NX0301) and import cycles (NX0304), as the sections below say. Resolve a package conflict through a manifest alias. Importing code performs no arbitrary runtime initialization.
- A Nex export does not guarantee a native symbol or foreign layout. Use `@export(C)` ([C boundary](#unsafe-code-and-the-c-boundary)) and the proposed `@repr(C)` contracts separately.

**Decided, not implemented (ADR 0021).** The manifest `source` key is removed, so sources live in `src/`. A linked directory that is skipped is warned about. Files in `tests/` and `benches/` import the package as an outside user does.

### Imports and re-exports

**Draft.** An import binds names in the importing file only. `import version.{version}` binds the item `version` of the module `version`. The braces select the item, so a module and one of its items may share a name. After it, `version` means the function, and the module name `version` is not bound. `import version` binds the module name, and `version.version()` reaches the item.

`pub import version.{version}` in module `api` re-exports the selected names. Any other module of the package may then write `import api.{version}`, as if `api` declared `version`. A name that `api` imports without `pub` is private to `api`. A name that `api` neither declares nor imports is unresolved (NX0301).

```nex
// src/version.nex
pub fn version() -> u32 {
    return 1
}
```

```nex
// src/api.nex
pub import version.{version}
```

```nex
// src/main.nex
import api.{version}

fn main() {
    print(version())                    // accepted: api re-exports version
}
```

```text
// src/api.nex
import version.{version}
```

```text
// src/main.nex
import api.{version}                    // rejected (NX0302): api imports version without pub, so the name is private to api
```

**Draft.** Types are identified by module path and name, not by the imports of the file that spells them. A public function's signature may therefore name a type that its module imported without `pub`. A caller in another module needs no import of its own for that type to call the function or to use the result. The private import is not re-exported, so naming the type through that module is NX0302, reported at that use.

```nex
// src/header.nex
pub struct Header { pub length: u8 }
```

```nex
// src/api.nex
import header.{Header}                   // an ordinary import, private to api

pub fn parse(input: View<u8>) -> Header {
    return Header { length: input[0] }
}
```

```nex
// src/main.nex
import api

fn main() {
    let h = api.parse([1])              // accepted: main needs no import of Header
    print(h.length)
}
```

```text
// src/main.nex
import api

fn show(h: api.Header) {                // rejected (NX0302): api imports Header without pub, so api.Header is private to api
    print(h.length)
}
```

### Types in public signatures

**Draft.** A public signature names only types that a caller can name ([ADR 0041](decisions/0041-module-boundaries.md)). The rule covers `pub` functions; for a type that callers can name, its `pub` methods and fields, those of its `impl` blocks included, and the conformance written on the type (`: I`); for a type that is itself declared `pub`, its generic constraints and, for an enum, its cases, as an alias exports neither a generic type to give arguments to nor the cases of a private enum; the signatures of a `pub` interface; the type of a `pub const`, written or inferred; and the type arguments of a `pub type` alias. Anything else is rejected (NX0307), at the type or the interface name. The header of an `impl` is no signature: a package may keep an interface to itself and still implement it for a public or a built-in type, though the `pub` methods of that `impl` follow the rule.

A caller can name a type that is built in or declared `pub`, and a struct or enum whose module has a `pub type` alias for exactly the type written: `pub type Byte = Box<u8>` covers `Box<u8>` and not `Box<u16>`. Aliases are expanded before the rule is applied, so a private alias of a public type is fine and a private alias of a private type is not. An interface must be `pub`.

```nex
struct Hidden { n: u32 }
pub fn make() -> Hidden { return Hidden { n: 1 } }   // rejected (NX0307): Hidden is private
```

```nex
struct Hidden { n: u32 }
pub type Token = Hidden
pub fn make() -> Hidden { return Hidden { n: 1 } }   // accepted: a caller writes api.Token
```

For a package with `lib.nex`, every type in a signature that `lib.nex` exports must also be reachable through `lib.nex`. That check arrives with package dependencies and is not made yet.

### Error types from other modules

**Draft.** A type of another module is written with its module path, as in `throws(records.DecodeError)`. It is the same type as `DecodeError` inside `records`, and as `DecodeError` after `import records.{DecodeError}`, because a type is identified by its module path and name and not by how a file spells it. `?` compares error types by this identity, so `records.payload(input)?` is accepted in a function that declares `throws(records.DecodeError)`. A `throw .truncated` in that function names a case of `records.DecodeError`.

```nex
// src/records.nex
pub enum DecodeError { missing_length, truncated }

pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[1..]
}
```

```nex
// src/decode.nex
import records

fn first_len(input: View<u8>) -> usize throws(records.DecodeError) {
    let data = records.payload(input)?     // accepted: the error types are the same type
    return data.len
}
```

```text
// src/decode.nex
import records

enum OtherError { broken }

fn first_len(input: View<u8>) -> usize throws(OtherError) {
    let data = records.payload(input)?     // rejected (NX0502): records.DecodeError is not OtherError
    return data.len
}
```

### Import cycles and ambiguous roots

**Draft.** An *import cycle* is a list of modules in which each one imports the next and the last imports the first. A module that imports itself is a cycle of one. A cycle is rejected (NX0304). It is reported at the `import` line of the module whose dotted path sorts last among the modules in the cycle, comparing the paths byte by byte. That is the import in that module which names the next module of the cycle. In the cycle `a`, `b`, `c` the line is the `import a` in `c`.

Modules that are tied together by several cycles get one diagnostic, in the one of them that sorts last. It is at the import that starts the shortest cycle through that module, and of equally short ones at the first in source order.

An *ambiguous root* is an import whose first path name could refer to two things, such as a module `src/records.nex` of this package and a dependency package named `records`. It is rejected (NX0305), reported at the `import` line. A manifest alias for the dependency settles it. A package with a module `std` or `std.*` that imports a path starting with `std` is ambiguous in the same way, because `std` is also the standard library.

**Decided, not implemented (ADR 0021).** The NX0305 message advises renaming the module. The manifest cannot express an alias today, so the alias named above and under [modules](#modules) is not a fix: manifest aliases wait for the dependency design.

```text
// src/a.nex
import b
```

```text
// src/b.nex
import a                                // rejected (NX0304): b sorts last in the cycle a, b
```

```text
// src/main.nex, in a package that has a module src/records.nex and a dependency package named records
import records.{version}                // rejected (NX0305): records names a module and a package
```

### Libraries and executables

**Prototype.** A package that has neither a `main` function nor a `lib.nex` is accepted as a library. Checking a package never needs `main`. A `main` function is required only to build an executable. This has no effect on the conformance corpus, which checks packages and builds none.

```nex
// src/util.nex, in a package with no main and no lib.nex
pub fn double(n: u32) -> u32 {
    return n + n
}
```

## Contracts

A signature is a checkable promise about types, permissions and possible failures. The body must obey it on every exit. Declaring `take` permits consuming a value even if the operation fails. A claimed result origin must be valid in each successful branch.

| Tool | Purpose |
|---|---|
| `throws(E)` | A caller can handle an expected failure |
| `assert(condition)` | A violated invariant traps |
| `comptime assert(condition)` | A false condition rejects the build |
| `@requires` and `@ensures` | Later syntax for side-effect-free caller obligations and result guarantees |

Use a typed error for malformed input. An optional or disabled contract may never be the sole protection against invalid memory access. The draft has no general facility to turn an unchecked assertion into an optimizer assumption.

### Compile-time assertions

**Draft.** `comptime assert(condition)` is checked while the program is checked. The condition is a constant expression, like a `const` initializer, and one that is not is rejected (NX0701). It has type `bool`; a condition of another type is rejected (NX0404). A false condition is rejected (NX0703), reported at the assert statement. A true condition has no effect and no run-time cost. The message form that the catalogue mentions is a Draft cut of the first grammar (see [constants, aliases and tests](#constants-aliases-and-tests)).

```nex
const block_size: usize = 4_096
comptime assert(block_size > 0)         // accepted: the condition is true
```

```text
const block_size: usize = 4_096
comptime assert(block_size == 0)        // rejected (NX0703): the condition is false
```

**Decided, not implemented (ADR 0021).** `assert` and `comptime assert` take an optional string literal message, with no interpolation. An `f"..."` is not accepted there.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
assert(count <= limit, "too many records")
comptime assert(block_size > 0, "block size must be positive")
```

## Splice specifiers

**No direct equivalent.** C++26 can use a reflected entity in source syntax. Nex starts with bounded constant evaluation and ordinary typed declarations. There is no token insertion syntax, textual substitution or arbitrary declaration generator.

```nex
// Later experiment, outside the initial grammar
comptime for field in meta.fields(T) {
    print(field.name)
}
```

Read-only inspection could expose public metadata. Expansion would type-check each generated operation, preserve privacy and record dependencies on the inspected definitions. Limit generated work and identify the originating declaration in diagnostics. Prefer a narrow `@derive(Eq)` before general code generation.

**Decided, not implemented (ADR 0021).** Splicing and `comptime fn` are cut from the catalogue, with compile-time predicates, `nameof` and `typeof`.

## Typed errors

**Core.** `throws(E)` gives a function one recoverable error type. It changes how its body spells successful and failing exits. The caller receives an ordinary result.

```nex
enum DecodeError { missing_length, truncated }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    let n = usize(input[0])
    let body = input[1..]
    if n > body.len {
        throw .truncated
    }
    return body[..n]
}
```

| Written inside a fallible function | Meaning at the result boundary |
|---|---|
| `fn load() -> T throws(E)` | `fn load() -> Result<T, E>` |
| `fn save() throws(IoError)` | `fn save() -> Result<void, IoError>` |
| `return value` | Return `.ok(value)` |
| Fall through or bare `return` for `void` | Return `.ok()` |
| `throw .truncated` | Return `.err(DecodeError.truncated)` when the expected error type is `DecodeError` |
| `let x = load()?` | Bind the success payload, or clean up and return the compatible error |

An explicit `Result` return type without `throws` uses explicit variants. Never wrap a returned result twice. A non-void success path must provide a value. Each `?` applies to a single call, as in `fetch()?.decode()?`. The error types must be identical, or the function's must have a [`from` case](#error-conversion-through-from-cases) for the operand's. A raw result can be returned, forwarded to a handler or matched. An unused binding does not constitute handling.

```nex
let result = payload(bytes)
match result {
    .ok(data) => print(data.len)
    .err(err) => print(err)
}
_ = save_statistics()
```

`_ = expr` evaluates once and drops the result, including owned payloads. Omitting `_ =` for an ignored result is an error. `_ = save()?` propagates failure and ignores only success. The draft `load() catch fallback` evaluates its fallback only on error. A `catch |err|` block has no value, so it must leave the enclosing control flow unless the success type is `void` (see [catch with a fallback value](#catch-with-a-fallback-value)).

**Decided, not implemented (ADR 0021).** `-> Result<T, E>` in a signature is rejected. Only `throws(E)` declares a failing function. `Result` stays a type for bindings, fields and generic arguments.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
fn load() -> Result<u8, IoError>     // rejected
fn load() -> u8 throws(IoError)      // write this
```

## Tests and diagnostics

**Core form.** A contextual `test` block has a descriptive name. The test runner supplies `expect` and isolates each failure. A normal production build omits test bodies and test-only data.

```nex
test "empty input" {
    expect.error(payload([]), .missing_length)
}

test "empty payload" {
    let data = payload([0])?
    expect.equal(data.len, 0)
}

test "truncated input" {
    expect.error(payload([3, 65]), .truncated)
}

test "valid input" {
    let data = payload([3, 78, 101, 120])?
    expect.equal(data.len, 3)
    expect.equal(data[0], 78)
}
```

`expect.error` inspects the raw result. Adding `?` there would propagate the very error under test. The expected case takes its type from that result. `expect.equal` uses actual value first. An unexpected propagated error fails the current test after cleanup. **Draft reporting rule:** a failed expectation records the call site and values in the test context, then continues. A test with any recorded failure fails. Keep negative compilation tests outside executable blocks and check diagnostic code and location.

## One diagnostic per program

**Draft.** Each rejected corpus program has exactly one diagnostic, the one in its header. These rules stop one mistake from being reported twice.

- A lexical or syntax error in any file of a package stops semantic checking of every file of the package. See [lexical and syntax errors](#lexical-and-syntax-errors).
- A program with a rejected signature is not checked further. The checker reports the signature and checks no body and no call of the program. A signature error is a diagnostic reported at a function header (a parameter, the `->` line, a `from` clause or a `throws` clause), at a field or payload of a type declaration or, **Draft**, at an alias target or for a [containment or alias cycle](#fundamental-types). Examples are NX0206, NX0208 and an unresolved type name (NX0301) in a header.
- When two ownership rules apply to one call, the precedence in [edit exclusivity](#edit-exclusivity) picks one, with NX0201 before NX0203 and NX0204. When two of them apply to one access, the first of these is reported: NX0210 or NX0211, NX0208, NX0207, NX0201, NX0203, NX0202, NX0209, NX0204 ([ADR 0019](decisions/0019-loan-rulings.md)).

```text
fn set(edit slot: View<u8>, source: View<u8>) {   // rejected (NX0208): the one diagnostic
    slot = source[1..]                            // not reported: the signature is already rejected
}

fn use_set(source: View<u8>) {
    var s: View<u8> = source
    set(s, source[1..])                           // not reported: no call is checked
}
```

## Ownership and access modes

**Core.** This section says who owns a value after each operation, what a call may do to its arguments and which uses are rejected. Each rule from here to [traps and runtime failure](#traps-and-runtime-failure) has its own heading and an example. The rules about files, scope, contracts and the lexical and syntax forms have their own headings in the earlier sections and in the grammar, and the lookup table above lists them. Accepted examples are `nex` blocks. Rejected ones are `text` blocks, and a comment names the rejected line and its diagnostic code. A rule that says *reported at* names the physical line on which the conformance corpus records the diagnostic. The codes are defined in the [diagnostic registry](contracts.md#diagnostic-codes). No compiler has checked any example here. `nex check` enforces part of these rules: moves and use after move (NX0203, NX0210 and NX0211), mutable places (NX0207), views where none may be (NX0208), conflicts with a loan or a live view inside one function (NX0201, NX0203, NX0204 and NX0209), views that outlive their owner inside one function (NX0202), the origin of a signature (NX0206) and returned views of another origin (NX0205). It follows a loan through the result of a call and a view that a call may store, from the signature of the callee alone ([loans through calls](#loans-through-calls)).

Two kinds of binding matter. An *owning binding* is a binding of a non-view type, such as a `Vec<T>`, a `File`, an array, a struct or an integer. A *view binding* is a binding of a view type or of a type that holds a view: `View<T>`, `ViewMut<T>`, `str` or `Option<View<T>>`. No struct is one (see [views stored in structs](#views-stored-in-structs)). The *root binding* of a place is the name before its first `.` or `[`. The root binding of `pair.first[2]` is `pair`.

The examples use the [stub declarations](#appendix-stub-declarations-the-corpus-assumes), `DecodeError` and `payload` from the [typed errors](#typed-errors) section, `import std.fs.{File, IoError}` and these helpers.

```nex
struct Pair {
    first: Vec<u8>,
    second: Vec<u8>,
}

fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }
fn reset(edit packet: Vec<u8>) {
    packet.clear()
}
fn touch(file: File) { }
fn fill(edit dst: ViewMut<u8>) { }
fn both(take a: Vec<u8>, b: Vec<u8>) { }
fn sized(n: usize, take a: Vec<u8>) { }
fn take_then(take a: Vec<u8>, n: usize) { }
fn take_view(take a: Vec<u8>, b: View<u8>) { }
fn write_both(edit a: ViewMut<u8>, edit b: ViewMut<u8>) { }
fn pair(take a: u32, b: u32) { }
fn put(edit cell: u8, ignored: usize) {
    cell = 1
}
fn empty_out(edit packet: Vec<u8>) -> usize {
    packet.clear()
    return 0
}
fn consume_len(take packet: Vec<u8>) -> usize {
    return packet.len
}
fn pass(take buffer: Vec<u8>) -> Vec<u8> {
    return buffer
}
```

### Access modes and call sites

**Core.** A parameter has one of three modes, written before its name. `read` is the default when no mode is written. A call writes `take` before a named non-`Copy` argument of a `take` parameter, and may write `edit` before an argument of an `edit` parameter (see [call-site markers](#call-site-markers)). It writes nothing else, so the signature says the rest.

| Mode | The callee may | After the call |
|---|---|---|
| `read` | Read the argument. It cannot mutate, move or destroy it | The caller still owns it |
| `edit` | Read and mutate the argument, with exclusive access during the call | The caller still owns it |
| `take` | Own the argument. A non-`Copy` argument moves into the callee | A moved argument is unusable in the caller. A `Copy` argument is copied and the original stays |

A method receiver follows the same table. A plain method reads it, `edit fn` edits it and `take fn` takes it. A `static fn` has no receiver.

**Draft.** An `edit` argument, an `edit fn` receiver and the left side of an assignment must be a *mutable place*. A mutable place is a `var` binding, an `edit` or `take` parameter (a `take` parameter is never a view), `self` inside an `edit fn` or `take fn`, or a field or element of a mutable place. An element reached through a `View<T>` or a `str` is never a mutable place, even when the view is held by a `var` binding, because a view is a shared borrow and a mutable binding never grants permission to mutate it. A `var` view binding may be reassigned, which rebinds it to another view, but its elements cannot be written, and no `ViewMut<T>` can be formed from a `View<T>` or `str` binding itself, nor from an element or subview of one. Writing such an element, or forming a `ViewMut<T>` from the binding or from one of those, is rejected (NX0207), reported at the assignment or at the argument, `return` or initializer that forms it. An element reached through a `ViewMut<T>` is mutable when the `ViewMut` is a binding that holds its own exclusive view: an `edit` parameter, or a local `let` or `var` binding of type `ViewMut<T>`. A `ViewMut<T>` parameter without `edit` is rejected at its signature (see [edit parameters that hold views](#edit-parameters-that-hold-views)). Only an `edit` parameter or a local `let` or `var` binding of type `ViewMut<T>` may be passed on for an `edit` parameter of type `ViewMut<T>`, which reborrows it for the call. The edit exclusivity table then applies to the root of that argument, which is that parameter or local binding (see [edit exclusivity](#edit-exclusivity)). A `let` or `const` binding that is not a `ViewMut`, a `read` parameter, the `self` of a plain method and a call result are not mutable places. A `ViewMut` that a call returns is a call result, so it is not one either, although a subview of it may be passed for `edit`. An `edit dst: ViewMut<T>` parameter lets the callee write elements, as in `dst[i] = x`, but the parameter itself cannot be assigned. Passing a place that is not mutable for an `edit` parameter, or assigning to one, is rejected (NX0207), reported at that argument or assignment. A `let` binding can still be consumed by a `take` use.

```nex
fn tidy(edit scratch: Vec<u8>, take spare: Vec<u8>) {
    reset(scratch)
    reset(spare)
}
```

```text
fn tidy(packet: Vec<u8>) {
    reset(packet)                 // rejected (NX0207): packet is a read parameter, not a mutable place
}

fn count_up() {
    let total: usize = 0
    total += 1                    // rejected (NX0207): total is a let binding
}

fn rebind(edit dst: ViewMut<u8>, edit other: ViewMut<u8>) {
    dst[0] = 1                    // accepted: writes an element
    dst = other                   // rejected (NX0207): the ViewMut parameter itself is not assignable
}

fn through_a_call(edit p: Vec<u8>) {
    fill(whole_mut(p))            // rejected (NX0207): a ViewMut returned by a call is not a mutable place
    fill(whole_mut(p)[1..])       // accepted: a part of that ViewMut is passed for edit
}

fn write_shared(input: View<u8>) {
    var view: View<u8> = input
    view[0] = 1                   // rejected (NX0207): an element reached through a shared view is never a mutable place, even for a var binding
}

fn widen_shared(input: View<u8>) {
    var view: View<u8> = input
    zero_first(view[1..])         // rejected (NX0207): a ViewMut cannot be formed from a subview of a shared view, and zero_first takes edit dst: ViewMut<u8>
}

fn whole_shared(input: View<u8>) {
    var view: View<u8> = input
    let w: ViewMut<u8> = view     // rejected (NX0207): a ViewMut cannot be formed from a shared view binding itself
}
```

```nex
fn rebind_view(input: View<u8>, other: View<u8>) -> usize {
    var view: View<u8> = input
    view = other                  // accepted: a var view binding may be rebound, which writes no element
    return view.len
}
```

**Decided, not implemented (ADR 0021).** A written `read` is cut: a parameter or receiver with no mode reads, and `read` stays the name of that mode.

### Call-site markers

**Core ([ADR 0054](decisions/0054-call-site-edit.md), [ADR 0058](decisions/0058-call-site-take.md)).** `edit` or `take` may stand at the start of an argument. Neither is a keyword: the word is a marker only when a name or `self` follows it, so `take(x)`, `take.f` and a lone `take` keep it as a name. So a marked argument is not written in parentheses: `f(take (x))` calls a function named `take`, which is the one case where parentheses change a program.

- `take` is required before a *named* argument of a `take` parameter whose type at this call is not `Copy`. Named means a local, a parameter, `self` or a field of it, then any fields and indexes, in any parentheses. A constant stays usable, and a range such as `w[1..]` is a new view, so neither is named. A generic value without `T: Copy` counts as not `Copy`.
- `take` is rejected before a `Copy` value, before a constant and before a value with no name, such as a call result, and where the parameter is not `take`.
- `edit` may be written before an argument of an `edit` parameter, is required by `replace`, and is rejected elsewhere.
- A marker is rejected on an argument of a case, a conversion, `print`, `assert`, `expect.equal` and `expect.error`.

Each of these is NX0212, and the message says what to type. A marker changes nothing that is emitted, and does not stand in for the move rules. Where an argument can never be moved, the move is what is reported, with or without `take`: `destroy(x)` and `destroy(take x)` with a `read` parameter `x` are both NX0211, and a field of a struct with a `drop` block is NX0210. A `take fn` receiver and the other [implicit transfer sites](#implicit-transfer-sites) are not marked, so `file.close()` and `destroy(r?)` end `file` and `r` with no word.

```nex
fn destroy(take data: Vec<u8>) { }

fn run(take packet: Vec<u8>) {
    destroy(take packet)          // packet cannot be used after this
}
```

```text
fn run(take packet: Vec<u8>, n: u32) {
    destroy(packet)               // rejected (NX0212): write take packet
    pair(take n, n)               // rejected (NX0212): n is Copy, so it stays usable
}
```

### Copy types

**Core.** A `Copy` value is duplicated at every site where a non-`Copy` value would move, and the original stays usable. These are the types the first version treats as `Copy`.

| Type | `Copy` | Label |
|---|---|---|
| `bool`, `i8` to `i64`, `u8` to `u64`, `isize`, `usize`, `f32`, `f64` | Yes | Core |
| `View<T>`, `str` | Yes. A copy is another shared view with the same origin | Draft |
| An enum none of whose cases has a payload | Yes | Draft |
| A struct, or an enum with a payload | No, unless it is declared with `@derive(Copy)` and every field or payload type is `Copy` | Prototype |
| `Option<T>` and `Result<T, E>` | Yes when every type argument is `Copy`, and `void` is `Copy`. This is an explicit exception to the row above, because these two enums are built in | Draft |
| `ViewMut<T>` | No. It cannot be copied into a second active mutable view | Core |
| `Allocator` | Yes. It owns nothing and has no cleanup | Draft |
| `[T; n]`, `Vec<T>`, `String`, `File` | No | Draft |
| A struct or enum that contains a type marked No | No | Draft |

The constraint `T: Copy` is satisfied exactly by the types marked Yes. A deep copy of an owning binding is never implicit. `v.clone(mem)` is an explicit call that allocates through `mem`. A view is `Copy`, but copying it does not end the borrow: both views keep their owner borrowed until each has been used for the last time (see [borrow lifetime and last use](#borrow-lifetime-and-last-use)).

```nex
fn total(input: View<u8>, n: usize) -> usize {
    let again = input             // View is Copy, so input stays usable
    let m = n                     // a scalar is Copy
    return again.len + input.len + m
}
```

```text
fn dup(take packet: Vec<u8>) {
    let copy = packet             // Vec is not Copy, so this moves packet
    peek(packet)                  // rejected (NX0203): packet was moved on the previous line
}
```

**Decided, not implemented (ADR 0021).** A struct is `Copy` only with `@derive(Copy)`, and only when every field is `Copy`. A type with a `drop` block cannot be `Copy`.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
@derive(Copy)
struct UserId { value: u64 }
```

**Decided, not implemented (ADR 0021).** `clone` stays on `Vec`, `String` and `Map` when their elements can be cloned. The compiler has `clone` on a `Vec` whose elements are `Copy`, and rejects it on any other element (NX0401). `clone` of a `String`, of a `Map` and of a `Vec` of owners is not in the compiler. `@derive(Key)` makes a type a map key, in place of separate `Eq` and `Hash`.

### Implicit transfer sites

**Core.** A *move* gives ownership of a whole non-`Copy` value from one binding to another place. Nex writes no marker for it, except on a [call argument](#call-site-markers). A value moves at exactly these sites, and a `Copy` value is copied at the same sites.

| Site | Example |
|---|---|
| An argument for a `take` parameter, or the receiver of a `take fn` | `consume(take packet)`, `file.close()` |
| The initializer of a binding | `let moved = packet`, `var slot = packet` |
| The right side of an assignment | `slot = packet`, `holder.buf = packet` |
| The operand of `return` or `throw`, and the expression of an expression body | `return packet`, `throw failure`, `fn take_it(take packet: Vec<u8>) -> Vec<u8> => packet` |
| The operand of `?`, the operand of an explicit discard `_ =`, and the operand and the fallback of `catch`, when it is a bare binding | `r?`, `_ = r`, `r catch fallback` |
| The value expression of a `match` arm, when it is a bare binding | `.some(_) => packet` |
| A field initializer of a struct literal, an element of an array literal, or the payload of a case | `Holder { buf: packet }`, `[packet]`, `.some(packet)` |

Any other mention of a binding is a use that does not move it. Passing it to a `read` or `edit` parameter, reading `packet.len`, indexing and forming a view are such uses.

**Draft.** Every expression value is produced into a new owner, such as a binding, an argument, an operand or a field, or it is discarded with `_ =`. So a transfer site stays a transfer site when its expression is the value of a larger one. The value expression of a `match` arm, and the operand and fallback of `catch`, pass their position through. A bare non-`Copy` binding in one of them moves when the enclosing expression's value is taken by a transfer site. Parentheses are transparent to ownership, access modes and place identity: `(e)` means what `e` means in every position, so adding or removing redundant parentheses never changes a program. `peek((packet))`, `(packet).len`, `(packet)[1..]`, `match (packet)`, `fill((w))` and `return (packet)` with a `View<u8>` result do what the same forms without parentheses do and move nothing, and `let c = (packet)` moves because `let` is a transfer site. In `let kept = match flag { .some(_) => a, .none => b }`, `a` moves when the first arm is taken and `b` moves when the second is. An arm that is not taken moves nothing. After the `match`, a binding is moved if any arm moved it (see [moves across branches](#moves-across-branches)). A scrutinee that is a place is not a transfer site unless `match take` is written: its patterns copy `Copy` payloads and lend the others (see [match binding modes](#match-binding-modes)), and a binding of the whole of a non-`Copy` place is rejected, so nothing moves out of it. A temporary scrutinee, as in `match make() { s => keep(s) }`, is its own owner, and a binding of the whole of it moves it. A wildcard binds nothing and is allowed on either. No other position holds a value. A block arm yields no value in the first version, since its type is `void` (see [exhaustive match](#exhaustive-match)), and a bare name that is a statement of a block is NX0103, so a block has no tail value that could move a binding. `if` is a statement and has no value form. The operators of the first version apply to scalars only, so an operand never moves a non-`Copy` value.

**Draft.** Arguments are evaluated left to right, and the receiver comes first. A `take` argument moves its binding when that argument is evaluated, not when the call starts. A later argument of the same call that mentions the binding is therefore a use after move (NX0203), reported at that later argument. A `Copy` value that an earlier argument read out of the binding, as in `sized(packet.len, take packet)`, is not affected. [Edit exclusivity](#edit-exclusivity) gives the other argument combinations.

**Draft.** `r?` where `r` is a binding of type `Result<T, E>` moves the whole `Result`, not only its payload, unless the `Result` is `Copy`, which it is when `T` and `E` are. After `let a = r?` the binding `r` is moved, and a second `r?` is a use after move (NX0203). The operand of `catch` moves the same way. An explicit discard moves a non-`Copy` binding too: after `_ = r`, a later `r?` is NX0203. The fallback of `catch` moves its binding only on the path that evaluates it (see [moves across branches](#moves-across-branches)). A call or any other expression that is not a bare binding holds nothing to move. A bare binding that is a `read` or `edit` parameter cannot be moved out of, so `r?`, `r catch ...` and `_ = r` on one are rejected (NX0211), reported at the operand.

Only a binding that holds its value can be moved: a `let` or `var` binding, a `take` parameter, or `self` inside a `take fn`. A `read` or `edit` parameter lends the caller's value, so moving a non-`Copy` value out of one is rejected (NX0211), reported at the transfer site. That includes the operand of `?`, `catch` and `_ =`, as in `r?` with a `read` or `edit` parameter `r`. A `ViewMut<T>` binding is not `Copy`, so `let w2 = w` moves it. Passing a `ViewMut` binding that holds its own exclusive view (an `edit` or `take` parameter, or a local binding) for an `edit` parameter of type `ViewMut<T>` is not a transfer. It reborrows the view for the call, and the binding stays usable.

**Draft.** Returning a bare binding that is an `edit` parameter of type `ViewMut<T>` is a move of a value the caller lent, so it is rejected (NX0211), reported at the `return`. It is not the conversion that forms a `ViewMut` from an owner at a `return`, which stays accepted where rule 4 allows the result type (see [forming a view](#forming-a-view) and [returning a ViewMut](#returning-a-viewmut)).

A pattern that binds a `Copy` payload, such as `.ok(data)` over a `View<u8>`, copies it. A payload that is not `Copy` is lent to its binding, or given to the arm, as [match binding modes](#match-binding-modes) says.

**Draft.** The code for taking a value out depends on what is taken ([ADR 0017](decisions/0017-slice-8-rulings.md), [ADR 0056](decisions/0056-match-payload-modes.md)). A field that may not be moved (see [partial moves](#partial-moves)) is NX0210, and an element and a payload that a `match` lends to its binding are NX0211, whatever owns the root, and in a mixed path such as `pairs[0].first` the last step decides. A whole value taken through a loan, such as a binding of the whole of a borrowed scrutinee, is NX0211 when the root is a `read` or `edit` parameter and NX0210 when the function owns the root. `?` and `catch` take the payload of a `Result` binding, which they move, but not of one held in a field or an element, as in `holder.result?` (NX0210).

```nex
fn pass_on(take packet: Vec<u8>) {
    let moved = packet            // packet moves into moved
    consume(take moved)           // moved moves into the take parameter
}

fn sizes(take packet: Vec<u8>) {
    sized(packet.len, take packet)// accepted: packet.len is read before packet moves
}

fn unwrap(take r: Result<File, IoError>) throws(IoError) {
    let file = r?                 // r moves, and file holds the payload
    file.close()?
}

fn choose(take a: File, take b: File, flag: Option<u8>) -> File {
    return match flag {
        .some(_) => a,            // a moves when this arm is taken
        .none    => b,            // b moves when this arm is taken
    }                             // nothing uses a or b afterwards
}
```

```text
fn pass_on(edit packet: Vec<u8>) {
    consume(take packet)          // rejected (NX0211): packet is lent to this function, so it cannot be moved
}

fn twice(take packet: Vec<u8>) {
    both(take packet, packet)     // rejected (NX0203): the first argument moved packet, the second uses it
}

fn unwrap_twice(take r: Result<File, IoError>) throws(IoError) {
    let a = r?                    // moves the whole Result r
    let b = r?                    // rejected (NX0203): r was moved by the first r?
    a.close()?
    b.close()?
}

fn discard_then_unwrap(take r: Result<File, IoError>) throws(IoError) {
    _ = r                         // moves and drops r
    let file = r?                 // rejected (NX0203): r was moved by the discard
    file.close()?
}

fn unwrap_read(r: Result<File, IoError>) throws(IoError) {
    let file = r?                 // rejected (NX0211): r is a read parameter, so ? cannot move it out
    file.close()?
}

fn hand_back(edit w: ViewMut<u8>) -> ViewMut<u8> {
    return w                      // rejected (NX0211): w is an edit parameter, so the exclusive view the caller lent cannot be moved out
}

fn example(take file: File, flag: Option<u8>) {
    _ = match flag {
        .some(_) => file,         // file moves when this arm is taken
        .none    => file,         // and when this arm is taken
    }
    _ = file.close()              // rejected (NX0203): every arm moved file
}

fn open_it(r: Result<File, IoError>) {
    match r {
        .ok(file) => { _ = file.close() },   // rejected (NX0211): file is lent by its pattern, so it cannot be moved
        .err(_) => { }
    }
}

fn reborrow(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    fill(w)                       // accepted: a reborrow for the call, w stays usable
    let w2 = w                    // moves the ViewMut
    fill(w)                       // rejected (NX0203): w was moved on the previous line
}
```

**Decided, not implemented (ADR 0021).** `let p = items[i]` [borrows the element](#bounds-checked-indexing-and-get).

### Use after move

**Core.** After a move, a binding is *moved* until a new value is assigned to it. Every use of a moved binding is rejected (NX0203), whatever the mode of the use: passing it, reading a field or `len`, indexing, calling a method, forming a view, moving it again and returning it. The diagnostic is reported on the line of the first rejected use.

**Draft.** A use needs the value to be there on every path that reaches it, so a temporary or payload that is consumed again after a join or on a later pass is a use after move too. Code that cannot be reached has no ownership diagnostics. `nex check` reports each move once, at the first use in source order that it reaches.

**Draft.** The diagnostic must also show the move: the place where the value moved and which kind of site moved it. For a call it shows the consuming call and says the parameter is `take`, as `Nex.md` asks. For `let`, assignment, `return` or a struct literal it shows that statement. When the move happened on a branch or in an earlier pass of a loop, it also shows that branch or pass. Assigning to a moved `var` makes it usable again and cleans up nothing, because the old value is already gone.

```nex
fn restart(take first: Vec<u8>, take second: Vec<u8>) {
    var current = first
    consume(take current)
    current = second              // current holds a value again
    peek(current)
}
```

```text
fn twice(take packet: Vec<u8>) {
    consume(take packet)          // moves packet into a take parameter
    peek(packet)                  // rejected (NX0203): use after move, the move is the call above
}
```

### Moves across branches

**Core.** After an `if` chain or a `match`, a binding is available only if it is available at the end of every branch that *continues* to the statement after the merge. A branch that ends in `return` or `throw` does not continue. A failing `?` leaves the function, but a successful one continues, so `?` does not stop a branch from continuing. An `if` with no `else` has an empty `else` branch that continues. So a value moved on one continuing branch is moved after the merge, a value moved on every continuing branch is moved, a value moved on a branch that then assigns it again (a `var`) is available on that branch, and a value moved only on branches that do not continue is available. The right operand of `&&` and of `||` and the fallback of `catch` run on some paths only, and each counts as a branch. A `match` that is used as a value is the same kind of branch. An arm whose value is a bare non-`Copy` binding moves it on that arm only (see [implicit transfer sites](#implicit-transfer-sites)), and after the `match` the binding is moved if any continuing arm moved it. The diagnostic (NX0203) is reported at the first use after the merge and shows the branch that moved the value.

```nex
fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(take packet)
        return                    // this branch does not continue
    }
    peek(packet)                  // accepted: only the branch that returned moved packet
}
```

```text
fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(take packet)      // moved on this branch, which continues
    }
    peek(packet)                  // rejected (NX0203): packet is moved after the merge
}

fn merge_arms(take a: File, take b: File, flag: Option<u8>) {
    let kept = match flag {
        .some(_) => a,            // moves a on this arm only
        .none    => b,
    }
    _ = a.close()                 // rejected (NX0203): a was moved on the .some path, which continues
    _ = kept.close()
}
```

```nex
fn swap_in(take packet: Vec<u8>, take other: Vec<u8>, flag: bool) {
    var current = packet
    if flag {
        consume(take current)
        current = other           // restored on the branch that moved it
    }
    peek(current)                 // accepted: available on both branches
}
```

### Moves in loops

**Core.** `for` is the only loop. Its body may run zero times, once or many times. Two rules decide what is moved, and both report NX0203.

- **Next pass.** A move in the body that reaches the end of the body, and so the next pass, without an assignment that restores the binding is a use after move in that next pass. It is reported at the move inside the loop and shows that the previous pass moved the value.
- **After the loop.** After the loop a binding is moved if and only if some path that leaves the loop normally has it moved. The paths that leave normally are the path that runs zero passes and the paths that finish a pass and then test the loop again. A path that moves the binding and then leaves with `return`, `throw` or a failing `?` does not leave normally. The next use after the loop is the reported line.

A binding declared inside the body is new in every pass and moves freely.

One move is reported once. Where a loop brings a move back to itself, or to a use that comes before it in the source, `nex check` reports it at the move. That includes a use in the same pass, such as the assignment in `holder.buf = eat(take holder)` inside a loop.

```nex
fn reopen(n: usize) throws(IoError) {
    var file = File.open("a.bin")?
    for _ in 0..n {
        file.close()?
        file = File.open("a.bin")?    // restored before the pass ends
    }
    file.close()?
}
```

```nex
fn each(n: usize) throws(IoError) {
    for _ in 0..n {
        let file = File.open("a.bin")?    // a new binding in every pass
        file.close()?
    }
}
```

```nex
fn first_only(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take packet)
        return                    // this path never reaches the next pass or the code after the loop
    }
    peek(packet)                  // accepted: only the zero-pass path leaves the loop normally, and it moved nothing
}
```

```text
fn drain(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take packet)      // rejected (NX0203): the previous pass moved packet
    }
}
```

**Decided, not implemented (ADR 0021).** With [`break` and `continue`](#loop-forms), a `continue` reaches the next pass and a `break` leaves the loop normally, so both rules apply to their paths.

### Edit exclusivity

**Core.** `edit` access is exclusive. **Draft.** Within one call, counting the receiver as the first argument, arguments are evaluated left to right. A `take` argument moves its binding when it is evaluated. The exclusive access of an `edit` argument or of an `edit fn` receiver begins after every argument has been evaluated and lasts until the call returns. A `read` argument that is an owning binding, and any view argument, holds a read borrow until the call returns. A `Copy` value that holds no view, such as `packet.len` or the scalar `n`, is copied when it is evaluated. It moves nothing and holds no borrow, so the rows below about `take` apply only to a non-`Copy` root: `pair(n, n)` with `take a: u32` is accepted. The conflict between two arguments is decided by their root binding. A view of one field and an edit of another field have the same root binding, and conflict. A view that a call returns is a loan too, whether a binding holds it or not ([loans through calls](#loans-through-calls)).

| Arguments of one call with one root binding | Outcome |
|---|---|
| A `take` argument of a non-`Copy` root, then any mention of the root, including `p.len` | Use after move. NX0203 at the later argument |
| A `read` or `edit` argument, then a `take` argument of a non-`Copy` root | NX0204 at the `take` argument |
| `edit` with `edit`, `edit` with `read`, or `read` with `edit`, in either order | NX0204 at the later argument |
| `read` with `read` | Accepted |
| A `Copy` value read out of the root, with an `edit` argument in either order, or before a `take` argument | Accepted |
| A live view binding of the root (a `let` or `var` that holds a view of it), with an `edit` or `take` argument in either order | NX0201 at the `edit` or `take` argument |
| An argument that forms a view of the root inside the call, such as `packet` converted for a `View` parameter or `packet[1..]` | A mention of the root, like any other. It is not a view binding, so it never gives NX0201 |

NX0201 wins over NX0203 and NX0204 when a view binding is involved. When an argument is a view binding of the root of an `edit` or `take` argument, the condition is the whole-owner conflict of [whole-owner conflicts](#whole-owner-conflicts), reported at the `edit` or `take` argument and not at the other one. A view that the call forms from the root is only a mention. So an `edit` argument with a mention of its root is NX0204, as in `append_view(packet, packet)`, and a `take` argument before a mention is NX0203, as in `take_view(take packet, packet)`. A conflict that involves no view binding is NX0204, and a `take` followed by a mention is NX0203.

**Draft.** A `read` argument, an `edit` place that an earlier argument names (`p`, `p[0]` or `p.field`) and any view that an earlier argument evaluates are loans on their root binding. The loan is held while the later arguments are evaluated, including inside nested calls. A later argument whose evaluation edits, clears, reserves or moves that root conflicts with it. A nested edit use of the root is NX0204, the edit case of the table. A nested move of the root is NX0203. Both are reported at the later argument. A nested call that only reads the root, and a read of a `Copy` value such as `p.len`, conflict with nothing, so `resize(p, p.len)` stays accepted. The nested call is not itself an argument of this call, which is why a nested move is NX0203 and not the NX0204 of the table for a direct `take` argument.

**Draft.** A live `ViewMut` is exclusive. A `ViewMut` is live from its creation up to its last use, as any view is (see [borrow lifetime and last use](#borrow-lifetime-and-last-use)). A `read` use of its binding anywhere in that span is rejected (NX0209), reported at that read. A read after the last use is accepted. An `edit` or `take` use is NX0201, as for any view. One read has one code. A read of an owner that was already moved is NX0203, and not NX0209. A read that also conflicts with an `edit` argument of the same call is NX0209, and not NX0204 ([ADR 0019](decisions/0019-loan-rulings.md)). So with `w` live, `append(packet, packet)` is NX0201 at the first argument and NX0209 at the second. A `ViewMut` binding that is passed on for an `edit` parameter is an `edit` argument whose root is that binding, so the table above applies to it. A `ViewMut` parameter is always an `edit` parameter. A view whose type is not `ViewMut` must not be the type of an `edit` parameter. See [edit parameters that hold views](#edit-parameters-that-hold-views).

```nex
fn append(edit dst: Vec<u8>, src: Vec<u8>) { }
fn append_view(edit dst: Vec<u8>, src: View<u8>) { }
fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }
fn resize(edit packet: Vec<u8>, n: usize) { }

fn use_pair(n: u32) {
    pair(n, n)                    // accepted: n is Copy, so the take argument copies it
}

fn merge(edit first: Vec<u8>, edit second: Vec<u8>) {
    append(first, second)         // accepted: two different bindings
    exchange(first, second)       // accepted
    resize(first, first.len)      // accepted: first.len is read before the exclusive access begins
}

fn read_after_last_use(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 1                      // the last use of w
    peek(packet)                  // accepted: w is dead, so packet may be read
}
```

```text
fn merge(edit packet: Vec<u8>) {
    exchange(packet, packet)      // rejected (NX0204): two edit arguments of one binding
    append(packet, packet)        // rejected (NX0204): an edit argument and a read argument of one binding
}

fn parts(edit pair: Pair) {
    exchange(pair.first, pair.second)   // rejected (NX0204): both arguments have the root binding pair
}

fn convert(edit packet: Vec<u8>) {
    append_view(packet, packet)   // rejected (NX0204): an edit argument and a mention of packet, converted to a View. No view binding is involved
}

fn take_first(take packet: Vec<u8>) {
    take_view(take packet, packet)// rejected (NX0203): the first, take argument moved packet before the second mentions it
}

fn nested(take first: Vec<u8>) {
    resize(first, consume_len(first))   // rejected (NX0203): the nested call moves first while the first argument holds its loan
}

fn nested_edit(edit p: Vec<u8>) {
    put(p[0], empty_out(p))       // rejected (NX0204): the nested call edits p while the first argument holds a loan on p[0]
}

fn two_views(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    write_both(w, w)              // rejected (NX0204): two edit arguments with the root w
}

fn merge_view(edit packet: Vec<u8>) {
    let v: View<u8> = packet
    append_view(packet, v)        // rejected (NX0201): v is a live view of packet. Reported at the edit argument
}

fn fill_then_read(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet   // exclusive view of packet
    peek(packet)                  // rejected (NX0209): packet is read while w is live
    w[0] = 1
}
```

**Decided, not implemented (ADR 0021).** Different named fields do not conflict within a function. The same field, array elements, and `self` with one of its fields still conflict. A method call still borrows what its signature says.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
append(edit pair.first, pair.second)     // accepted
exchange(edit pair.first, edit pair.first)   // rejected: the same field
```

### Consuming methods and close

**Core.** A `take fn` consumes its receiver on success and on failure. After `file.close()` the binding `file` is moved, whether `close` returned `.ok()` or `.err(...)`. When `close` fails, `?` returns the error and the file is not cleaned up a second time. If `File.open` fails, no file exists and nothing needs closing. Reusing the binding after `close`, including a second `close`, is a use after move (NX0203), reported at the later use. A `File` that is never closed is cleaned up when its scope ends. That fallback cannot report a flush failure, and no diagnostic is required for a missing `close`.

```nex
fn run() throws(IoError) {
    let file = File.open("records.bin")?
    touch(file)
    file.close()?
}
```

```text
fn run() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
    touch(file)                   // rejected (NX0203): file was consumed by close, even if close failed
}
```

**Decided, not implemented (ADR 0021).** A function that writes to a `File` it owns and lets it go on a successful path without `close()` is an error. Read-only use, early exits by `?` or `throw`, and a file that is returned, passed on or stored are not reported. `_ = file.close()` ignores the failure on purpose.

### Take arguments of failing calls

**Draft.** A `take` parameter is consumed even when the call fails, as `close` shows. `push(take value: T)`, `push_reserved(take value: T)` and `insert(i: usize, take value: T)` follow the same rule. After `files.push(file)?` a non-`Copy` `file` is moved, whether the call succeeded or failed. On success the vector owns the element. On failure the callee cleans the value up exactly once, and the caller does not clean it up again. A `Copy` value is copied, and the original stays usable. A trap in `push_reserved` promises no cleanup. A `take` argument in the scrutinee of a `match` moves when the scrutinee is evaluated, before any arm runs. So in `match files.push(file) { ... }` the binding `file` is already moved in every arm, the `.err` arm included, and a use of it there is NX0203, reported at that use.

```nex
fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(take file)?          // file is consumed here, even when this call fails
}
```

```text
fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(take file)?
    touch(file)                         // rejected (NX0203): push took file, whether or not it failed
}

fn store_match(edit files: Vec<File>, take file: File) {
    match files.push(take file) {
        .ok()   => { }
        .err(_) => touch(file)          // rejected (NX0203): file moved when the scrutinee was evaluated, before this arm ran
    }
}
```

### Cleanup order

**Core.** Cleanup is observable only when a program runs. It never makes a program accepted or rejected, except through the move and view rules in this reference.

- A binding that holds a value with cleanup (a `Vec`, a `String`, a `File`, a struct with a [`drop` block](#the-drop-block) or a type that contains one) is cleaned up when its scope ends, in the reverse of the order in which the bindings were initialized. A function's `take` parameters were initialized before its locals, so they are cleaned up last, in reverse parameter order.
- On `return`, `throw` and a failing `?`, every such binding initialized so far in every enclosing scope is cleaned up, innermost scope first and in reverse initialization order, before the function returns. A binding not yet initialized is not cleaned up.
- A moved value is not cleaned up at its old place. A value moved on only some paths is cleaned up only on the paths where it is still held. **Draft.** `?`, `catch` and `_ =` move a bare operand binding, so the `r` of `r?` is not cleaned up at its old place either.
- **Draft.** A temporary owner (see [temporary owners](#temporary-owners)) is cleaned up at the end of the statement that creates it, in the reverse of the order in which the temporaries were created. If `return`, `throw` or a failing `?` leaves the statement early, the temporaries of the statement and the bindings of its `match` arms and `catch` blocks are cleaned up in the reverse of the order in which they were created, before the bindings outside the statement. So a temporary created before an arm's binding is cleaned up after that binding.
- Arguments and field initializers are evaluated left to right. If a later one fails, the earlier results are cleaned up before the error propagates. A struct or array under construction cleans up only the parts already built.
- **Draft.** Assigning to a `var` that still holds a value evaluates the new value, cleans up the old value and then stores the new one. The `var` keeps the place in the cleanup order that its first initialization gave it.
- **Draft.** The parts of one value are cleaned up in reverse: the fields of a struct in reverse declaration order, and the elements of an array or a `Vec` from the last to the first, a `Vec` after its elements. An enum cleans up the payloads of the case that it holds, from the last to the first.
- A struct with a `drop` block runs the block before its fields are cleaned.
- A struct with a moved field cleans up only the fields that it still holds, in the same reverse order.
- A payload that a `match take`, or a `match` on a temporary, takes from its case and binds to no name is cleaned up on entry to the arm, from the last to the first.
- A fatal trap carries no promise of cleanup.

```nex
fn run() throws(IoError) {
    let first = File.open("a.bin")?     // initialized first
    let second = File.open("b.bin")?    // initialized second
    second.close()?                     // moved: no cleanup at its old place
    touch(first)
}                                       // first is cleaned up here
```

If the second `open` fails, `first` is cleaned up before the error is returned. If `second.close()?` fails, `first` is cleaned up and `second` is not, because `close` consumed it.

### The drop block

**Draft.** A `drop { }` block in a struct is its cleanup hook ([ADR 0057](decisions/0057-drop-block.md)). It has no name, parameters or result, cannot be called and cannot fail. A struct holds at most one (NX0303 at the second). `pub` or an attribute before it, and a block in an enum, an interface or an `impl`, are rejected (NX0102). `drop` is not a keyword: it opens the block only at the start of a struct member and before `{`.

**The body** is checked as an `edit fn` with no parameters, no result and no `throws`, so bare field names work and `return` leaves the block, after which the fields are cleaned. `return` with a value, `throw` and `?` are rejected (NX0504, NX0503, NX0502). The block may read `self` and change its fields. `self` cannot change as a whole: passing it as an `edit` argument, `replace` included, or calling an `edit fn` on it is NX0207, and `self = v` is NX0102, as the syntax has no such assignment. Moving `self`, or a `take fn` on it, is NX0211. No field can be moved out, in the block or anywhere else, also in a `take fn` of the struct (NX0210).

**The type** has cleanup, even if no field needs any, and so has every type that holds it. It is never `Copy`.

**When it runs.** The block runs wherever a value of the struct is cleaned up (see [cleanup order](#cleanup-order)): at the end of a scope or of a `take fn`, on overwriting, at `_ =`, for a temporary and an unbound payload, on `clear`, on a failed `push` or `insert`, and for each element of an array or a `Vec`, from the last to the first. The block runs, then the fields are cleaned in reverse declaration order. It does not run on a move, on `replace`, or for a struct literal that was left early, whose built parts are cleaned on their own. So it runs once for each fully built value on every path that does not trap. A trap, also inside a block, ends the process with no further cleanup. A block that builds a value of its own type may overflow the stack or never end.

**Draft.** A constant has no end at which a block could run, so a `const`, an array length or a `comptime assert` that builds a struct with a block is rejected (NX0701), also as a part of another value or through a field default ([amendment](decisions/0057-drop-block.md#amendment-constants-1-january-2027)). A generic struct may have a block. It checks, and `nex build` rejects its use (NX1001), as for all generic code.

```nex
struct Guard {
    log: Vec<u8>,
    active: bool,

    drop {
        if active {
            log.push(1) catch { }
            active = false
        }
    }

    take fn close() {
        active = false              // the block still runs, and does nothing
    }
}
```

### Unused values

**Draft.** The first version has no unused-value diagnostics. A `take` parameter or a binding that is never used is accepted, and so are an unused `let`, `var` or `const`, an unused `read` or `edit` parameter and a view that is never used. A value that is never moved is cleaned up when its scope ends (see [cleanup order](#cleanup-order)). The one unused value that is rejected is a `Result`, because an unused binding does not handle it (NX0501, see [discarded results](#discarded-results)).

```nex
fn ignore(take packet: Vec<u8>, unused: usize) {
    let spare: usize = 3                // never used, and accepted
}                                       // packet is cleaned up here
```

### Partial moves

**Core.** A single field may be moved out of a struct that the function owns ([ADR 0055](decisions/0055-field-moves-and-replace.md)). That is `x.f` at a transfer site where `x` is a `let`, a `var`, a `take` parameter or an owned pattern binding, and `self.f` in a `take fn`, also as the receiver of a `take fn`. The value of a `match` arm and the fallback of `catch` are transfer sites for a field as for a binding. A `Copy` field is copied, and passing a field to a `read` or `edit` parameter is an ordinary use. The operand of `?`, `catch` and `_ =` moves only a bare name, so write `let r = x.f` first.

**Draft.** A move is rejected (NX0210), reported at the move, for a nested field `x.a.b`, a field of a temporary, of an element or of a value that the function only borrows, and any field of a struct with a [`drop` block](#the-drop-block).

**Draft.** After the move, a use of the field, or of the value as a whole, is rejected (NX0203). The other fields stay usable. `x.f = v` fills the field again, which needs a mutable place, and `x = v` fills everything. A field moved on one continuing branch is moved after the merge. A field move counts as a move of the whole owner for views and loans. Each field that the value still holds is cleaned up once.

```nex
struct Pair {
    first: Vec<u8>,
    second: Vec<u8>,
}

fn inspect_first(pair: Pair) {
    peek(pair.first)              // accepted: a read use of a field, nothing moves
}
```

```nex
fn split(take pair: Pair) -> Vec<u8> {
    return pair.first             // accepted: pair.second is cleaned up here, once
}
```

```text
fn split_lent(pair: Pair) -> Vec<u8> {
    return pair.first             // rejected (NX0210): pair is only borrowed
}
```

### Replace

**Draft.** `replace(edit place, fresh)` is a prelude function ([ADR 0055](decisions/0055-field-moves-and-replace.md)). It moves `fresh` into the place and returns the value that the place held, so it takes a value out of a place that the function does not own. Its signature is `replace<T>(edit place: T, take fresh: T) -> T`, and `T` is solved from the place first, so `replace(edit slot, .none)` works. A program's own `replace` hides it.

- The first argument is written with `edit`, else NX0212. It is any mutable place: an immutable place or a temporary is NX0207, and a moved one NX0203.
- The place is evaluated once, with its index check, then `fresh`, then the two are exchanged. If `fresh` leaves early, the place is untouched.
- Nothing is cleaned up during the call, and no `drop` block runs. The result is an ordinary temporary.
- A view of the place that is live gives NX0201. A direct move or edit of the place in the second argument is NX0204, and a move nested in it NX0203. A value that is `Copy` is copied before the call, so `replace(edit n, n)` is accepted.
- `T` may not hold a view, nor be an `Allocator` or an `Option` or `Result` that holds one (NX0602).
- A `Result` that `replace` leaves in a local must be handled (NX0501).

```nex
fn rotate(edit current: Vec<u8>, take fresh: Vec<u8>) -> Vec<u8> {
    return replace(edit current, fresh)
}

fn take_slot(edit slot: Option<Vec<u8>>) -> Option<Vec<u8>> {
    return replace(edit slot, .none)
}
```

```text
// Decided, not implemented. nex check does not accept this behaviour today.
fn split(take pair: Pair) -> Vec<u8> {
    let first = pair.first            // accepted: pair is owned
    peek(pair.second)                 // accepted
    return first                      // pair as a whole is unusable here
}
```

## Views and origins

**Core** for the rules that a view never outlives its owner and that a live view blocks changes to its whole owner. **Prototype** for origin inference, the `from` clause, which `Nex.md` marks as hypotheses to measure. A *view type* is `View<T>`, `ViewMut<T>` or `str`. A view owns no elements and records a start and a length. The *owner* of a view is the owning binding whose storage it reads. [ADR 0006](decisions/0006-origin-clause.md) holds the decisions about the `from` clause. The registry entry for `NX0201` points here.

**Checked.** `nex check` enforces NX0201 to NX0209 as this part gives them, one function at a time. What a call returns or may store is known from the signature of the callee alone, in this module, in another one or behind an interface. Its known rejections of safe programs are in [calls that can store a view](#calls-that-can-store-a-view) and [ADR 0023](decisions/0023-call-loans.md#known-rejections).

### Borrowable storage

**Core.** A type *contains borrowable storage* when it is a view type, a fixed array `[T; n]`, a `Vec<T>` or a `String`, or when it is a struct, an enum, an `Option` or a `Result` that has a field or payload which contains borrowable storage. A `File` is not borrowable storage. A file has no elements to read, so no view of a file can exist. An owning binding whose type contains borrowable storage can be the owner of views. These are the exact type families that [ADR 0006](decisions/0006-origin-clause.md) calls borrowable storage.

| Contains borrowable storage | Does not |
|---|---|
| `View<u8>`, `ViewMut<u8>`, `str`, `[u8; 4]`, `Vec<u8>`, `String`, `Option<View<u8>>`, a struct with a `Vec<u8>` field | `usize`, `bool`, `f32`, a payload-free enum, `File`, `struct UserId { value: u64 }` |

### Forming a view

**Core** for the conversions between owners and views. **Prototype** for the range forms `owner[a..b]`, `owner[a..]`, `owner[..b]` and `owner[..]`, because the grammar and the feature catalogue label half-open slices Prototype. A view is formed in O(1) and copies no element. These are the ways to form one, and each gives the view an origin.

| Written | Result | Origin |
|---|---|---|
| An array or a `Vec<T>` passed for a `read` parameter of type `View<T>`, returned where the result type is `View<T>`, or bound with `let v: View<T> = owner` | A view of the whole owner | The owner |
| `owner[a..b]`, `owner[a..]`, `owner[..b]`, `owner[..]` on an array or a `Vec<T>` (Prototype) | A subview | The owner |
| `view[a..b]` and the other range forms on a view (Prototype) | A subview | The origin of `view` |
| `let w = view`, or passing a view along | Another view | The origin of `view` |
| An owning mutable place passed for an `edit` parameter of type `ViewMut<T>`, returned where the result type is `ViewMut<T>`, or bound with `let w: ViewMut<T> = owner`. An owning mutable place is an owner such as a `var` binding, an `edit` or `take` parameter that is not itself of a view type (`ViewMut<T>`, `View<T>` or `str`), or a field or element of one | An exclusive `ViewMut<T>` | The owner, exclusively. See [forming a ViewMut](#forming-a-viewmut) |
| A call whose result is view-bearing | The view the callee returns | See [origin of a returned view](#origin-of-a-returned-view) |
| A string literal, an array literal whose elements are all literals, or storage of a named constant | A view of [static data](#static-data) | None |

These conversions are the only implicit conversions between an owning type and a view type. **Draft.** A `ViewMut<T>` does not convert to `View<T>` and is rejected (NX0401). A binding of type `ViewMut<T>` is not an owner here. Passing it for an `edit` parameter of type `ViewMut<T>` is the reborrow described in [implicit transfer sites](#implicit-transfer-sites), and returning an `edit` parameter of type `ViewMut<T>` is NX0211 (see [returning a ViewMut](#returning-a-viewmut)). Bounds are `usize`. A subview of a subview has the origin of the first view, not the intermediate view, so a subview keeps the owner borrowed after the view it was cut from is dead. The range forms check `a <= b <= len` when they run (see [traps](#traps-and-runtime-failure)). A view formed through a field or element path, as in `pair.first[..2]` or `let v: View<u8> = pair.first`, has the root binding `pair` as its owner. **Draft.** A range of a `ViewMut<T>` has type `ViewMut<T>`. It is a part of that view, and what may be done with a part is in [returning a ViewMut](#returning-a-viewmut).

**Draft.** The table shows the annotated forms. The implicit conversion of an owner or a static array literal to a view happens only for an argument of a `read` `View<T>` or `edit` `ViewMut<T>` parameter, at a returned value, and at the initializer of a `let` or `var`, annotated or not. Parentheses are transparent (see [implicit transfer sites](#implicit-transfer-sites)), and `match` arms and `catch` fallbacks pass the place through. Without an annotation the success value of a `catch` gives the type of the binding, and in a `match` the first arm with a type of its own gives it. A numeric literal, `[]`, an array of numeric literals, a `.case` shorthand, `Option.none`, `Result.ok` and `Result.err` have none. The fallback and the other arms can then form a view, from an owner or from [static data](#static-data), as in `let v = parse(input) catch owner`. An assignment, `_ =`, a `take` parameter, a field, a payload, an array element and a `const` do not convert: an owner or an array literal there keeps its own type, and is rejected (NX0401) where a view is expected. The range forms and the calls that return a view give one in any expression, though not in a `const` initializer, where they are not constant (NX0701).

```nex
fn demo(input: View<u8>, edit packet: Vec<u8>) -> usize {
    let whole: View<u8> = packet     // Vec to View, origin is packet
    let tail = input[1..]            // subview, origin is the origin of input
    let again = tail                 // copy of a view, same origin
    return whole.len + tail.len + again.len
}
```

**Decided, not implemented (ADR 0021).** A `ViewMut<T>` can be lent as a `View<T>`. The `ViewMut` cannot be written while that read-only window, or anything from it, is in use.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
fn show(edit out: ViewMut<u8>) {
    out[0] = 1
    send(out)                         // send takes a View<u8>
    out[0] = 2                        // accepted: the window is dead
}
```

### Forming a ViewMut

**Core.** A `ViewMut<T>` grants exclusive access, so it can be formed only from a mutable place (see [access modes and call sites](#access-modes-and-call-sites)): a `var` binding, an `edit` or `take` parameter, or a field or element of one. Forming one from a `let` or `const` binding, a `read` parameter, a call result or, **Draft**, a literal is rejected (NX0207), reported at the argument, `return` or initializer that forms it. While the `ViewMut` is live, the exclusivity rules of [edit exclusivity](#edit-exclusivity) apply to its owner.

**Draft.** A `View<T>` or `str` binding is a shared borrow, so it is never such a place, even when it is a `var` binding. A `ViewMut<T>` cannot be formed from the binding itself, as in `let w: ViewMut<u8> = view` for a `var view: View<u8>`, nor from an element or subview of one. That is rejected (NX0207), reported where the `ViewMut` is formed.

```nex
fn demo(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet      // accepted: packet is an edit parameter
    w[0] = 1
}
```

```text
fn demo(packet: Vec<u8>) {
    let w: ViewMut<u8> = packet      // rejected (NX0207): a ViewMut needs a mutable place, and packet is a read parameter
}
```

#### Returning a ViewMut

**Draft.** A `ViewMut<T>` result needs an `edit` origin (see [ViewMut results need an edit origin](#viewmut-results-need-an-edit-origin)). Three kinds of `return` of a `ViewMut` differ.

- Forming a `ViewMut` from an owner at the `return`, as in `return packet` where `packet` is an `edit` parameter of type `Vec<u8>`, is the conversion in [forming a view](#forming-a-view). It is accepted where rule 4 allows the result type.
- A local `let` or `var` binding of type `ViewMut<T>` that was formed from an owner, such as `let w: ViewMut<u8> = packet`, holds its own exclusive view. Returning it moves that view, and it is accepted where rule 4 allows the result type.
- A bare binding that is an `edit` parameter of type `ViewMut<T>` holds the view that the caller lent. Returning it is NX0211, reported at the transfer site, which for this form is the `return` (see [implicit transfer sites](#implicit-transfer-sites)). The other transfer sites of that table reject it by the same move rule: `=> w`, `.some(w)`, a `let` and an assignment. So `let w2: ViewMut<u8> = w` from an `edit` `ViewMut` parameter `w` is NX0211 at the `let`, which closes the route round the `return` rule.

A returned reborrow of a `ViewMut` parameter is not defined in this version. So a caller never holds two usable exclusive views of one owner. A subview of a `ViewMut`, as in `return w[1..]`, is rejected (NX0207). A part of a `ViewMut` is allowed only as an `edit` argument, such as `fill(w[1..])`, or as the base of an immediate element read, element write or `len`, and every other use of it, a `let` binding or a `return` included, is NX0207 ([ADR 0017](decisions/0017-slice-8-rulings.md)).

```nex
fn leading(edit packet: Vec<u8>) -> ViewMut<u8> {
    let w: ViewMut<u8> = packet      // accepted: w holds its own exclusive view of packet
    return w                         // accepted: the origin is packet, an edit parameter
}
```

```text
fn again(edit w: ViewMut<u8>) -> ViewMut<u8> {
    return w                         // rejected (NX0211): w is an edit parameter, so the view the caller lent cannot be returned
}
```

### Origin of a view

**Prototype.** The *origin* of a view is the owner whose elements it reads, or *static* when it reads static data. A view formed from an owner has that owner as its origin. A subview or a copy has the origin of the view it came from. Inside a function, a view derived from a `read` or `edit` parameter `p` has the origin `p`, which outlives the call. A view derived from a local or a `take` parameter has that binding as its origin, which does not outlive the call. A view derived from a temporary owner has the temporary as its origin, which ends with the statement that creates it (see [temporary owners](#temporary-owners)). A view formed through a field or element path has the root binding as its origin. A call result has the origin of the argument bound to the callee's origin parameter and no other origin, so the other arguments, including `edit` ones, are free again when the call returns. The origin is a property the checker tracks and no program writes it, except as the `from` clause of a signature. **Draft.** Inside a method a bare field name means `self.field`, so a view formed from a bare field has the receiver as its origin. The receiver of a plain method or an `edit fn` is eligible. When it is the only eligible parameter the result needs no clause, as in `tail()` below. When another parameter is eligible too, rule 2 applies and the signature needs `from` (see [two eligible parameters need from](#two-eligible-parameters-need-from)). The receiver of a `take fn` is local, like a `take` parameter.

```nex
struct Frame {
    bytes: Vec<u8>,

    fn tail() -> View<u8> {
        return bytes[1..]            // accepted: bytes means self.bytes, and the origin is the receiver
    }
}
```

```text
struct Frame {
    bytes: Vec<u8>,

    take fn into_tail() -> View<u8> {
        return bytes[1..]            // rejected (NX0202): the receiver of a take fn is local, so the view of bytes escapes
    }
}
```

### Uses of a view

**Core.** These are uses of a view. Each keeps the view live up to that point.

- Reading it: `bytes.len`, `bytes[i]`, `bytes.get(i)`, or using it as the scrutinee of a `match`.
- Passing it as an argument, in any mode.
- Returning it.
- Storing it: binding it, assigning it, or putting it in a case such as `.some(view)`.
- Deriving a subview from it. The new view is live from there until its own last use.
- Using a value derived from it that still holds a view, such as the `Result<View<u8>, E>` that a raw call returned, or the `data` bound in a `match` arm. A value derived from a view that holds no view, such as the `u8` from `bytes[0]`, the `usize` from `bytes.len` or the `Option<u8>` from `bytes.get(0)`, is a plain value and does not keep the view live.

Declaring a view and never using it, shadowing it, and the end of its scope are not uses.

**Draft.** A view that is stored through a `ViewMut` of views, as in `w[0] = p[..]` with `edit w: ViewMut<View<u8>>`, is held by `w` from then on, beside what `w` held before. No local can own storage whose elements are views, so that storage is the caller's, and the exit of the function counts as a use of what was stored there, through a parameter or through a local that such a parameter was moved to: a `p.clear()` after the store is NX0201 even if `w` is not read again ([ADR 0019](decisions/0019-loan-rulings.md)).

```nex
fn first_and_size(edit packet: Vec<u8>) -> usize throws(DecodeError) {
    let bytes = payload(packet)?     // creates a view of packet
    let first = bytes[0]             // a use. first is a u8, not a view
    let size = bytes.len             // the last use of bytes
    packet.clear()                   // accepted: bytes is not used again
    return size + usize(first)
}
```

### Borrow lifetime and last use

**Core.** A view is *live* at a point when some path forward from that point reaches a use of the view, or of a value derived from it, without first assigning the view binding again. The borrow ends at the last use, not at the end of the scope. A view created before a loop and used in the loop body is live throughout the loop, including the part of the body before the use, because the next pass uses it. A view that is never used after it is created is dead at once. A `ViewMut` is live in the same way, from its creation up to its last use, and a read of its owner in that span is NX0209 (see [edit exclusivity](#edit-exclusivity)).

**Draft.** Inside one call, arguments are evaluated left to right, and a `take` argument moves when it is evaluated. The exclusive access of an `edit` argument or an `edit fn` receiver begins after every argument has been evaluated and lasts until the call returns (see [edit exclusivity](#edit-exclusivity)). An `edit` place that an argument names is nevertheless a loan on its root from the moment it is evaluated, so a later argument cannot edit or move that root. So a view that is only read to compute an argument value, as in `packet.reserve(bytes.len)?`, has its last use at that read, before the exclusive access begins, and is dead then. A view that is passed as an argument stays live for the whole call. A `take` argument moves at its own position, so a view that a later argument of the same call reads is still live at the move.

```nex
fn grow(edit packet: Vec<u8>) throws(AllocError) {
    let bytes: View<u8> = packet
    packet.reserve(bytes.len)?   // accepted: bytes.len is read before the exclusive access begins
}

fn early_read(take packet: Vec<u8>) {
    let v: View<u8> = packet
    sized(v.len, take packet)        // accepted: v.len is read first, so v is dead when packet moves
}
```

```text
fn late_read(take packet: Vec<u8>) {
    let v: View<u8> = packet
    take_then(take packet, v.len)    // rejected (NX0201): packet moves here, and v is read by the next argument
}

fn loop_clear(edit packet: Vec<u8>, n: usize) throws(DecodeError) {
    let bytes = payload(packet)?
    for _ in 0..n {
        print(bytes.len)
        packet.clear()               // rejected (NX0201): the next pass uses bytes again
    }
}
```

### Whole-owner conflicts

**Core.** While any view of an owner is live, a use of that owner that needs `edit` or `take` access conflicts with the view. This is the `NX0201` condition: cannot mutate or invalidate an owner while a view of it is live. **Draft.** The owner is the root binding, so the rule covers the whole binding and not the part the view reads. A view of `pair.first` blocks an `edit` or `take` of `pair.second` too. A checked `split_at_mut` primitive can later grant two disjoint ranges. The conflict is reported at the conflicting use, with the place where the view starts and its last use as related locations.

| Use of the owner while a view of it is live | Outcome |
|---|---|
| A `read` use: passing it to a `read` parameter, `owner.len`, reading `owner[i]`, forming another view of it | Allowed. If the live view is a `ViewMut`, it is NX0209 (see [edit exclusivity](#edit-exclusivity)) |
| An `edit` use: passing it to an `edit` parameter, calling an `edit fn` such as `clear`, `reserve`, `push_reserved`, `push`, `insert`, `remove`, `extend` or `pop`, assigning to `owner` or to `owner[i]`, forming a `ViewMut` of it | `NX0201` |
| A `take` use: passing it to a `take` parameter, `let b = owner`, `return owner`, calling a `take fn` such as `close` | `NX0201` |

A view whose origin is static data, or another owner, does not block this owner. The cleanup of the owner at the end of its scope is not a conflicting use, because every view of it must already have had its last use (see [a view must not outlive its owner](#a-view-must-not-outlive-its-owner)). NX0201 takes precedence over NX0203 and NX0204 when a view binding is one of the arguments of the call (see [edit exclusivity](#edit-exclusivity)).

```text
fn inspect(edit packet: Vec<u8>) -> usize throws(DecodeError) {
    let bytes = payload(packet)?
    packet.clear()                   // rejected (NX0201): bytes is used again below
    return bytes.len
}

fn two_parts(edit pair: Pair) {
    let v: View<u8> = pair.first     // a view of pair.first has the root binding pair as its owner
    reset(pair.second)               // rejected (NX0201): a view of any part blocks an edit of any part
    print(v.len)
}
```

```nex
fn inspect(edit packet: Vec<u8>) -> usize throws(DecodeError) {
    let bytes = payload(packet)?
    let size = bytes.len             // the last use of bytes
    packet.clear()                   // accepted: no view of packet is live
    return size
}
```

If `payload` fails, `?` returns before the `clear`. The caller keeps `packet` in both cases.

**Decided, not implemented (ADR 0021).** A view of one named field no longer blocks an `edit` of another named field of the same owner. The same field, array elements, and `self` with one of its fields still conflict.

### A view must not outlive its owner

**Core.** A view may be used only while its origin is alive in the current function. A use of a view whose origin has ended, including returning it from the function, is rejected. This is the `NX0202` condition. These origins end when the function returns: a local `let` or `var` array or `Vec<T>`, and a `take` parameter. A local also ends when the block that declares it ends. A temporary ends earlier, with its statement (see [temporary owners](#temporary-owners)). These origins outlive the call: a `read` or `edit` parameter, and [static data](#static-data), which includes the storage of a named constant. The diagnostic is reported at the use of the dead view, and for a return it is the `return` line. It shows where the owner is declared and where the view was formed.

**Draft.** An owner that ends with its block gives one NX0202, at the next use of a view of it, or at the `return` that has that use. What a `catch` binds ends with its handler, so in `let v = make(b) catch |e| e[..1]` the value of the `catch` is that next use. A view of a local or of a `take` parameter's storage that is stored through a `ViewMut` of views, as in `w[0] = local[..]` with `edit w: ViewMut<View<u8>>`, outlives the function too and is NX0202 at the store. A returned value that uses an owner after its move is NX0203 at that use, and not NX0202 ([ADR 0019](decisions/0019-loan-rulings.md)).

```text
fn local_view() -> View<u8> {
    let local: [u8; 3] = [1, 2, 3]
    return local[..2]                // rejected (NX0202): the view of a local array escapes
}

fn block_scope(edit packet: Vec<u8>) -> usize {
    var v: View<u8> = packet
    {
        let tmp: [u8; 2] = [1, 2]
        v = tmp[..]
    }
    return v.len                     // rejected (NX0202): tmp ended with its block
}

fn keep(take b: Vec<u8>) -> View<u8> {
    return b                         // rejected (NX0202): a take parameter is local to the function
}
```

### Temporary owners

**Draft.** A *temporary owner* is a non-`Copy` owning value that no binding holds. The result of `pass(take b)` in `pass(take b)[..1]` is one, and so is an array literal with a non-literal element. A temporary owner lives until the end of the statement that creates it and is cleaned up there (see [cleanup order](#cleanup-order)). A view whose origin is a temporary owner may be used inside that statement. It may not be bound with `let` or `var`, assigned or returned, because it would be used after its owner is gone. That is NX0202, reported at the `let`, the assignment or the `return` line, and once: what is done with a binding after it is refused is not reported again. A binding that begins after the temporary, such as one of a `match` arm, may hold the view, as it ends first ([ADR 0019](decisions/0019-loan-rulings.md)). [Static data](#static-data), the storage of a named constant included, is not a temporary owner and is exempt.

```nex
fn temp_len(take b: Vec<u8>) -> usize {
    let n = pass(take b)[..1].len    // accepted: the view lives and dies inside this statement
    let s: View<u8> = [1, 2]         // accepted: static data is exempt
    return n + s.len
}
```

```text
fn temp_bound(take b: Vec<u8>) -> usize {
    let v = pass(take b)[..1]        // rejected (NX0202): v would outlive the temporary, which ends with this statement
    return v.len
}

fn temp_assigned(take b: Vec<u8>) -> usize {
    var v: View<u8> = [1]
    v = pass(take b)[..]             // rejected (NX0202): a view of a temporary is assigned and outlives the statement
    return v.len
}
```

### Loans through calls

**Prototype.** The result of a call holds what the argument at the callee's origin holds or lends: the storage of an owner, or what a view views. It holds nothing of the other arguments, and nothing at all if the signature has no origin or says `from static`. Only the signature counts, so a changed body changes no diagnostic of a caller. The rules are the same for a function, a method, a built-in such as `text.bytes()` and a call through a constraint, which has the origin of the interface.

- Every rule of this part applies to the result: NX0201, NX0202, NX0203, NX0204, NX0205 and NX0209, also through `?`, `match`, `catch`, `Option`, `Result` and subviews.
- A result that no binding holds is a loan inside its expression, so `append_view(p, head(p))` is NX0204.
- A `ViewMut` result holds its owner exclusively.
- Where the origin is a `ViewMut` argument, the result holds that binding too, since the elements can be owners. With `let r = row(w)`, `w[0].clear()` is NX0201 while `r` is live. An `Option` or `Result` of a view passes on only what the view views.
- **Exception.** After `x = f(x)`, where `x` is a `var` of type `ViewMut<T>` and `f` borrows from it, the new `x` does not hold `x` itself, so `x[0].clear()` is accepted. It still holds all that the old value viewed ([ADR 0023](decisions/0023-call-loans.md#why-x--fx-releases-x)). Assigning through a name that a `match` binds gets no exception.
- The result holds nothing where the type of the origin argument at that call contains no borrowable storage and holds no type parameter by value.

```nex
interface Rows {
    fn rest(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> from w
}

fn walk<R: Rows>(rows: R, edit w: ViewMut<Vec<u8>>) {
    var x = rows.rest(w)
    x = rows.rest(x)
    x[0].clear()                     // accepted: the old value of x is gone
    x[0].clear()
}
```

```text
fn head(v: View<u8>) -> View<u8> {
    return v[..1]
}

fn twice(edit p: Vec<u8>) {
    append_view(p, head(p))          // rejected (NX0204): head(p) is a view of p
}

fn walk_both<R: Rows>(rows: R, edit w: ViewMut<Vec<u8>>) {
    var x = rows.rest(w)
    x = rows.rest(x)
    w[0].clear()                     // rejected (NX0201): x still holds what w views
    x[0].clear()
}
```

### Calls that can store a view

**Prototype.** A *`ViewMut` of views* is one whose element type contains a view, such as `ViewMut<View<u8>>` or `ViewMut<Option<View<u8>>>`. After a call, each `edit` argument of such a type is taken to hold what every other `read` or `edit` argument, the receiver included, holds or lends. The body is not read, so this is so even if the callee stores nothing. An argument that can lend nothing, such as a `usize`, gives nothing, and neither does static data.

- The call is a store, so the rules of [uses of a view](#uses-of-a-view) apply: the exit of the function counts as a use of what may be stored.
- A view of a local, a `take` parameter or a temporary beside such an argument is NX0202 at the call.
- A `ViewMut` source gives its binding too. If the target's elements contain a `ViewMut` and the source is `edit`, the source is held exclusively, so a read of it is NX0209.

```text
fn put(edit w: ViewMut<View<u8>>, v: View<u8>) {
    w[0] = v
}

fn remember(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {
    put(w, p[..])
    p.clear()                        // rejected (NX0201): w may hold a view of p
}

fn remember_local(edit w: ViewMut<View<u8>>) {
    let local: [u8; 3] = [1, 2, 3]
    put(w, local[..])                // rejected (NX0202): local ends before what w views
}
```

**Known rejections.** These programs can be safe and are rejected:

- After `fill(out, scratch)`, with `edit out: ViewMut<View<u8>>` and `edit scratch: ViewMut<u8>`, any later edit through `scratch`, a second call included, is NX0201: the first call may have stored a view of `scratch` in `out`.
- A local array or `Vec` as scratch space beside a `ViewMut` of views is NX0202, even if the callee only reads it.
- Element types are not compared. A `Vec<u32>` beside a `ViewMut<View<u8>>` counts as stored there, though no `View<u8>` can be of it.
- A view from an `edit fn` of a `T: Copy` counts as a view of the binding, though a `Copy` value owns no storage. So returning it, or letting such a call store it, can be a needless NX0202 or NX0205.

### Origin of a returned view

**Prototype.** These rules are the decisions of [ADR 0006](decisions/0006-origin-clause.md) written as checks. A *view-bearing result* is a `View<T>`, a `ViewMut<T>` or a `str`, alone or inside `Option`, or as the success type of `throws` or of an explicit `Result`. An *eligible parameter* is a `read` or `edit` parameter, or the receiver of a plain method or an `edit fn`, whose type contains [borrowable storage](#borrowable-storage) or holds a type parameter by value, as `T`, `Option<T>` and `Box<T>` do. A `take` parameter and every scalar are not eligible. The receiver of an interface method is always eligible, unless it is `take`. An eligible parameter *visibly holds data* when its type, after aliases, is a view, a fixed array, a `Vec`, a `String`, an `Option` of one of these or a `Result` with one as its success type. An eligible receiver counts as one that does if it is that of an interface method or its type contains borrowable storage. A struct, an enum and a bare `T` do not, so a private field cannot change what a signature means. Each numbered rule has its own heading below, with the line on which a violation is reported and an example. **Draft.** A rejected signature is reported alone (see [one diagnostic per program](#one-diagnostic-per-program)).

1. With no `from` clause and exactly one parameter that visibly holds data, the receiver counted, the result takes that parameter as its origin.
2. With two or more of them and a view-bearing result, the signature needs `from name`.
3. `from` names one eligible parameter, structs and type parameters included, or `self` in a method whose receiver is eligible, or says [`static`](#from-static).
4. A `ViewMut` result needs an `edit` origin.
5. `throws(E)` types, and the `E` of every explicit `Result<T, E>`, hold no views.
6. Every `return` of a view returns the declared or inferred origin, or static data. Under `from static` it returns static data.
7. With nothing to infer from, no `from` and a result that is not a `ViewMut`, the signature is accepted, has no origin, and only static data may be returned. Rule 4 is checked before rule 7.

For a result that is an `Option` or a `Result`, see [views through results, options and match](#views-through-results-options-and-match).

Rules 1 and 2 follow decision 9 of [ADR 0021](decisions/0021-feature-audit-rulings.md). `nex check --emit=interface` prints the origin of each signature as `from name`, an inferred one included, and `from static` where it is written.

#### Inferred origin

**Prototype.** Rule 1. This is why `payload` needs no clause. Nothing is rejected, and the origin of `body[..count]` is the one eligible parameter `input`, because `body` is a subview of `input`. A struct parameter is never inferred from. It is an origin only where `from` names it, and it does not count beside a parameter that visibly holds data. The same holds for a parameter or receiver that holds only a type parameter, such as `t: T`, whose methods may give a view.

```nex
pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    let count = usize(input[0])
    let body = input[1..]            // origin: input
    if count > body.len {
        throw .truncated
    }
    return body[..count]             // accepted: origin is input, the one eligible parameter
}
```

```nex
struct Packet { bytes: Vec<u8> }

fn head(packet: Packet) -> View<u8> from packet {
    return packet.bytes[..1]         // accepted: from names the struct
}

fn rest(packet: Packet, input: View<u8>) -> View<u8> {
    return input[1..]                // accepted: only input visibly holds data, so it is the origin
}
```

```text
fn unnamed(packet: Packet) -> View<u8> {
    return packet.bytes[..1]         // rejected (NX0205): packet is a struct that no from names
}

fn name_of<T: Named>(t: T) -> str {  // Named has fn name() -> str
    return t.name()                  // rejected (NX0205): from t is missing
}
```

#### Two eligible parameters need from

**Prototype.** Rule 2. With two or more eligible parameters that visibly hold data, the receiver counted, and a view-bearing result, a signature with no `from` clause is rejected (NX0206), reported at the line that holds the `->`. A caller that holds the result may still reuse the other argument, because the result borrows only the named origin.

```nex
fn select_field(input: View<u8>, edit scratch: Vec<u8>)
    -> View<u8> from input throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[1..]                // accepted: the declared origin
}

fn run(input: View<u8>, edit scratch: Vec<u8>) -> usize throws(DecodeError) {
    let field = select_field(input, scratch)?
    reset(scratch)                   // accepted: field borrows input only
    return field.len
}
```

```text
fn pick(a: View<u8>, b: View<u8>) -> View<u8> {   // rejected (NX0206): two eligible parameters need from
    return a
}
```

#### The from clause names one eligible parameter

**Prototype.** Rule 3. `from` names exactly one eligible parameter, or `self`. Each of these is rejected (NX0206) and reported at the line that holds the `->`: a `take` parameter, a parameter that neither contains borrowable storage nor holds a type parameter by value, a name that is not a parameter, `from self` in a free function or in a `static fn` or `take fn`, and `from` on a result that holds no view and [no owner](#results-that-hold-an-owner). `from a, b` is a syntax error (NX0102). `from static` names no parameter and follows [its own rules](#from-static).

```nex
struct Frame {
    bytes: Vec<u8>,

    fn body() -> View<u8> from self {
        return bytes[1..]            // accepted: the origin is the receiver
    }
}
```

```text
fn f(take p: Vec<u8>) -> View<u8> from p {            // rejected (NX0206): a take parameter cannot be an origin
    return p[..1]
}

fn g(n: usize) -> View<u8> from n {                      // rejected (NX0206): usize has no borrowable storage
    return []
}

fn h(input: View<u8>) -> usize from input {              // rejected (NX0206): the result holds no view
    return input.len
}

fn m(input: View<u8>) -> View<u8> from other {           // rejected (NX0206): other is not a parameter
    return input
}

fn s() -> View<u8> from self {                           // rejected (NX0206): a free function has no self
    return []
}

fn k(a: View<u8>, b: View<u8>) -> View<u8> from a, b {   // rejected (NX0102): from names one parameter
    return a
}
```

#### ViewMut results need an edit origin

**Prototype.** Rule 4. A `ViewMut` result needs an `edit` origin, named or inferred. A `read` origin is rejected (NX0206), reported at the line that holds the `->`. Rule 4 is checked before rule 7, so a `ViewMut` result with no eligible parameter has no edit origin and is NX0206 at the header, as is one that borrows from an `edit` struct parameter with no `from`, never NX0202 at the `return`.

```nex
fn whole_mut(edit packet: Vec<u8>) -> ViewMut<u8> {
    return packet                    // accepted: the origin is packet, an edit parameter
}
```

```text
fn whole_mut(packet: Vec<u8>) -> ViewMut<u8> {        // rejected (NX0206): packet is a read parameter
    return packet
}

fn make() -> ViewMut<u8> {                               // rejected (NX0206): no eligible parameter, so no edit origin. Rule 4 comes before rule 7
    var bytes: [u8; 1] = [0]
    return bytes
}
```

#### Results that hold an owner

**Draft.** A result *holds an owner* when its type is a `Vec`, a `String` or an `Allocator`, or a struct, an enum, an array, an `Option` or a `Result` that holds one of these. A `File` is not one. Such a result may have a `from` clause, which says where its allocator comes from. It names `static`, `self` in a method that is not a `static fn`, or a parameter, a `take` parameter included, whose type is or holds an `Allocator`, an owner or a type parameter. Anything else is rejected (NX0206). Where there are two or more parameters of type `Allocator` and no `from` clause, the signature is rejected (NX0206). With one such parameter it is implied.

The clause is checked in the signature only. It changes nothing for a caller: it makes no loan and conformance does not compare it. A result that also holds a view follows the view rules above. The rules that would make a caller act on the clause belong to scoped allocators, which are not built.

```nex
fn pass_on(take bytes: Vec<u8>) -> Vec<u8> from bytes {
    return bytes
}

fn second_of(first: Allocator, second: Allocator) -> Allocator from second {
    return second
}
```

```text
fn pick(first: Allocator, second: Allocator) -> Allocator {   // rejected (NX0206): say which with from
    return first
}
```

#### Error types hold no views

**Prototype.** Rule 5. The type `E` in `throws(E)`, and every type inside it, holds no view, so an origin never has to name a view on the error side. The same holds for the `E` of every explicit `Result<T, E>`, wherever the type is written: in a signature, a local annotation, a field, a payload or an element. `E` and the payloads inside `E` hold no view, recursively. A struct or enum with a view in it is already rejected at its field or payload (see [views stored in structs](#views-stored-in-structs)). A violation is rejected (NX0208), reported at the type: at the line that holds `throws` for a `throws` clause, and at the line that writes the `Result` type in any other place. So the origin rules track only the success side of a `Result`, and the `.err` arm never holds a view.

```text
fn rest_of(input: View<u8>) -> usize throws(str) {       // rejected (NX0208): an error type cannot hold a view
    return input.len
}

fn leak() -> Result<u8, View<u8>> {                      // rejected (NX0208): the E of a Result holds no view
    return .ok(0)
}

fn annotated() {
    let r: Result<u8, View<u8>> = .ok(0)                 // rejected (NX0208): the same rule for a local annotation
}

struct Holder {
    r: Result<u8, View<u8>>,                             // rejected (NX0208): and for a field
}
```

#### Every return must match the origin

**Prototype.** Rule 6. Every `return` of a view, including early returns, must return a view whose origin is the declared or inferred origin, or static data. The view may come through a call, as in `return whole(scratch)`. A view of another `read` or `edit` parameter or receiver, a struct or a type parameter that no `from` names included, is an origin mismatch (NX0205). A view of a local, of a `take` parameter or of a temporary is NX0202. Both are reported at that `return`. A returned binding may hold views of several origins, because it was assigned on different paths. If any of its origins is a local or a temporary, the `return` is NX0202. Otherwise, if any origin is not the declared or inferred origin, it is NX0205. Static data adds no origin. A view that the function stored through a `ViewMut` parameter belongs to that parameter from then on, so it may be returned where that parameter is the origin.

```text
fn select_field(input: View<u8>, edit scratch: Vec<u8>)
    -> View<u8> from input throws(DecodeError) {
    return scratch[..1]              // rejected (NX0205): scratch is not the declared origin
}

fn local_in_origin_fn(input: View<u8>) -> View<u8> {
    let local: [u8; 1] = [0]
    return local[..]                 // rejected (NX0202): a view of a local, not of input
}

fn pick_local(input: View<u8>, flag: bool) -> View<u8> {
    let local: [u8; 1] = [0]
    var v = input
    if flag {
        v = local[..]
    }
    return v                         // rejected (NX0202): v may borrow local, and a local origin gives NX0202
}

fn pick_scratch(input: View<u8>, edit scratch: Vec<u8>, flag: bool)
    -> View<u8> from input {
    var v = input
    if flag {
        v = scratch[..1]
    }
    return v                         // rejected (NX0205): v may borrow scratch, which is not the declared origin
}
```

#### No eligible parameter

**Prototype.** Rule 7. Rule 4 is checked first, so this rule is for a result that is not a `ViewMut`. A function with such a view-bearing result, no `from` and no parameter that visibly holds data has a valid signature with no origin, and rule 7 never reports a diagnostic of its own at the `->` line. Each `return` of a view that is not [static data](#static-data) is rejected at that `return`: NX0202 for a view of a local, a `take` parameter or a temporary, and NX0205 for a view of a `read` or `edit` parameter that `from` could name, such as a struct or a `T`. Such a function may return static data on every path.

```nex
fn name(e: DecodeError) -> str {
    return match e {
        .missing_length => "missing length",
        .truncated      => "truncated",
    }
}
```

```text
fn make(n: u8) -> View<u8> {
    let bytes: [u8; 1] = [n]
    return bytes[..]                 // rejected (NX0202): a local array, not static data
}
```

#### From static

**Prototype.** `from static` says that the result is [static data](#static-data) ([ADR 0038](decisions/0038-static-origin-and-receiver-borrows.md)). It may be written whatever parameters the function has, none included, and such a signature never needs a parameter named (NX0206 of rule 2). Every `return` of a view returns static data: a view of a local, a `take` parameter or a temporary is NX0202, and a view of a `read` or `edit` parameter or of the receiver is NX0205. The result of a call borrows nothing. A call that can store a view in an argument, a `ViewMut` of views, still holds what it may have stored. It is part of the public signature and of the module interface, and `--emit=interface` prints it where it is written. On a result that holds no view, and on a `ViewMut` result, which needs an `edit` origin, it is NX0206.

```nex
fn kind(bytes: View<u8>) -> str from static {
    return "binary"                  // accepted: the caller's bytes are not borrowed
}
```

```text
fn first(input: View<u8>) -> View<u8> from static {
    return input                     // rejected (NX0205): a view of a parameter is not static data
}
```

### Static data

**Draft.** *Static data* is a string literal, an array literal whose elements are all literals, including `[]`, or the storage of a named constant, an array inside another constant included ([ADR 0022](decisions/0022-view-cuts.md)). So `return k[1..]` with `const k: [u8; 2] = [1, 2]` is accepted. `let a = k` copies the constant into a local, so returning a view of `a` is NX0202, and a constant is never a mutable place (NX0207). A constant that passes through a `match` or `catch` value into a local is treated the same way, so `(make() catch k)[..]` cannot be returned. Static data exists for the whole run. A view of it has no owner, never conflicts with anything and can be returned from any function on any path, including from a function that also has an eligible origin, because static data outlives every origin. A call whose result origin is static data gives a static view. An array literal is static data only where it is converted to a `View<T>`, as an argument for a `read` `View<T>` parameter, in a `return` or in the initializer of a `let` or `var` whose type is a `View<T>` (see [forming a view](#forming-a-view)). A string literal is a `str`, which is a view of static data already, and an array literal is converted only to a `View<T>`. A `ViewMut<T>` formed from a literal is not formed from a mutable place, and is rejected (NX0207), as one formed from a `View<T>` or `str` is (see [forming a ViewMut](#forming-a-viewmut)). Bound to an array type, as in `let local: [u8; 3] = [1, 2, 3]`, it initializes a local array. An array literal with a non-literal element is a temporary owner, and a view of it may not be bound or returned (NX0202, see [temporary owners](#temporary-owners)). [ADR 0006](decisions/0006-origin-clause.md) defines static data the same way. The constant array literals are included because the `payload([0])` tests in `Nex.md` need them.

```nex
fn first_or_empty(input: View<u8>) -> View<u8> {
    if input.len == 0 {
        return []                    // accepted: static data may be returned on any path
    }
    return input[..1]
}
```

```text
fn temp(n: u8) -> View<u8> {
    return [n]                       // rejected (NX0202): an array literal with a non-literal element is a temporary
}
```

### Views through results, options and match

**Prototype.** The origin passes through wrapping. A raw `Result<View<u8>, E>` or `Option<View<u8>>` holds a view, so the value is live as long as it or anything derived from it is used. `r?` yields the view with the same origin. In `match`, the payload bound by `.ok(data)` or `.some(data)` is a copy of the view with the same origin, and the `.err` arm holds no view, because the `E` of a `Result` never holds one (see [error types hold no views](#error-types-hold-no-views)). In `x catch fallback`, the value is the view from `x` or the view of the fallback, so it borrows the origins of both `x` and the fallback (see [catch with a fallback value](#catch-with-a-fallback-value)). Static data adds no origin. A binding that is assigned views of different owners on different paths borrows all of them until its last use. Returning it follows [every return must match the origin](#every-return-must-match-the-origin): NX0202 if any of its origins is a local or a temporary, otherwise NX0205 if any of them is not the declared origin.

```nex
fn size_or_zero(edit packet: Vec<u8>) -> usize {
    let r = payload(packet)          // r holds a view of packet
    let n = match r {
        .ok(data) => data.len,
        .err(_)   => 0,
    }
    packet.clear()                   // accepted: r and data are not used again
    return n
}
```

```text
fn size_or_zero(edit packet: Vec<u8>) -> usize {
    let r = payload(packet)
    packet.clear()                   // rejected (NX0201): r is matched below and holds a view of packet
    return match r {
        .ok(data) => data.len,
        .err(_)   => 0,
    }
}
```

### Views stored in structs

**Draft.** No struct holds a view ([ADR 0022](decisions/0022-view-cuts.md)). A type *contains a view* when it is a view type (`View<T>`, `ViewMut<T>` or `str`), or an `Option`, a `Result` or a fixed array whose type argument or element type contains a view. A field whose type contains a view is rejected (NX0208), reported at the field, whether the struct is `pub` or not and whether it is used or not. A `str` field is rejected even if it would only hold literals. A field of type `[View<u8>; 2]`, `Vec<View<u8>>` or `Result<u8, View<u8>>` is NX0208 too, reported at the type, and `Box<View<u8>>` is NX0602 (see [generics over views](#generics-over-views)). Pass the view as a parameter, or store the owner. `Option<View<T>>` and `Result<View<T>, E>` stay legal as bindings and results. Returnable view structs need their own design.

An enum payload, an array element and a `Vec` element hold no view either (NX0208). **Accepted (ADR 0019).** A view of views, such as `View<str>`, `View<View<u8>>` or `ViewMut<str>`, is accepted as a parameter, a result or a binding, judged as any other view. A `const` of an array type whose elements hold views is rejected.

```text
struct Parts {
    head: View<u8>,                               // rejected (NX0208): a struct cannot hold a view
}

struct Window {
    first: Option<View<u8>>,                      // rejected (NX0208): wrapped or not
}

enum Cut {
    whole(View<u8>),                              // rejected (NX0208): an enum payload cannot hold a view
}

fn elements(input: View<u8>) {
    let list: [View<u8>; 1] = [input]             // rejected (NX0208): a view cannot be an array element
}
```

### Edit parameters that hold views

**Draft.** These rules cover a parameter or receiver that is a view, or an `Option` or `Result` of one, in a function, a method, an `impl` or an interface signature. Each broken parameter is reported once (NX0208), at its name.

- `take` is rejected: a view is not owned.
- A `ViewMut<T>` without `edit` is rejected.
- `edit` is rejected on a `View<T>`, a `str`, or an `Option` or `Result` of a view. An assignment through such a parameter, such as `slot = other[1..]`, would change which storage the caller's view reads, behind the caller's back.

So an `Option` or `Result` of a `ViewMut` cannot be a parameter in any mode. `edit dst: ViewMut<T>` stays legal. The callee may write elements through it, and the parameter itself cannot be assigned (see [access modes and call sites](#access-modes-and-call-sites)). The only view that an `impl` can have as its target is `str` (NX0606). `v: View<ViewMut<u8>>`, a `ViewMut` result and `take` of an owner or of a bare `T` are unaffected. Pass a view for a `read` parameter, return a new view, or use a `ViewMut`.

```nex
fn zero_first(edit dst: ViewMut<u8>) {
    dst[0] = 0                       // accepted: an element write through a ViewMut
}
```

```text
fn set(edit slot: View<u8>, source: View<u8>) {          // rejected (NX0208): an edit parameter cannot hold a view
    slot = source[1..]
}

fn keep(take v: View<u8>) { }                            // rejected (NX0208): a view is not owned
fn relay(w: ViewMut<u8>) { }                             // rejected (NX0208): write edit w, or take a View
fn maybe(o: Option<ViewMut<u8>>) { }                     // rejected (NX0208): a wrapped ViewMut cannot be passed
```

## Errors, results and discarded values

**Core.** This section completes [typed errors](#typed-errors). A fallible function returns an ordinary result. These rules say which uses of that result are accepted. The examples use `DecodeError` and `payload` from the typed errors section.

### The propagation operator

**Core.** `expr?` applies to one call or one value of type `Result<T, E>`. On `.ok` it yields the success payload, which is `void` for `Result<void, E>`. On `.err` it cleans up the bindings that are live in the function (see [cleanup order](#cleanup-order)) and returns the error from the enclosing function. These uses are rejected (NX0502), each reported at the line of the `?`.

- **Draft.** The operand is not a `Result`. An `Option`, a scalar and a view are rejected, because `?` is reserved for propagation.
- The enclosing function does not return a `Result`. It needs `throws(E)` or an explicit `-> Result<T, E>`. A `test` block is the one other place `?` is accepted, with any error type, and a propagated error fails that test.
- The error type of the operand is neither identical to the error type of the enclosing function nor held by one of its [`from` cases](#error-conversion-through-from-cases). Add a `from` case, or convert with `catch` and `throw`.

**Draft.** A bare binding operand is moved by `?` (see [implicit transfer sites](#implicit-transfer-sites)). For a `Result` binding that is not `Copy`, `r?` moves the whole `Result`: on `.ok` the payload moves to the result, on `.err` the error leaves with the function, and nothing of `r` is cleaned up at its old place.

```nex
fn size_of(input: View<u8>) -> usize throws(DecodeError) {
    let data = payload(input)?
    return data.len
}
```

```text
fn plain(input: View<u8>) -> usize {
    let data = payload(input)?          // rejected (NX0502): plain is not fallible
    return data.len
}

fn other(input: View<u8>) -> usize throws(IoError) {
    let data = payload(input)?          // rejected (NX0502): DecodeError is not IoError
    return data.len
}

fn count(input: View<u8>) -> usize throws(DecodeError) {
    let n = input.len?                  // rejected (NX0502): usize is not a Result
    return n
}
```

#### Error conversion through from cases

**Core.** An enum case may be marked `from`, as in `io(from IoError)` ([ADR 0044](decisions/0044-error-conversion-from-cases.md)). It holds exactly one payload. Two `from` cases of one enum cannot hold the same type, including through an alias, and a `from` payload cannot mention a type parameter (both NX0505). An unmarked case may hold the same type as a `from` case.

For `expr?` with operand error `F` in a function with error type `E`:

1. If `F` is `E`, the error is propagated unchanged.
2. Otherwise, if `E` is an enum with a `from` case that holds exactly `F`, the error is wrapped in that case. No user code runs and nothing is allocated.
3. Otherwise the `?` is rejected (NX0502).

The conversion is one step, never a chain through two enums. Only `?` converts: `throw`, `return` and `catch` do not. A `test` block takes any error unchanged. In a generic body an error of type parameter `E` matches only `E`. If the operand's own arguments do not fix `F`, then `F` is `E`. `from` is part of the enum's public contract, and `--emit=interface` prints it.

```nex
enum ParseError { short }

enum LoadError {
    parse(from ParseError),
    over_limit(u32),
}

fn parse() throws(ParseError) {
    throw .short
}

fn load() throws(LoadError) {
    parse()?                            // throws .parse(.short)
}
```

### throw and return forms

**Core.** `throw expr` is accepted only in a function declared with `throws(E)`. A function with an explicit `Result` return type, a function with no `throws` and a `test` block reject it. The operand has type `E`. It is usually a contextual case such as `.truncated` or `.bad(5)`, which must name a case of `E` and match its payload. A case of another enum, an unknown case and a wrong payload are rejected (NX0503), reported at the `throw`. A `throw` cleans up the live bindings and returns `.err`.

The forms of `return`, by function kind:

| Function | `return value` | Bare `return`, or reaching the closing `}` |
|---|---|---|
| `-> T throws(E)`, `T` not `void` | A `T`, wrapped as `.ok(value)` | Rejected on any path that has no value |
| `throws(E)` with no result type | Rejected | Allowed, gives `.ok()` |
| `-> T` with no `throws`, `T` not `void` | A `T` | Rejected on any path that has no value |
| No result type and no `throws` | Rejected | Allowed |
| `-> Result<T, E>` written explicitly | A `Result<T, E>` value, written with `.ok(v)` and `.err(e)` or forwarded | Rejected, unless `T` is `void` and the code returns `.ok()` explicitly |

**Draft.** In a `throws` function, returning a `Result` value is a type mismatch, because it would wrap the result twice. Write `return payload(x)?` to forward the success payload. A wrong return form or value type is rejected (NX0504). A bare `return` that needs a value, and a wrong value type, are reported at the `return`. A path that reaches the closing `}` with no value is reported at that `}`.

```nex
fn first_byte(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[0]
}
```

```text
enum OtherError { broken }
enum ParseError { bad(u8), eof }

fn first_byte(input: View<u8>) -> u8 {
    throw .missing_length               // rejected (NX0503): first_byte does not declare throws
}

fn missing(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len == 0 {
        throw .no_such_case             // rejected (NX0503): DecodeError has no such case
    }
    return input[0]
}

fn other_case(input: View<u8>) -> u8 throws(DecodeError) {
    throw OtherError.broken             // rejected (NX0503): a case of another enum
}

fn wrong_payload(input: View<u8>) -> u8 throws(ParseError) {
    throw .bad(true)                    // rejected (NX0503): the payload of bad is a u8
}

fn wrap(input: View<u8>) -> View<u8> throws(DecodeError) {
    return payload(input)               // rejected (NX0504): a raw Result returned from a throws function wraps twice
}

fn missing_value(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len == 0 {
        return                          // rejected (NX0504): a bare return needs a value here
    }
    return input[0]
}

fn falls_off(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len > 0 {
        return input[0]
    }
}                                       // rejected (NX0504): a path reaches this } with no value
```

**Decided, not implemented (ADR 0021).** The explicit `-> Result<T, E>` row of the table above goes away, and `?` no longer accepts a function that declares one. A `Result` value in a binding or field is used as before.

### Discarded results

**Core.** A value of type `Result<T, E>` must be handled (NX0501). A bare call whose result is a `Result` is rejected, reported at the statement. So is a `let` or `var` binding of type `Result` that reaches the end of its scope with no handling, reported at the binding. A parameter and a `var` that is assigned over are reported elsewhere, as below. An unused binding does not handle a result. A result is handled when it is propagated with `?`, matched with `match`, given a fallback with `catch`, discarded with `_ =`, returned, or passed as an argument. Write `_ = save()` to ignore a result on purpose. It evaluates once and drops the result, including an owned payload. With a bare non-`Copy` binding, as in `_ = r`, it moves the binding (see [implicit transfer sites](#implicit-transfer-sites)). `_ = save()?` propagates a failure and ignores only the success value. `_ = expr` is also accepted when `expr` is not a `Result`. A call whose value is not a `Result` may stand alone, and its value is a temporary owner that is cleaned up at the end of the statement (see [temporary owners](#temporary-owners)). The `@must_use` attribute is Prototype, and no corpus program uses it.

**Draft.** A `Result` payload that an arm owns, under `match take` or a `match` on a temporary, must be handled as a `let` must. A payload that is lent, and `_`, report nothing.

**Draft.** A result must be handled on every path that leaves the scope of its binding normally or by `return`. A path that leaves by `?` or `throw` is not counted. The rule covers `let` and `var` bindings and `take` parameters of type `Result`. Storing a result in a field, element or payload handles it too. Moving a result to another binding, directly, through parentheses or as the value of a `match` arm, hands the duty to that binding. Naming a result as a call argument handles it, even if a later argument of the same call leaves the function. An expression statement of type `Result` is rejected, a `match` included. An unhandled result is reported at its `let` or `var`, and one in a parameter at the `return` or closing `}` that drops it. A `var` that is assigned over while its result is unhandled is reported at the assignment. A member access on a `Result`, as in `file.close().len`, is rejected (NX0501) at the member, and is that result's one diagnostic.

```nex
fn finish(take file: File) {
    _ = file.close()                    // accepted: the result is discarded on purpose
}

fn close_it(take file: File) throws(IoError) {
    file.close()?                       // accepted: propagated
}
```

```text
fn close_it(take file: File) throws(IoError) {
    file.close()                        // rejected (NX0501): a Result is discarded without _ =
}

fn keep(take file: File) {
    let r = file.close()                // rejected (NX0501): r is never handled
}
```

### Handling a result with match

**Core.** A `match` on a `Result` is handling. It must name `.ok` and `.err`, or use `_` for the other case, as for any enum (see [exhaustive match](#exhaustive-match)). For `Result<void, E>` the success pattern is `.ok()`. A payload that is not `Copy` is lent or given to the arm as [match binding modes](#match-binding-modes) says. All arms have one type. A block arm has type `void` (see [exhaustive match](#exhaustive-match)).

```nex
fn describe(input: View<u8>) -> usize {
    let r = payload(input)
    return match r {
        .ok(data) => data.len,
        .err(_)   => 0,
    }
}
```

```text
fn describe(input: View<u8>) -> usize {
    let r = payload(input)
    return match r {                    // rejected (NX0402): .err is not covered
        .ok(data) => data.len,
    }
}
```

### catch with a fallback value

**Draft.** The common form is `expr catch fallback_expression`. It evaluates `expr`. On `.ok(v)` the result is `v`. On `.err(_)` it evaluates the fallback, and only then, and the result is the fallback. The error value is dropped. The fallback must have the success type of `expr`, and a mismatch is rejected (NX0401) at the fallback. The form handles the result in any function, fallible or not. The corpus uses `catch` only with a success type that is not `void`.

The value of `x catch fallback` borrows the origins of both `x` and the fallback, because either can be the result. Static data adds no origin. A fallback that is a view of a local makes the result a view of that local, so returning it is NX0202. A fallback that is a view of an owner keeps that owner borrowed while the result is live, so an `edit` or `take` use of the owner in that span is NX0201, and a use of an owner that was already moved is NX0203, as for any view.

**Draft.** In the block forms `catch { ... }` and `catch |err| { ... }`, `err` names the error. A block has no value, so it is accepted when it cannot complete normally, because it returns or throws on every path, or when the success type is `void`. Otherwise it is rejected (NX0401). A block that throws a mapped error converts an owned result, as in `let file = File.open(path) catch |err| { throw .open_failed }`.

```nex
fn size_or_zero(input: View<u8>) -> usize {
    let data = payload(input) catch []     // accepted: the fallback is static data
    return data.len
}
```

```text
fn size_or_zero(input: View<u8>) -> usize {
    let data = payload(input) catch 0      // rejected (NX0401): the fallback must be a View<u8>
    return data.len
}

fn pick(input: View<u8>) -> View<u8> {
    let local: [u8; 1] = [0]
    return payload(input) catch local[..]  // rejected (NX0202): the fallback is a view of local
}

fn keep(input: View<u8>, take packet: Vec<u8>) -> usize {
    let v = payload(input) catch packet[..]
    consume(take packet)                   // rejected (NX0201): v may be a view of packet, and v is used below
    return v.len
}
```

**Decided, not implemented (ADR 0021).** `catch` next to an operator needs parentheses.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let total = base + load() catch 0       // rejected
let total = base + (load() catch 0)     // accepted
```

## Types and matching rules the corpus relies on

**Core** unless a rule is labeled otherwise. These rules decide the type errors, match errors and visibility errors the corpus uses. Where a rule says *reported at*, it names the line the corpus records.

### Unresolved names

**Core.** Every name must resolve to a declaration before it is used: a variable, a parameter, a function, a type, an enum case, a field, a module member, an import and an attribute. A name that does not resolve is rejected (NX0301), reported at the line of its first mention. **Draft.** A member of a built-in type that the [appendix](#appendix-stub-declarations-the-corpus-assumes) does not describe, `u32.max` included, does not resolve until a library slice defines it. A checker reports a name that is missing from one place once in each module: the bare-name lookup is one place, and so is each module or type whose member is missing. A `static fn` called through a value, as in `file.open(path)`, is the same error. See [name lookup](#name-lookup) and [names usable without an import](#names-usable-without-an-import).

```text
fn size(input: View<u8>) -> usize {
    return input.len + extra            // rejected (NX0301): extra is not declared
}

fn open_again(file: File) throws(IoError) {
    let other = file.open("x.bin")?     // rejected (NX0301): open is a static fn and takes no receiver
    other.close()?
}
```

### Nominal type identity

**Core.** Each `struct` and `enum` declaration creates a distinct type, identified by its package, module path and name. Equal field layouts do not make two types interchangeable. A type alias denotes the same type as its target. Types with the same name in two modules are different types. Using one nominal type where another is expected is rejected (NX0401) at the argument, initializer or assignment.

```nex
struct UserId { value: u64 }
struct OrderId { value: u64 }
type Ids = UserId

fn find(id: UserId) -> u64 {
    return id.value
}

fn lookup() -> u64 {
    let alias: Ids = UserId { value: 1 }
    return find(alias)                  // accepted: Ids is UserId
}
```

```text
fn lookup() -> u64 {
    let order = OrderId { value: 7 }
    return find(order)                  // rejected (NX0401): OrderId is not UserId
}
```

### Struct literals

**Core.** A struct literal names every field that has no default, names no field twice and names no unknown field. A field of another module's struct that is not `pub` is inaccessible (see [private items across modules](#private-items-across-modules)). A missing, duplicate or unknown field is rejected (NX0407), and an inaccessible field is rejected (NX0302). Each is reported at the field when it is named and at the literal when a field is missing.

```nex
struct Config {
    port: u16,
    retries: u8 = 3,
}

fn config() -> Config {
    return Config { port: 8080 }        // accepted: retries has a default
}
```

```text
fn missing_field() -> Config {
    return Config { retries: 1 }        // rejected (NX0407): port is missing
}

fn duplicate_field() -> Config {
    return Config { port: 1, port: 2 }  // rejected (NX0407): port is named twice
}

fn unknown_field() -> Config {
    return Config { port: 1, speed: 3 } // rejected (NX0407): Config has no field speed
}
```

```nex
// src/config.nex
pub struct Config {
    pub port: u16,
    secret: u8 = 0,
}
```

```text
// src/main.nex
import config.{Config}

fn main() {
    let c = Config { port: 1, secret: 2 }   // rejected (NX0302): secret is private to config
}
```

**Decided, not implemented (ADR 0021).** A field default is a constant expression and cannot call a function, so building a struct does no hidden work.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
struct Config { id: u64 = next_id() }   // rejected
```

### Generic types

**Prototype.** A struct or enum with type parameters has one type for each list of type arguments, so `Box<u8>` and `Box<u16>` are different types. Everything that a declaration says in terms of its parameters is read with the arguments in place.

- **Fields, payloads and patterns.** A field of `Box<u8>` has the declared type with `T` replaced by `u8`. So have the payloads of a case of `Pick<u8>`, in expressions, calls, `throw` and patterns, and `match` exhaustiveness looks into them. A case that holds another type is rejected (NX0401), and a thrown case of a generic error type is checked against it (NX0503).
- **Methods.** A method of a generic struct takes the receiver's arguments for the struct's parameters, and infers its own as a generic function does. A static method called through an alias takes them from the alias (`type Bytes = Box<u8>`, `Bytes.of(true)` is NX0401).
- **Inference.** A struct literal, a case and a static call of a generic type infer the type's arguments as a generic call does, from the expected type or from the values, together with the method's own. `Box { v: 1 }` where `Box<u8>` is expected is a `Box<u8>`. The fields of a literal are inferred in the order written, not the order declared.
- **A parameter that nothing fixes** is rejected (NX0405), once for each use, at the call, the literal or the case: `Vec.new()` or `Vec.new_in(mem)` with neither an expected type nor an alias that gives the element, `Pick.none` with no expected type, `Box { v: [] }`, and `first([])`. This holds even where the signature never mentions the parameter, as in a `static fn count() -> usize` of `Box<T>` called as `Box.count()`. The rest of the use is checked with that argument taken as an error, so nothing more is said of it. In this version the arguments are taken in the order written, so a later argument does not always fix what an earlier one leaves open: `boxes(Box { v: .some(x) }, Box { v: none_of() })` is rejected (NX0405), and the reverse order is accepted. This is a [known gap](decisions/0014-generics.md#consequences).
- **No `impl` for a type with arguments** ([ADR 0022](decisions/0022-view-cuts.md)). An `impl` whose target has type arguments, such as `Box<u8>`, `View<u8>` or `Option<u8>`, or is an array such as `[u8; 3]`, is rejected (NX0606, reported at the target), also through an alias. `impl I for File`, `str`, `String` and a plain struct or enum stay. A generic type declares an interface for all its instances with `struct Box<T>: I`. A rejected `impl` still counts when a constraint is checked, so one mistake is reported once.
- **Lengths.** An array length or a `comptime assert` that reads a field of a generic struct is evaluated with the arguments in place, and a wrong length is NX0701 to NX0703 as anywhere else.

```nex
struct Box<T> {
    v: T,
}

enum Pick<T> {
    none,
    one(T),
}

fn first(b: Box<u8>) -> u8 {
    return b.v                              // accepted: the field of Box<u8> is u8
}
```

```text
fn wide(b: Box<u8>) -> u16 {
    return b.v                              // rejected (NX0504): the field of Box<u8> is u8, not u16
}

fn none() {
    let p = Pick.none                       // rejected (NX0405): nothing fixes T
}

impl Make for Box<u8> { }                   // rejected (NX0606): the target has a type argument
```

### Exhaustive match

**Core.** The scrutinee of a `match` is an enum, including `Option` and `Result`. **Draft.** A scrutinee of any other type is rejected (NX0401). **Core.** Every case of the enum must be covered. A case is covered by an arm that names it with payload patterns that cover its payload. A name or `_` in a payload position covers any payload, and a nested case pattern covers only that case, so over `Option<Result<u8, DecodeError>>` the arms `.some(.ok(x))` and `.none` leave `.some(.err(_))` uncovered. A bare name or `_` as a whole pattern covers every case not named before it. An uncovered case is rejected (NX0402) and reported at the line of the `match` keyword. **Draft.** A duplicate or unreachable arm is accepted in the first version, and the corpus has none. An arm that no value can reach, because the arms before it cover all that its pattern does, is on no path. It does not count for whether a path reaches the closing `}` (NX0504, or a `catch` block that must return or throw) or for whether a result is handled (NX0501): what it does with a binding declared outside the `match` is not looked at. It is still checked for its types, and for the results that its own bindings hold. When the search for unreached arms passes the work limit of the compiler, every arm counts, so a very large `match` with such an arm can be rejected for a path that no value takes (NX0504).

All arms have one type, which is the type of the `match`. A block arm has type `void`. **Core.** An arm whose block cannot complete normally, because every path returns or throws, adds no type to the `match` and is accepted beside arms that give a value ([ADR 0039](decisions/0039-enum-methods-and-leaving-arms.md)). The same holds for a `catch` block. If every arm leaves, the `match` has type `void`. A block arm that may complete still counts, so a `match` with one is a statement and its other arms must have type `void`.

```nex
enum Step { value(u8), stop }

fn take_step(s: Step) -> u8 {
    let n = match s {
        .value(v) => v,
        .stop     => { return 9 },
    }
    return n
}
```

The NX0402 message names one pattern that no arm covers, such as `.some(.err(_))`.

```nex
enum Lookup {
    found(UserId),
    missing,
    unavailable,
}

fn display_code(take result: Lookup) -> u8 {
    return match result {
        .found(_)    => 0,
        .missing     => 1,
        .unavailable => 2,
    }
}
```

```text
fn display_code(take result: Lookup) -> u8 {
    return match result {               // rejected (NX0402): .unavailable is not covered
        .found(_) => 0,
        .missing  => 1,
    }
}
```

**Decided, not implemented (ADR 0021).** Only `_` catches everything. A bare name as a whole arm is an error, an arm that can never run is an error, and a binding inside a case may not be spelled like a case of that payload's enum.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
match method {
    .get  => 1,
    other => 2,                       // rejected: a bare name is not a catch-all. Write _
}
```

#### Arms must name cases of the scrutinee type

**Core.** A case pattern must name a case of the enum that the `match` examines, with one payload pattern for each payload value. A case that does not exist is rejected (NX0301). A case of another enum, or a wrong number of payload patterns, is rejected (NX0401). Both are reported at the arm.

```text
fn unknown_arm(take result: Lookup) -> u8 {
    return match result {
        .found(_)  => 0,
        .vanished  => 1,                // rejected (NX0301): Lookup has no case vanished
        _          => 2,
    }
}

fn wrong_enum(r: Result<View<u8>, DecodeError>) -> u8 {
    return match r {
        .ok(_)         => 0,
        Lookup.missing => 1,            // rejected (NX0401): Lookup.missing is a case of another enum
        .err(_)        => 2,
    }
}

fn wrong_count(take result: Lookup) -> u8 {
    return match result {
        .found(_, _) => 0,              // rejected (NX0401): found has one payload
        _            => 1,
    }
}
```

### Match binding modes

**Draft.** The word after `match` says what a pattern binding of a payload that is not `Copy` is ([ADR 0056](decisions/0056-match-payload-modes.md)). A `Copy` payload is copied in every form. A scrutinee that is not a place, such as a call, is a temporary.

| Form | A payload that is not `Copy` |
|---|---|
| `match x`, `x` a place | Lent for reading, like a `read` parameter |
| `match edit x` | Lent for change, like an `edit` parameter |
| `match take x` | Owned by the arm, like a `let`. `x` is moved, in every arm and afterwards |
| `match` on a temporary, `match take` on a temporary too | Owned by the arm |

- `match edit` needs a mutable place (NX0207). Assigning to a binding of a `Copy` payload, or to a binding whose payload holds a view, is NX0207. A store through another binding cleans up the old value first.
- `match take` on a `read` or `edit` parameter, a lent binding or an element is NX0211. `match take x.f` is a [field move](#partial-moves). On a `Copy` value it copies.
- Moving out of a lent binding is NX0211. A bare name as a whole arm of `match edit` or `match take` is rejected (NX0409).
- A lent binding keeps `x` lent up to its last use, or that of a view made from it, and not to the end of the arm. In that time a change, move or `replace` of `x` is NX0201, and under `match edit` a read of `x` is NX0209. Bindings of one pattern name separate parts and do not conflict with each other. A nested pattern has the mode of the `match`.
- A payload that an owning arm leaves unbound is cleaned up on entry to the arm.

```nex
fn reset(edit slot: Option<Vec<u8>>) {
    match edit slot {
        .some(buffer) => buffer.clear(),    // changes the payload in slot
        .none => {},
    }
}

fn keep(take buffer: Vec<u8>) { }

fn drain(take slot: Option<Vec<u8>>) {
    match take slot {
        .some(buffer) => keep(take buffer), // slot is consumed
        .none => {},
    }
}
```

### Integer types and conversions

**Core.** There is no implicit conversion between integer types. The operands of `+ - * / %` and of a comparison have one type, and a value of one integer type is not accepted where another is expected, in a call, a binding, an assignment or an index. An integer literal has no type of its own. It takes the type its context needs and must fit it. **Draft.** A `const` with an unannotated literal initializer takes the type of each use, which is how `const block_size = 4_096` can initialize a `usize` field. An integer literal where a float is expected, or a float literal where an integer is expected, is rejected (NX0401).

`T(x)` converts `x` explicitly. **Draft.** The first version accepts only conversions that preserve every value on every target, listed here, and the identity `T(x)` with `x: T`.

| Target | Accepts as source |
|---|---|
| `u16` | `u8` |
| `u32` | `u8`, `u16` |
| `u64`, `usize` | `u8`, `u16`, `u32` |
| `i16` | `i8`, `u8` |
| `i32` | `i8`, `i16`, `u8`, `u16` |
| `i64` | `i8`, `i16`, `i32`, `u8`, `u16`, `u32` |
| `isize` | `i8`, `i16`, `i32`, `u8`, `u16` |

Ordinary `+`, `-`, `*` and unary `-` trap on overflow in every build mode. `/` and `%` trap on a zero divisor. The minimum of a signed type divided by `-1` traps with `/`, and `%` of the same two values is `0`. See [traps](#traps-and-runtime-failure).

```nex
fn widen(input: View<u8>) -> usize {
    let count = usize(input[0])
    return count + input.len
}
```

**Decided, not implemented (ADR 0021).** `T(x)` stays lossless. `T.checked(x)` returns `Option<T>`, `T.truncating(x)` keeps the low bits and `F.nearest(x)` rounds an integer to the float type `F`. Integers gain `checked_`, `wrapping_` and `saturating_` methods; there is no `overflowing_`. Floats convert to integers by name: `T.checked(f)` gives `.none` for a fraction, a value out of range, an infinity or NaN, and `T.saturating(f)` drops the fraction, stops at the limits and gives 0 for NaN. Rounding is written first, as in `u32.checked(f.round())`. `f32.nearest(x)` narrows an `f64`.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let high = u8.truncating(value >> 24)
let next = state.wrapping_add(increment)
```

#### Mixed integer operand types

**Core.** Two operands of one operator, or an argument and its parameter, that have different integer types are rejected (NX0401), reported at the operator or the argument.

```text
fn mixed(input: View<u8>) -> bool {
    let count: u8 = input[0]
    return count > input.len            // rejected (NX0401): u8 and usize are different types. Write usize(count)
}
```

#### Narrowing and sign-changing conversions

**Draft.** A conversion that is not in the table above, such as a narrowing, a sign-changing or an integer to float conversion, is rejected (NX0403), reported at the conversion.

```text
fn narrow(n: usize) -> u8 {
    return u8(n)                        // rejected (NX0403): usize to u8 narrows
}

fn signed(n: i32) -> u32 {
    return u32(n)                       // rejected (NX0403): i32 to u32 changes sign
}
```

#### Integer literals

**Core.** A literal that does not fit its type is rejected (NX0403), reported at the literal. **Draft.** A `let` or `var` with no annotation whose type could come only from literals and untyped constants, as in `let x = 5`, `let x = 1 + 2` or `let xs = [1, 2]`, has no context to type them, and is rejected (NX0405), reported at the initializer. A literal that is an operand next to a typed value takes that type. A literal where nothing binds it or expects a type, as in `print(1)`, `_ = 1` or `1 < 2`, is an `i64`, or a `u64` if it does not fit, and a float literal there is an `f64`. A negated literal is checked as one value: `-128` fits `i8`, `-0` fits `u8` and `-1` does not.

```nex
fn literals(n: usize) -> usize {
    let small: u8 = 255
    let next = n + 1                    // accepted: 1 takes the type of n
    return next
}
```

```text
fn too_big() -> u8 {
    let small: u8 = 256                 // rejected (NX0403): 256 does not fit u8
    return small
}

fn no_context() -> usize {
    let x = 5                           // rejected (NX0405): no annotation and no typed context for the literal
    return 0
}
```

**Decided, not implemented (ADR 0021).** A literal with nothing else to type it is an `i64`, and a float literal an `f64`, so `let x = 5` is accepted. The type never depends on the size of the value.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let x = 5                             // accepted: i64
let y = 0.5                           // accepted: f64
```

#### The width of usize

**Draft.** `usize` and `isize` are 64 bits on the first targets. Conformance expectations assume a 64-bit target, so a literal beyond 32 bits is accepted as a `usize`. On a 32-bit target the same literal would be rejected (NX0403), and no first target is 32-bit.

```nex
fn big() -> usize {
    let n: usize = 5_000_000_000        // accepted on a 64-bit target
    return n
}
```

#### Overflow and constants

**Draft.** No rule in this reference folds arithmetic. `let x: u8 = 200 + 100` is evaluated when the program runs and traps then, so the checker accepts it. A `const` initializer must be a compile-time expression, and one that is not is rejected (NX0701). Integer overflow while evaluating a `const` initializer or an array length is rejected (NX0702). Both are reported at the initializer.

**Draft.** A `const` initializer and an array length are built from literals, constants, operators, parentheses, numeric conversions, `len` of a constant array, and array, struct and case literals of such parts. Fields and elements of constant aggregates are constant too. Every operation on typed integers is range-checked, so `const x: u8 = 200 + 100 - 100` is NX0702, and so is an integer division by zero. A single literal that does not fit, as in `const x: u8 = 256`, stays NX0403, and so does a literal array length that does not fit `usize`; a computed length that does not fit is NX0702. An untyped constant is evaluated exactly and checked at each use. `/` truncates toward zero and `%` takes the sign of the dividend. `&&` and `||` short-circuit: the skipped operand is still type-checked and must be built from the forms above, but it is not evaluated. Constants that need each other in a cycle are rejected (NX0701), once, at the initializer of the first constant on the cycle in diagnostic order, or at its first array length when the cycle runs through lengths alone. A field default is checked against the field type. It has to be a constant only where constant evaluation reads that field.

```nex
fn runtime_overflow() -> u8 {
    let x: u8 = 200 + 100               // accepted: evaluated when it runs, and traps then
    return x
}
```

```text
fn read_size() -> usize {
    return 4
}

const too_big: u8 = 200 + 100           // rejected (NX0702): the const initializer overflows u8

const from_call = read_size()           // rejected (NX0701): a const initializer must be a compile-time expression
```

**Decided, not implemented (ADR 0021).** Where literals and constants alone show that an operation must overflow, divide by zero or index out of bounds, it is rejected, in `let` as in `const`. A `let` initialized by a constant expression counts as that value for this check only. `var`, parameters and function results never count. A field default must be a constant expression.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let x: u8 = 200 + 100                 // rejected
let n = 0
let q = total / n                     // rejected
```

### Float literals

**Draft.** A float literal takes `f32` or `f64` from its context. A `let` or `var` with a float literal initializer and no annotation has no context and is rejected (NX0405), reported at the initializer. The value is rounded to the nearest representable value of its type, and a loss of precision is accepted. The rounded value must be finite, so a literal that overflows to infinity is rejected (NX0403), reported at the literal.

```nex
fn scaled(x: f32) -> f32 {
    let half: f32 = 0.1                 // accepted: rounded to the nearest f32
    return x * 2.5                      // accepted: 2.5 takes f32 from x
}
```

```text
fn untyped() {
    let x = 0.5                         // rejected (NX0405): no annotation and no typed context
}

fn too_large() -> f32 {
    return 1e39                         // rejected (NX0403): this rounds to infinity in f32
}
```

**Decided, not implemented (ADR 0021).** A `let` or `var` with a float literal and no annotation is an `f64`.

### Bounds-checked indexing and get

**Core.** `v[i]` on an array, a `Vec<T>`, a `View<T>` or a `ViewMut<T>` takes a `usize` index. A `u8` index is rejected (NX0406), reported at the index. The result is the element, copied when `T` is `Copy`. A move out of an element, as in `let f = files[0]` with a non-`Copy` element, is rejected (NX0211). A dynamic index outside the length traps. `v.get(i)` never traps. It returns `Option<T>` for a `Copy` element type, `.some(element)` or `.none`. The range forms, which are Prototype, obey the same rule for their bounds: a bound is a `usize`, and `a > b` or `b > len` traps. **Draft.** A `str` cannot be indexed (NX0404). A range of a `str` is a `str`, and a bound inside a character traps.

**Draft.** A *constant index* is an integer literal or a `const` name and nothing else. Arithmetic such as `n - 1` is not folded, so it is not constant. A constant index or constant range bound applied to a fixed array `[T; n]` is checked when the program is checked: an index must be less than `n`, a range bound must not exceed `n`, and constant bounds `a` and `b` need `a <= b`. A violation is rejected (NX0406), reported at the index. Every other out-of-range index traps when the program runs, including a constant index into a `View` or a `Vec`, whose length is not known.

```nex
fn first_or_zero(input: View<u8>) -> u8 {
    return match input.get(0) {
        .some(b) => b,
        .none    => 0,
    }
}

fn arithmetic_index() -> u8 {
    let bytes: [u8; 2] = [1, 2]
    return bytes[1 + 1]                 // accepted: 1 + 1 is not folded, so this traps when it runs
}
```

```text
fn pick(input: View<u8>, index: u8) -> u8 {
    return input[index]                 // rejected (NX0406): an index must be a usize. Write usize(index)
}

fn fixed() -> u8 {
    let bytes: [u8; 2] = [1, 2]
    return bytes[5]                     // rejected (NX0406): a constant index outside the array
}

const last: usize = 2

fn named() -> u8 {
    let bytes: [u8; 2] = [1, 2]
    return bytes[last]                  // rejected (NX0406): a const name is a constant index
}

fn range() -> usize {
    let bytes: [u8; 2] = [1, 2]
    let tail = bytes[3..]               // rejected (NX0406): a constant range bound past the length
    return tail.len
}
```

**Decided, not implemented (ADR 0021).** A constant failure also covers indexing, so `bytes[1 + 1]` on a `[u8; 2]` is rejected. `let p = items[i]` borrows an element that is not `Copy`, and `let edit p = items[i]` borrows it for changes. The container cannot change while the borrow is in use. A `Copy` element is still copied by a plain `let`. Returning a borrowed element is not covered.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let edit entry = entries[i]
entry.count += 1                      // changes the element in place
```

### For ranges

**Draft.** In `for i in a..b` both bounds have the same integer type, and `i` has that type. An integer literal bound takes the type of the other bound. When both bounds are literals the type is `usize`. Bounds of two different integer types are rejected (NX0401), reported at the second bound. A bound that is not an integer is rejected (NX0401), reported at that bound. A literal bound that does not fit the type it takes is rejected as in [integer literals](#integer-literals). `for _ in a..b` follows the same rules.

```nex
fn sum(input: View<u8>) -> usize {
    var total: usize = 0
    for i in 0..input.len {             // 0 takes usize from input.len, so i is a usize
        total += usize(input[i])
    }
    for k in 0..3 {                     // both bounds are literals, so k is a usize
        total += k
    }
    return total
}
```

```text
fn narrow(input: View<u8>, n: u8) {
    for i in n..input.len {             // rejected (NX0401): u8 and usize bounds
        print(i)
    }
}
```

### Loop forms

**Decided, not implemented (ADR 0021).** `for` is the only loop, in four forms, with `break` and `continue`. There is no `while` or `loop`, no labelled `break` and no `break` with a value. The forms are not yet checked against the grammar.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
for i in 0..n { }
for x in items { }
for pending > 0 { }
for {
    if done() {
        break
    }
}
```

### Array repeat

**Decided, not implemented (ADR 0021).** `[value; count]` repeats a `Copy` value that is evaluated once. The count is known while compiling, and very large arrays are rejected. Number suffixes are not added.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let scratch: [u8; 4096] = [0; 4096]
```

### Ordered and Copy constraints

**Prototype.** A constraint is `Copy`, `Ordered` or an interface. A name of anything else in a constraint, a conformance or an `impl` position is rejected (NX0401). A type parameter satisfies exactly the constraints that it declares, so a parameter with no constraint satisfies none. A call infers `T` from the arguments, so two arguments of different types for one `T` are rejected (NX0401). Every constraint must be satisfied by the inferred type, or the use is rejected (NX0601).

| Constraint | Satisfied by |
|---|---|
| `Copy` | The types marked Yes in [copy types](#copy-types). No struct, since `@derive(Copy)` does not exist yet |
| `Ordered` | `i8` to `i64`, `u8` to `u64`, `isize` and `usize`. Not `f32` or `f64`, not `bool`, `str`, views, arrays, `Option`, `Result`, structs or enums: floating point with NaNs needs a deliberate ordering policy |
| An interface `I` | A type that declares `I`, by `: I` or by `impl I for`. See [conformance](#conformance) |

**Where it is checked.** The constraints are checked where a use binds its own type arguments: at a generic call (a call through a constraint included, against the constraints of the interface signature), a struct literal, a case and a static call of a generic type, and at a generic type written in a signature, a field, a payload or a `let` (where the argument list is written, not where an alias names it). One use gives one diagnostic: the view rule first (NX0602), else the first failing parameter and constraint (NX0601). A method called on a receiver checks only its own parameters, since the receiver's type was checked where it was written. A nested wrong type is reported at each level that is written wrong: `Box<Box<f64>>` over `struct Box<T: Ordered>` gives two reports. A type argument that is already in error gives no second report.

**Declaring them.** `Ordered` and `Copy` cannot be declared for a type: `struct Version: Ordered`, `enum E: Copy` and `impl Ordered for Version` are rejected (NX0604), at the constraint name. That holds until `Ordered` has a compare method and `@derive(Copy)` exists. `Ordered` gives `<`, `<=`, `>` and `>=`, and not `==` or `!=`. Comparing two `f32` values with `<` in non-generic code is allowed.

**Decided, not implemented (ADR 0021).** `Copy`, `Ordered` and [`Discard`](#results-through-type-parameters) cannot be redeclared: a declaration with one of these names is an error. Today a user `interface Ordered` or `interface Copy` replaces the built-in name in its module, with no diagnostic.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
interface Ordered { }                   // rejected: Ordered cannot be redeclared
struct Discard { }                      // rejected: Discard cannot be redeclared
```

```nex
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}

fn smaller(a: u32, b: u32) -> u32 {
    return min(a, b)                    // accepted: u32 is Ordered and Copy
}
```

```text
struct Version { major: u32 }

fn newest(a: Version, b: Version) -> Version {
    return min(a, b)                    // rejected (NX0601): Version is neither Ordered nor Copy
}

fn smaller_f(a: f64, b: f64) -> f64 {
    return min(a, b)                    // rejected (NX0601): f64 is not Ordered
}

struct Release: Ordered { major: u32 }  // rejected (NX0604): Ordered cannot be declared
```

#### Operations a constraint justifies

**Prototype.** A generic body is checked once, against its declared constraints, and not again for each instance. Only operations that a constraint justifies are accepted. A value of type `T` that no constraint justifies is treated as a type that the operation does not take, so the code is the one that a concrete type of that kind would give.

| On a value of type `T` | Needs |
|---|---|
| `<`, `<=`, `>`, `>=` | `T: Ordered`, and two values of one type. `==` and `!=` are not given by any constraint |
| `return` of it from a `read` or `edit` parameter, or from a part of one or of `self`, also as what a `match` arm or a `catch` fallback of the returned expression yields | `T: Copy`. A `take` parameter is returned as it is |
| `get` on the elements of an array of `T` | `T: Copy` (NX0401 otherwise) |
| A method call `x.f()` or a static call `T.f()` | A constraint interface with that signature |

An operator, condition, index, `for` bound or built-in argument that no constraint justifies is rejected (NX0404), reported at the operation. So is returning a bare `T` that is only read: take it, or declare `Copy`. A member that no constraint supplies is NX0301. Where two constraints of one parameter give a method name with different signatures, a use of that name is NX0401, and so is naming a method of a type parameter without calling it (`let f = T.make`). A `T` is never `void`, so a `catch` block whose success type is `T` must give a value. `T { v: 1 }` is NX0407. Every other move of a `T` is left to the ownership checker, which treats a `T` without `Copy` as not `Copy`.

A call through a constraint has the parameter types, modes, result and `throws` of the interface signature, so result handling and `?` apply as usual. A static call needs an implementation: `T.f()` through a constraint, or `Type.f()` on a type that has it. A call through the name of an interface, `Make.make()`, names no implementation and is rejected (NX0401).

`T.size` is not a member of anything. In a signature, `[u8; T.size]` is a length that cannot be evaluated (NX0701). In a body, `T.size` is NX0301.

```nex
interface Sized {
    fn size() -> u32
}

fn total<T: Sized>(a: T, b: T) -> u32 {
    return a.size() + b.size()          // accepted: a constraint gives size
}
```

```text
fn pick<T: Copy>(a: T, b: T) -> T {
    if a < b {                          // rejected (NX0404): T is not known to be Ordered
        return a
    }
    return b
}

fn keep<T>(a: T) -> T {
    return a                            // rejected (NX0404): a is only read, and T is not Copy
}
```

#### Generics over views

**Draft.** In the first version, a type parameter of a user-declared generic function, struct or enum cannot be instantiated with a view-bearing type: `View<T>`, `ViewMut<T>`, `str`, or an `Option` or `Result` of one. The use is rejected (NX0602), reported at the call, the literal or the written type, and this check comes before the constraint check, so a view argument is NX0602 and not NX0601. The origin of a view would have to flow through a type parameter, and the first version has no rule for that. `Option` and `Result` themselves are the built-in exception: their view content is tracked structurally, as in [views through results, options and match](#views-through-results-options-and-match).

| Written type | Outcome |
|---|---|
| `Box<View<u8>>` | NX0602 |
| `Box<Option<View<u8>>>` | NX0602 |
| `Option<View<u8>>` | Accepted |
| `Result<View<u8>, IoError>` | Accepted |

```nex
fn id<T: Copy>(x: T) -> T {
    return x
}

fn use_id(a: u32) -> u32 {
    return id(a)                        // accepted: u32 holds no view
}
```

```text
fn view_id() -> usize {
    let l: [u8; 2] = [1, 2]
    let v = id(l[..])                   // rejected (NX0602): T would be View<u8>
    return v.len
}

fn boxed(b: Box<View<u8>>) { }          // rejected (NX0602): Box is a user-declared generic struct
```

**Draft.** An `Allocator` is not a type argument of `Vec`, `View`, `ViewMut` or a user-declared generic, written or inferred, a view formed by slicing included (NX0602). Neither is an `Option` or a `Result` that holds one and is or may be `Copy`. `Option<Allocator>` and `Result<Allocator, E>` themselves are accepted, and so is an element that is not `Copy` and holds an allocator, such as `Vec<Vec<u8>>`. `Allocator` is not printable or comparable and cannot cross a C export.

### Self and ordered user types

**Decided, not implemented (ADR 0021).** An interface may name `Self`. A user type can be `Ordered`, by `@derive(Ordered)`, which compares fields in order, or by a written `compare(other)` that returns `Order`. `<`, `<=`, `>` and `>=` then work on it, also in generic code. `f32` and `f64` stay unordered.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
@derive(Ordered)
struct Version { major: u32, minor: u32 }

interface Comparable {
    fn compare(other: Self) -> Order
}
```

**Decided, not implemented (ADR 0021).** Whether a generic call type-checks does not depend on the order of its arguments, which closes the order gap above.

### Conformance

**Prototype.** A type conforms to an interface only by declaring it, with `struct S: I` or `impl I for S`. A type that has methods that match the signatures does not conform: `size_of(c)` with `T: Sized` is rejected (NX0601) for a `Chunk` that never declared `Sized`. The same rules hold for built-in and user-declared types.

For each method signature of the interface, the type needs one method of that name, from its body, from an `impl`, or built into the type, with:

- the same receiver (`read`, `edit`, `take` or `static`), where no receiver and `read` are the same,
- the same number of parameters, with the same types and modes, where an unmarked parameter and `read` are the same,
- the same result type and the same `throws`, so a method that cannot fail does not satisfy a `throws` signature,
- the same number of generic parameters, with the same constraints in order,
- the same [origin](#origin-of-a-returned-view) of a returned view, by the position of the parameter or as the receiver. A method with no origin returns static data only, so it conforms to any origin, as one that says [`from static`](#from-static) does. An interface method with no origin takes only a method with none. An interface method that says `from static` takes only a method that says it too.

Parameter names and attributes do not matter. A missing or different method is rejected (NX0603), once for each method, at the interface name of the declaration. A second declaration of one interface for one type, whichever of `: I` and `impl I for` come first, is NX0303 at the later interface name, and its methods are not checked. A conformance that is broken still counts when a constraint is checked, so one mistake is reported once. A conformance declared on a generic type, `struct Box<T>: I`, covers every instance. A method of a generic type is compared as declared, so only a method that does not mention the type's own parameters implements an interface through `struct Box<T>: I`. No `impl` has a target with type arguments or an array (NX0606), so a `Vec` or an array conforms to no user interface.

**Enums.** A local enum declares interfaces as a struct does (`enum E: A + B`), and its own methods satisfy them.

**Privacy.** The method must be visible from the module that declares the conformance: it is `pub`, built in, or declared in that module. A private method of another module is rejected (NX0302) at the interface name. So a module can conform its own private methods, which are then callable through the interface, and no other module can expose them.

**Built-in types.** The built-in table records the receiver and the parameter modes of each method, as the [described signatures](#described-signatures) give them: `close` is `take`; `clear`, `reserve`, `push_reserved`, `push`, `insert`, `remove`, `extend` and `pop` are `edit`; the value that `push_reserved`, `push` and `insert` store is a `take` parameter; `File.open`, `Allocator.heap`, `Vec.new` and `Vec.new_in` are `static`, and the rest are `read`. A `Vec` has `get`, `clone` and `extend` only where its elements are `Copy`. A field such as `len` never satisfies a method. Conformance compares these modes. The ownership checker enforces them where NX0207 applies, so `clear` on a temporary is rejected. A built-in method that returns a view, such as `bytes` of a `str`, has its receiver as the origin.

```nex
import std.fs.{File, IoError}

interface Closable {
    take fn close() throws(IoError)
}

impl Closable for File { }              // accepted: File has take fn close() throws(IoError)
```

```text
struct Log { n: u32 }

impl Closable for Log { }               // rejected (NX0603): Log has no close
```

**Decided, not implemented (ADR 0021).** A struct may declare several interfaces, as in `struct S: A + B`. `impl I for S` is only for a type that is declared elsewhere. `@derive(Key)` replaces separate `Eq` and `Hash` for map keys.

### Results through type parameters

**Prototype.** A type argument may be a `Result`, and the duty to handle it survives inside the generic. The body is checked once, for result handling, as if every value of a bare type parameter were a `Result`. What that would report is recorded as a condition on the parameter, "this `T` must not be a `Result`", and no diagnostic is raised in the body. A call, type or literal that makes such a parameter a `Result` is rejected (NX0501), reported there, with the place in the body that drops the value as a related location.

```nex
fn sink<T>(take value: T) {
    _ = value                           // handles a Result, so sink accepts one
}
```

```text
fn drops<T>(take value: T) {
}

fn example(take file: File) {
    drops(file.close())                 // rejected (NX0501): drops does not handle its T
}
```

- A generic that passes its `T` on to another generic takes on the condition, so conditions are solved over the whole call graph, recursion included.
- `_ = value`, `return`, passing the value on and storing it handle it, as for any `Result`.
- For the parameters of a struct or enum the report is made once for each module and type instance, at its first use in the source, whichever way it is used. It is per type: any method of `Box<T>` that drops its `T` makes `Box<Result<void, IoError>>` rejected, even where that method is never called.
- For the own parameter of a function or a method it is made at every use.
- A parameter that is `Copy` or declares an interface counts, because a `Result` can satisfy them (`Result<void, IoError>` is `Copy`). A parameter that is `Ordered` does not, since no `Result` is `Ordered`. Where the `Result` does not meet the constraint, the use is NX0601 only.
- A call through a constraint to a generic method cannot take a `Result` as a type argument (NX0501), because the implementation is not known. That report has no related location, and it is not made where the signature already refuses the use (NX0601 or NX0602).
- Known gaps: no `Result` can declare an interface (NX0606), yet a parameter that declares one is still counted. The message "does not handle its `T`" is also used for a parameter that is conditioned only through a constraint call.

**Decided, not implemented (ADR 0021).** A generic that throws a value away declares `T: Discard`, which means that the argument is not a `Result`. Without it, dropping a `T` is an error in the body, so a caller is checked from the signature alone. This replaces the conditions that the bullets above solve over the call graph.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
fn drops<T: Discard>(take value: T) { } // accepted: a caller cannot make T a Result

fn loses<T>(take value: T) { }          // rejected: the body drops a T that is not Discard
```

### Instances

**Prototype.** An instance is a generic function, method or type with concrete type arguments. The compiler lists the instances that a package reaches, as a set, for the later stages. The roots are all code and declarations that are not generic: functions and their signatures, methods (those of concrete `impl`s too), test blocks, fields, payloads and constants. A package needs no `main`. The set follows calls from the roots, including calls through constraints and calls inside instances. A type instance is reached when a root or a reached instance has a value or a written type of it, or when it is a field or a payload of a reached type instance. Only instances of the package's own declarations are listed, not `Option<u8>` or `Vec<u8>`.

`nex check --emit=instances` prints one line for each instance, sorted, and nothing else. It is text for people and not a stable format, and it cannot be combined with `--json`. The lines are:

```text
fn <module>.<name><arguments>
method <module>.<Type><arguments>.<name><own arguments>
type <module>.<Type><arguments>
```

```text
fn lib.min<u32>
method lib.Box<u8>.get
type lib.Box<u8>
```

Instances are told apart by their declaration and arguments, never by their text. Arguments are spelled module-qualified, except built-in types (`u8`, `Option`, `Result`, `File`, `IoError`), which belong to no module and are spelled without one, as in `fn lib.keep<Result<void, IoError>>`. A line is cut at 200 bytes as type names in messages are. Lines that would be equal are numbered ` #1`, ` #2`, in the order their instances were first reached, which is the same on every run.

**The limit.** The set need not end: a generic function may call itself with a larger type, and `struct L<T> { next: Vec<L<Option<T>>> }` holds one. `nex check` computes the set even without `--emit`. Past 10,000 instances, the call, literal or field type that asked for the next one is rejected (NX0605), a limit of this compiler. The step runs only when no other diagnostic exists, so NX0605 stays hidden until the other errors are fixed, and `--emit=instances` prints nothing for a package with an error.

Known gaps in the listing: a generic type that appears only in the signature of a method that nothing calls, on a reached instance, is not listed. A method line can pass 200 bytes because the owner's arguments and the method's own are cut separately.

### Conditions and operand types

**Core.** The condition of an `if` and the operands of `!`, `&&` and `||` have type `bool`, and there is no truthiness, so `if count {` with an integer is rejected (NX0404). **Draft.** In the first version the operators apply to built-in scalar types only. Arithmetic needs two integers or two floats of one type. The comparisons `<`, `<=`, `>` and `>=` need two integers or two floats of one type, and not `bool`, `str` or a view. `==` and `!=` need two scalars of one type: two integers, two floats or two `bool` values. `==` on a view, a `str`, a struct or an enum is rejected (NX0404). Use `match` for an enum. Unary `-` needs a signed integer or a float, and on an unsigned operand it is rejected (NX0404). An operand that the operator does not take, such as a `bool` in arithmetic or ordering or a `str`, is rejected (NX0404). Two operands that the operator takes but that differ, such as an integer and a float, or a `bool` and an integer in `==`, are two different types and are rejected (NX0401). An operator violation is reported at the operator. A condition that is not `bool`, or an operand of `!`, `&&` or `||` that is not, is reported at the first line of that expression, because `input.len` has no operator.

```nex
fn same_flag(a: bool, b: bool) -> bool {
    return a == b                       // accepted: two bool values
}
```

```text
fn empty(input: View<u8>) -> bool {
    if input.len {                      // rejected (NX0404): the condition is a usize, not a bool
        return false
    }
    return true
}

fn same_view(a: View<u8>, b: View<u8>) -> bool {
    return a == b                       // rejected (NX0404): == does not apply to views
}

fn is_missing(e: DecodeError) -> bool {
    return e == .missing_length         // rejected (NX0404): == does not apply to enums. Use match
}
```

### Private items across modules

**Draft.** One source file is one module, named by its path below `src`. In a multi-file program every file may import every other file. A declaration that is not `pub` is private to its file, and so is every ordinary import. Using a private function, type, constant, alias or interface of another module is rejected (NX0302). That covers naming it in an `import` list, which is reported at the import line, and writing `records.helper()` at the use, which is reported at the use. A struct field or a method without `pub` is private to its file too, so reading it, or naming it in a struct literal, from another module is rejected. The cases of an enum are as visible as the enum. A `main` function needs no `pub`.

```nex
// src/records.nex
fn helper() -> u32 {
    return 1
}

pub fn version() -> u32 {
    return 2
}
```

```nex
// src/main.nex
import records.{version}

fn main() {
    print(version())                    // accepted: version is pub
}
```

```text
// src/main.nex
import records

fn main() {
    print(records.helper())             // rejected (NX0302): helper is private to records
}
```

## Unsafe code and the C boundary

**Prototype, implemented in part ([ADR 0035](decisions/0035-c-exports.md)).** `nex build` exports a non-generic top-level `pub fn` with `@export(C)` in a library. Parameters are integers or `View<u8>`, the result is an integer or `void`, and `throws` names an enum without payloads. A function without `throws` takes no view. The C symbol is the function's name, and `<name>.h` is written beside `<name>.lib`.

- A `View<u8>` is `const uint8_t *` then `size_t`.
- Without `throws` the C function returns the result. With `throws` it returns `int32_t` and stores a result other than `void` through a last parameter `out`.
- The status is 0 on success, the error case's index plus 1, or the number of cases plus 1 for a detectably invalid argument (null `out`, null view with a length, length above `PTRDIFF_MAX`). `out` is written only on success. The order and number of the cases are part of the C contract.
- The caller gives each view as a readable range that no thread changes during the call, and `out` as an aligned, writable object that is not shared and is apart from the views. Breaking this is undefined behaviour. No pointer is kept after the call.

An export that breaks a rule of the attribute is NX1004, and one that is legal and not built yet is NX1001 ([diagnostic codes](contracts.md#diagnostic-codes)). `nex check` reports NX1004, and not NX1001.

```nex
pub enum CountError { empty }

@export(C)
pub fn count_records(input: View<u8>) -> usize throws(CountError) {
    if input.len == 0 { throw .empty }
    return input.len
}
```

**Decided, not implemented (ADR 0021).** An `@export(C)` function may also take `View<T>` of other elements and `ViewMut<T>`, which a C header writes as pointer and length, and a type C cannot express is rejected. `Ptr<T>` and `PtrMut<T>` with `unsafe { }` and `unsafe fn` cover the rest. C functions are declared by hand with `@extern(C)`. A trap inside a C host [ends the process](#traps-and-runtime-failure). C callbacks have a function pointer type, written `CFn(A, B) -> R` for the moment. Only top-level functions can be passed, never closures. A top-level, non-generic function with C types and no `throws` is passed without a marker, extra data goes through `PtrMut<u8>`, `Option<CFn(..)>` is the nullable form, and calling a received `CFn` needs `unsafe`. The checks on views built from C input are settled for `View<u8>` only; other views need their own design. `import` is a keyword, so the grammar cannot read `@extern(C)` yet.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
unsafe fn first(p: Ptr<u8>) -> u8 {
    // p must point to a live byte
}
```

## Traps and runtime failure

**Core.** Safe programs have defined outcomes, including for invalid data. The [undefined behavior](#undefined-behavior) table gives the classes. This table applies them to the operations the corpus uses.

| Situation | Class |
|---|---|
| Ordinary `+`, `-`, `*` or unary `-` overflows at run time | Trap, in every build mode |
| `/` or `%` with a zero divisor | Trap |
| The minimum of a signed type divided by `-1` with `/` | Trap. `%` of the same two values is `0` |
| A dynamic index past the length, or a range with `a > b` or `b > len` | Trap |
| A range of a `str` with a bound inside a UTF-8 character | Trap, as a range outside the length does |
| `assert(condition)` with a false condition | Trap |
| `push_reserved` with no spare capacity, a violated precondition | Trap |
| `insert(i, value)` with `i` past the length, before any allocation, or `remove(i)` with `i` not less than the length | Trap, as an index outside the length |
| `get(i)` with `i` past the length | Not a failure. The result is `.none` |
| `reserve`, `push`, `insert`, `extend` or `clone` cannot allocate, or a reserve beyond addressable capacity | Recoverable. `.err(AllocError)` is returned before arithmetic wraps and with the vector unchanged |
| `File.open` or `close` fails | Recoverable. `.err(IoError)` |
| Malformed input to a decoder such as `payload` | Recoverable. A typed error such as `DecodeError` |
| A `const` initializer that is not compile-time, or that overflows, or an array length that overflows | Rejected at compile time (NX0701, NX0702) |
| A constant index or range bound outside a fixed array (Draft) | Rejected at compile time (NX0406) |
| `comptime assert(false)` | Rejected at compile time (NX0703) |
| Use after move, a view that escapes or conflicts, a discarded `Result`, a missing match case | Rejected at compile time |
| A failed `expect` in a `test` block | The failure is recorded and the test fails. It is not a trap |
| An error that reaches hosted `main` | Status 1 after normal cleanup. It is not a trap |

A trap is not a diagnostic. A diagnostic is the message about a program that the checker rejects, and a rejected program does not run. A trap stops an accepted program while it runs, and a fatal trap carries no promise that cleanup runs. An optimizer may not remove the trap on a reachable failing path. The conformance corpus only records whether a program is accepted, and a corpus program never expects a trap. Accepting a program says nothing about whether some input makes it trap. A row that needs a run to observe a trap or cleanup uses the `//! runs: slice N` header, which names the implementation slice that first executes it.

```nex
fn at(input: View<u8>, i: usize) -> u8 {
    return input[i]                     // accepted. It traps at run time when i >= input.len
}
```

```text
fn at_fixed() -> u8 {
    let bytes: [u8; 2] = [1, 2]
    return bytes[2]                     // rejected (NX0406): a constant index outside the array
}
```

**Decided, not implemented (ADR 0021).** A trap ends the process, inside a C host too, after a hook that the host may set for logging. Nothing unwinds across the C boundary.

## Grammar

**Draft.** This is the complete grammar of the first Nex syntax, in two parts. The lexical part turns UTF-8 source into tokens. The syntactic part turns tokens into modules, declarations, statements and expressions. It covers **Core** forms and the **Prototype** forms that the first slices need, except raw multiline strings, which the feature catalogue labels Core and which this grammar leaves out (ADR 0007). **Later** forms have no production. Some keep a reserved word, and the rest need no new word.

The grammar is hand-written. No grammar tool has checked it, and nothing has tested it for ambiguity, so it can contain mistakes. The slice 3 parser and the conformance corpus are the executable check: the parser's tests run accept and reject cases for the productions, as a syntax check only. The accept and reject lines below were written from the productions by hand. A `nex` block in this part shows syntax, so it need not satisfy the semantic rules of the earlier sections.

### Notation

The productions use the ISO 14977 style of the earlier excerpt, with these conventions.

```text
name = rule     defines name. A production starts in column 0. Indented lines continue it
a b             a, then b
a | b           a or b
[ a ]           zero or one a
{ a }           zero or more a
( a )           grouping
"x"             the token spelled x. Nothing inside the quotes is an escape, so "\" is a backslash and '"' is the double quote
a - b           what a matches, except what b matches (lexical rules only)
"a" ... "z"     one character from a to z (lexical rules only)
? words ?       a set described in words
(* note *)      comment. Carries the labels Core, Prototype and Draft
```

Lower-case names are syntactic productions. Upper-case names are either tokens produced by the lexical part (`IDENT`, `INT_LIT`, `FLOAT_LIT`, `STRING_LIT`, `NL`) or single characters (`BOM`, `HT`, `LF`, `CR`). A quoted word in the syntactic part is a keyword or punctuation token. The words `read`, `edit`, `take`, `drop`, `test` and `assert` are quoted too, but they are `IDENT` tokens whose spelling matters only at the position shown. Everywhere else they are ordinary names, so `option.take()` is a method call.

A production with no label is **Core**. `(* Prototype *)` marks forms that `Nex.md` or the [feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) call prototype: the `from` clause, generics and constraints, slices, spreads and from-end bounds, expression bodies, `impl` and attributes. `(* Draft *)` marks a spelling that this grammar proposes because no earlier document fixes it. Where `Nex.md` gives a form no label (`if`, `for`), it is baseline control flow and counts as Core.

### Lexical grammar

#### Source text and comments

```ebnf
source_text   = [ BOM ] { whitespace | line_break | comment | token }
BOM           = ? U+FEFF as the first scalar value of the file ?
whitespace    = " " | HT                                       (* Draft *)
line_break    = LF | CR LF
HT            = ? U+0009 ?
LF            = ? U+000A ?
CR            = ? U+000D ?
comment       = doc_comment | line_comment | block_comment
doc_comment   = "///" { comment_char }
line_comment  = "//" { comment_char }
comment_char  = ? any scalar value except LF and CR ?
block_comment = "/*" { block_comment | block_char } "*/"
block_char    = ? any scalar value that does not begin "/*" or "*/" ?
token         = IDENT | keyword | reserved_word | INT_LIT | FLOAT_LIT | STRING_LIT | punct | NL
```

Source is UTF-8. Malformed sequences are rejected at their byte range. A byte order mark at the very start of a file is skipped, and byte offsets still count its three bytes. A byte order mark anywhere else is a non-ASCII character outside a comment or string, which is an error. A line ends with LF or CR LF, and the two spellings behave identically. A CR without LF is an error. Whitespace is a space or a tab. A control character or a non-ASCII character outside a comment or string is an error (Draft). Comments separate tokens. A line comment runs to the end of the line. A block comment nests, and an unterminated one is reported at its opening `/*`. A comment that starts with `///` is a doc comment and belongs to the next declaration, but to the grammar it is a comment. A `//!` line is an ordinary line comment. The conformance corpus uses such lines for its headers. The lexer tries `doc_comment` before `line_comment`.

```nex
/* outer /* nested */ still a comment */
let a = 1 // trailing comment
/// Documents the next item.
fn f() {}
```

```text
let a = 1 /* never closed      // rejected (NX0101): unterminated comment, reported at the /*
let é = 2                      // rejected (NX0101): é starts no token, because identifiers are ASCII
```

#### Names, keywords and reserved words

```ebnf
IDENT         = ident_text - ( keyword | reserved_word | "_" )
ident_text    = ( letter | "_" ) { letter | digit | "_" }
letter        = "A" ... "Z" | "a" ... "z"
digit         = "0" ... "9"
keyword       = "as" | "catch" | "comptime" | "const" | "else" | "enum" | "false" | "fn"
              | "for" | "from" | "if" | "impl" | "import" | "in" | "interface" | "let"
              | "match" | "pub" | "return" | "self" | "static" | "struct" | "throw"
              | "throws" | "true" | "type" | "var"
reserved_word = "alignof" | "async" | "await" | "dyn" | "init" | "meta" | "nameof"
              | "offsetof" | "sizeof" | "typeof" | "unsafe" | "where"
```

A keyword never serves as a name. A reserved word is also never a name, and no production uses it, so a program that uses one outside a comment or string is a syntax error until a later slice gives it a meaning. A lone `_` is the wildcard token and never a name. `_x` and `__` are ordinary names. Identifiers are case-sensitive.

| Reserved word | Held for | Source |
|---|---|---|
| `async`, `await` | Async tasks. `await` is added as the partner of `async` | Later, in `Nex.md` and the catalogue |
| `dyn` | Explicit dynamic dispatch such as `dyn Printable` | Later, in the catalogue |
| `where` | Constraint clauses and named combinations | Later, in the catalogue |
| `meta` | Reflection queries such as `meta.fields(T)` | Later, in the catalogue and the reference |
| `unsafe` | A narrow unsafe block or expression. Raw pointers have no syntax yet | `Nex.md`, unsafe operations |
| `init` | Declared validating constructors | Prototype, in the catalogue |
| `nameof`, `typeof`, `sizeof`, `alignof`, `offsetof` | Name and layout queries | Prototype, in the catalogue |

Closures and iterator pipelines need no new word. Their forms, such as `x => x * 2`, a capture list like `[edit total](x) => ...` and lazy `filter` and `map`, use `=>`, brackets and ordinary method names. The grammar has no production for them, so a parser that meets one reports a syntax error. `...` is not a token and lexes as `..` then `.`. No document defines `while`, `loop`, `break` or `continue` as a form. They are not reserved, and no production uses them.

```nex
let _x = 1
let user_id = 2
let take = 3            // contextual words are ordinary names outside their position
let test = 4
```

```text
let _ = 1               // rejected (NX0102): _ is a token, not a name. Write _ = expr to discard
let 1st = 2             // rejected (NX0101): a number may not run into a letter
let fn = 3              // rejected (NX0102): keyword
let async = 4           // rejected (NX0102): reserved for later
```

**Decided, not implemented (ADR 0021).** `break` and `continue` become reserved. `unsafe` gets a meaning, and `Self` is needed by [ordered types](#self-and-ordered-user-types). `drop` is not reserved: it is a contextual word of [the drop block](#the-drop-block).

#### Literals

```ebnf
INT_LIT       = dec_int | bin_int | hex_int
dec_int       = digit { [ "_" ] digit }
bin_int       = "0b" bin_digit { [ "_" ] bin_digit }
hex_int       = "0x" hex_digit { [ "_" ] hex_digit }
bin_digit     = "0" | "1"
hex_digit     = digit | "a" ... "f" | "A" ... "F"
FLOAT_LIT     = dec_int "." dec_int [ exponent ] | dec_int exponent
exponent      = ( "e" | "E" ) [ "+" | "-" ] dec_int
STRING_LIT    = '"' { string_char | escape } '"'
string_char   = ? any scalar value except '"', backslash, LF and CR ?
escape        = "\" ( "n" | "r" | "t" | "0" | "\" | '"' )
```

An underscore may sit only between two digits. A number token must not be followed directly by a letter, a digit or `_`. That one rule rejects `1_`, `1__0`, `0b102` and any suffix such as `10u8` or `30s`. Literal suffixes are not in the first grammar, and `30s` is held for a later duration form. `1.` with no digit after the point is the integer `1` followed by `.`. `0..n` is `0`, `..`, `n`, because a float needs a digit after its point. Octal has no prefix. A literal carries no sign, so `-1` is unary minus applied to `1`. A literal's type comes from its context, and an out-of-range value is a type-checking error, not a lexical one. A string holds the escapes of the reference and nothing else. An unknown escape is an error at its backslash. A string cannot contain a raw line break. Raw multiline strings and character literals are not in the first grammar.

```nex
4_096
0b1010_0101
0xFF
0xdead_BEEF
1_000.5
2.5e-3
1e9
"café\n"
"say \"hi\""
```

```text
1__0                    // rejected (NX0101): doubled underscore
1_                      // rejected (NX0101): trailing underscore
0b102                   // rejected (NX0101): 2 is not a binary digit
0x                      // rejected (NX0101): no digits
0x_FF                   // rejected (NX0101): underscore before the first digit
10u8                    // rejected (NX0101): suffix
30s                     // rejected (NX0101): suffix, held for a later duration literal
let x = 1.              // rejected (NX0102): 1 then ., then nothing
let y = .5              // rejected (NX0102): . then 5
"a\qb"                  // rejected (NX0101): unknown escape, reported at the backslash
'a'                     // rejected (NX0101): character literals are not in the grammar
```

**Decided, not implemented (ADR 0021).** Raw strings are added. `r"..."` is a one-line string with no escapes. `"""` opens a raw multiline string:

- The text starts on the line after the opening `"""`.
- The closing `"""` sits on its own line.
- The indentation of the closing line is removed from every line, and a line that is indented less is an error.
- The first and last line breaks are not part of the text.

Neither form combines with `f"..."` yet. Character literals are still left out.

```text
// Decided, not implemented. nex check does not accept this behaviour today.
let pattern = r"\d+\.\d+"               // backslashes are ordinary characters
let usage = """
    nex check <path>
      --json
    """                                  // the text is "nex check <path>", a line break, "  --json"
```

#### Punctuation tokens

```ebnf
punct = "(" | ")" | "[" | "]" | "{" | "}" | "," | ":" | ";" | "." | ".."
      | "->" | "=>" | "=" | "+=" | "-=" | "*=" | "/=" | "%="
      | "+" | "-" | "*" | "/" | "%" | "==" | "!=" | "<" | "<=" | ">" | ">="
      | "!" | "&&" | "||" | "?" | "@" | "|" | "^" | "_"
```

The lexer takes the longest token that fits, so `..` beats `.`, `->` beats `-`, `=>` and `==` beat `=`, and `<=` beats `<`. `;` appears only in `[T; n]` and never ends a statement. A single `|` appears only in `catch |err|`, and the two-character form is disjunction. `^` appears only before a subscript bound. Any other character outside a comment or string, such as `&`, `~`, `#`, `$`, a backtick or `'`, is an error. Bitwise and shift operators are not in the first grammar.

Generic brackets follow a contextual rule. Nex has no `>>` or `>>=` token, so the closing brackets of `Option<View<u8>>` are two separate `>` tokens. If a shift operator is added later, type argument lists must keep splitting `>>` the same way. A `>=` that directly follows a type argument list, as in `let x: Option<u8>= y`, is read as `>` and then `=`. The parser does that when it expects the closing `>` of `type_args` or `generics` and finds `>=`.

#### Newlines and statement continuation

```ebnf
NL                = break_item { whitespace | comment | break_item }
break_item        = line_break | multiline_comment
multiline_comment = ? a block_comment that contains a line_break ?
```

`NL` is a token only where no rule below suppresses it. A suppressed break is whitespace. A block comment that contains a line break counts as a line break at its position, and blank lines and comment-only lines collapse into one `NL`.

A line break between two tokens yields one `NL` unless a rule below suppresses it, and rule 4 is checked before rule 5. The lexer keeps a stack of open brackets. `(` and `[` push a bracket of their own kind. A `{` pushes a *match body* when a `match` keyword has claimed it, and a plain brace otherwise. Each `match` keyword claims the first later `{` at its own bracket depth that no earlier `match` has claimed and that does not open a `catch` block. A `{` opens a catch block when the token before it is `catch` or the `|` that closes `catch |name|`. So in `match x catch { fallback() } {` the first `{` is the catch block and the second is the match body. The head restriction in the statements section guarantees that no struct literal can sit between a `match` and its body brace at the same depth. A closing bracket pops.

1. There is no `NL` before the first token or after the last token of a file.
2. There is no `NL` while the innermost open bracket is `(` or `[`.
3. There is no `NL` directly after `{` or directly before `}`.
4. There is no `NL` after a continuation token. The continuation tokens are `,` `.` `->` `=>` `=` `:` `from` `catch` `..`, the arithmetic operators `+ - * / %`, the comparisons `== != < <= >=`, `&&`, `||`, and `+= -= *= /= %=`. The comparison `>` is not on the list, because it also closes type argument lists. `!` is not on it either, because it is only a prefix operator, so a line that ends in `!` ends with an `NL`. See [ADR 0005](decisions/0005-statement-continuation.md).
5. There is no `NL` before a line whose first token is `.` (not `..`), unless the innermost open bracket is a match body. A line that starts with `.` inside a match body begins an arm, unless rule 4 already joined it to the line before.

Every other line break yields an `NL`, and the syntactic part decides where an `NL` is allowed: between statements in a `block`, between items in a `source_file`, in `list_sep`, after an attribute, and in a function header before `->` or `throws`. Anywhere else an `NL` is a syntax error. `else`, `catch` and `from` cannot start a continuation line. After `=>` in a match arm, or after `catch`, the next line may start with `{`, because an arm body and a `catch` fallback can be blocks. Elsewhere a `{` that starts a line begins a block statement, where a statement may start, and is otherwise a syntax error, as in `fn f()` followed by `{`.

A line that starts with `>` joins the line before only inside `(` or `[`, where rule 2 suppresses every break, or after any rule 4 continuation token, such as a `,`. Only the trailing comma of a `generics` list makes the join parse, since `type_args` has no trailing comma (see [type syntax](#type-syntax)). After a rule 4 token the join happens and the `>` is then a syntax error (NX0102), reported at the `>` line. Everywhere else, including the top level of a module and inside a `{` block, the break before `>` yields an `NL`, which no production accepts. That is a syntax error (NX0102), reported at the line that the `NL` ends. A type argument list can always break after `<` or after a comma, because both are continuation tokens.

A line that ends in `>` ends the statement, unless the next line starts with `.` outside a match body. Rule 5 then joins the lines, so a leading `.` suppresses the break after `>`.

In a function header an `NL` is accepted only before `->` and before `throws`, and only when the lexer emitted it. Rules 2 and 4 suppress the breaks inside the parentheses and after `,`, `->` and `from`. A break before `from` or before `{` is a syntax error.

```nex
fn f(x: View<u8
>) { }                         // accepted: the innermost open bracket is (, so the break is suppressed
```

```text
type Bytes = View<u8             // rejected (NX0102): reported at this line. The break is an NL here, and > cannot follow an NL
>
```

```nex
let total = a +
    b                          // operator at the end of the line continues
let n = payload(bytes)?
    .len                       // a line that starts with . continues the chain
let r = pair(
    a,
    b,
)
return match r {
    .a =>
        .some(1)               // after =>, the next line is the arm body
    .b => .none
}
```

```text
let total = a
    + b                        // error: + cannot begin a statement
let ok = a >
    b                          // error: a trailing > ends the line (ADR 0005)
if a {
}
else {                         // error: else cannot begin a statement
}
match x {
    .a => foo
        .bar()                 // error: in a match body this line begins an arm, and it has no =>
}
```

The boundary cases of the rules above are these.

```nex
let ok = a >
    .b                         // accepted: rule 5 joins the line, so this is a > .b
load() catch
{
    return
}
match x {
    .a =>
    {
        foo()
    }
}
```

```text
let ok = a >
b                              // error: the break after > yields an NL
let x = !
    y                          // error: ! is not a continuation token, so the break after it yields an NL
load() catch |err|
{ return }                     // error: | is not a continuation token, so the break before { yields an NL
```

Two accepted cases surprise. A `return` or `throw` followed by a line that starts with `.` takes that line as its operand, because rule 5 joins the lines. A bare `return` followed by such a line is therefore not a bare return.

```nex
return
    .x                         // accepted as return .x
throw
    .truncated                 // accepted as throw .truncated
```

### Syntactic grammar

#### Modules and imports

```ebnf
source_file   = [ item { NL item } ]
item          = { attribute [ NL ] }
                ( import_decl | const_decl | type_decl | struct_decl | enum_decl
                | interface_decl | impl_decl | fn_decl | test_decl | comptime_assert )
import_decl   = [ "pub" ] "import" path [ "as" IDENT | "." import_list ]      (* Draft *)
import_list   = "{" import_item { "," import_item } [ "," ] "}"
import_item   = IDENT [ "as" IDENT ]
path          = IDENT { "." IDENT }
```

In `import_decl` the path stops before a `.` that is followed by `{`. A module has only items at its top level, so `let` and statements there are errors. Several snippets in the documents show statements at the top level for brevity. They are fragments, not modules. A `pub` before an import re-exports it.

```nex
import std.fs.{File, IoError}
import records.{version as current}
import records as rec
pub import version.{version}
pub import decoder
```

```text
import records.*                  // error: no wildcard imports
import records.{}                 // error: an import list needs at least one name
import records as rec.{version}   // error: an alias and a list cannot combine
import records.{a b}              // error: names are separated by commas
let x = 1                         // error: a module has only items at the top level
```

#### Constants, aliases and tests

```ebnf
const_decl      = [ "pub" ] const_binding
const_binding   = "const" IDENT [ ":" type ] "=" expr
type_decl       = [ "pub" ] "type" IDENT "=" type
test_decl       = "test" STRING_LIT block
comptime_assert = "comptime" "assert" "(" expr ")"
```

`test` is contextual and is recognised only at the start of an item when a string literal follows. `comptime_assert` is also a statement. It is the only `comptime` form in the grammar. A false condition is NX0703 (see [compile-time assertions](#compile-time-assertions)). The catalogue commits to compile-time assertions with messages but gives no spelling for the message. The first grammar has only the one-argument form. That is a Draft cut: a message needs string handling that the first slices do not have. A second argument is a syntax error (NX0102), reported at the `,`. `comptime if` is Prototype in the catalogue, and `comptime for` and `comptime fn` are Later. None of the three is in the first grammar.

```nex
const block_size = 4_096
const capacity: usize = 4_096
pub type Bytes = View<u8>
test "empty input" {
    expect.error(payload([]), .missing_length)
}
comptime assert(block_size > 0)
```

```text
const n                           // error: a constant needs an initializer
type Bytes View<u8>               // error: missing =
test empty { }                    // error: a test needs a string name
test "a" { } test "b" { }         // error: one item per line
comptime assert(true, "ok")       // rejected (NX0102): the message form is a Draft cut, so the , cannot continue the parse
```

**Decided, not implemented (ADR 0021).** `comptime_assert` takes an optional `STRING_LIT` message after a `,`. A run-time `assert` takes the same optional message as its second argument. See [compile-time assertions](#compile-time-assertions).

#### Structs, enums, interfaces and implementations

```ebnf
struct_decl    = [ "pub" ] "struct" IDENT [ generics ] [ conformance ] struct_body
enum_decl      = [ "pub" ] "enum" IDENT [ generics ] [ conformance ] enum_body
conformance    = ":" path { "+" path }
struct_body    = "{" [ struct_member { list_sep struct_member } [ list_sep ] ] "}"
struct_member  = { attribute [ NL ] } ( field | method_decl ) | drop_block
drop_block     = "drop" block
field          = [ "pub" ] IDENT ":" type [ "=" expr ]
enum_body      = "{" [ enum_case { list_sep enum_case } { list_sep { attribute [ NL ] } method_decl } [ list_sep ] ] "}"
enum_case      = IDENT [ "(" ( "from" type | type { "," type } ) [ "," ] ")" ]
interface_decl = [ "pub" ] "interface" IDENT
                 "{" [ method_sig { list_sep method_sig } [ list_sep ] ] "}"
impl_decl      = "impl" path "for" type
                 "{" [ method_decl { list_sep method_decl } [ list_sep ] ] "}"   (* Prototype *)
list_sep       = "," | NL
```

A struct body lists fields, methods and at most one [`drop` block](#the-drop-block), which takes no `pub` and no attribute. A field without a default is required in every struct literal. The comma and the line break are interchangeable separators, and one trailing separator is allowed. Several members on one line need commas. Enum cases carry no discriminant syntax. A payload case lists the payload types in parentheses, or one type after `from`. An enum body may declare methods after its cases, with the receivers and rules of struct methods. A method cannot have the name of a case (NX0303), and `.name` always means a case, never a `static fn`. `interface` bodies hold method signatures without bodies. `impl` is a separate declaration of conformance. The bodies of `interface` and `impl` use the same separators. Generics on a struct or enum are Prototype, and their `generics` list takes the trailing comma that `type_args` lacks (see [type syntax](#type-syntax)).

The `nex` block below shows syntax only. Its examples need not satisfy the semantic rules of the earlier sections. Here `File` is not the library `File`, `Handle` and `max_retries` are not declared, and `struct File: Closable` together with `impl Closable for File { }` shows two ways to state conformance that one program would not combine.

```nex
struct UserId { value: u64 }

struct Config {
    port: u16,
    retries: u8 = max_retries,
}

struct Counter {
    count: usize,

    fn is_empty() -> bool {
        return count == 0
    }

    edit fn reset() {
        count = 0
    }
}

enum Lookup {
    found(UserId),
    missing,
    unavailable,
}

interface Closable {
    take fn close() throws(IoError)
}

struct File: Closable {
    handle: Handle,
    pub take fn close() throws(IoError) {
        handle.close()?
    }
}

impl Closable for File { }
```

```text
struct S { a: u8 b: u8 }         // error: two fields on one line need a comma
struct S
{ a: u8 }                        // error: the brace stays on the line of the name
enum E { a = 1 }                 // error: no discriminant syntax
enum E { a b }                   // error: cases need a separator
edit fn reset() { }              // error at module level: receiver modifiers need a struct, interface or impl
interface I { fn f() { } }       // error: an interface member has no body
```

**Decided, not implemented (ADR 0021).** An interface signature may name `Self`.

#### Functions and methods

```ebnf
fn_decl       = [ "pub" ] "fn" fn_sig fn_body
method_decl   = [ "pub" ] [ receiver_mode ] "fn" fn_sig fn_body
method_sig    = [ receiver_mode ] "fn" fn_sig
fn_sig        = IDENT [ generics ] params [ [ NL ] result ] [ [ NL ] throws_clause ]
fn_body       = block | "=>" expr                              (* the expression body is Prototype *)
params        = "(" [ param { "," param } [ "," ] ] ")"
param         = [ access_mode ] IDENT ":" type
access_mode   = "read" | "edit" | "take"
receiver_mode = access_mode | "static"
result        = "->" type [ from_clause ]
from_clause   = "from" ( IDENT | "self" | "static" )           (* Prototype *)
throws_clause = "throws" "(" type ")"
generics      = "<" generic_param { "," generic_param } [ "," ] ">"     (* Prototype *)
generic_param = IDENT [ ":" constraint { "+" constraint } ]     (* Prototype *)
constraint    = path                                             (* Prototype *)
```

A parameter without a mode is `read`. The grammar requires a written type on every parameter. `Nex.md` says public parameter types are explicit, which could be read to let private ones omit them. No document shows that, so the grammar does not allow it. A plain method has no modifier and reads its receiver. `edit fn` mutates, `take fn` consumes and `static fn` has no receiver. A free function has no modifier. The result type defaults to `void` when `->` is absent. `throws(E)` follows the result and its origin clause. The signature can continue on the next line before `->` or `throws`, which `Nex.md` does in `select_field` and `add`. That is a parser rule, decided in [ADR 0005](decisions/0005-statement-continuation.md#resolved-cases). A line cannot start with `from` or `{`. The `from` clause names one parameter or `self`, or says `static`. Its semantic rules are in [ADR 0006](decisions/0006-origin-clause.md) and [ADR 0038](decisions/0038-static-origin-and-receiver-borrows.md).

```nex
pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn main() throws(IoError) {
    return
}

fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    return a
}

fn add(a: View<f32>, b: View<f32>, edit dst: ViewMut<f32>)
    throws(MathError) {
    return
}

fn finish<T: Closable>(take resource: T) throws(IoError) {
    resource.close()?
}

fn area() -> f32 => width * height
```

```text
fn f(x) { }                      // error: a parameter needs a type
fn f() -> { }                    // error: the result type is missing
fn f() throws IoError { }        // error: throws needs parentheses
fn f(a: u8,, b: u8) { }          // error: empty parameter
fn f()
{ }                              // error: the body brace stays on the signature line
fn f() throws(E)
    -> u8 { }                    // error: -> comes before throws
static fn f() { }                // error at module level: no receiver modifiers on free functions
```

The origin clause has its own edge cases. These lines show signatures only. A `fn` with no body parses only as an interface member (`method_sig`). Anywhere else it needs a body, so read each line as if it had one. The first block parses and satisfies the origin rules of [ADR 0006](decisions/0006-origin-clause.md). Each line of the second block parses. The origin check rejects it at the line that holds the `->`, except `make`, whose signature is accepted and whose body is rejected at each `return` of a view that is not static data (NX0202), and `k`, which is a syntax error.

```text
fn payload(input: View<u8>) -> View<u8> throws(DecodeError)            // one eligible parameter, inferred
fn select_field(input: View<u8>, edit scratch: Vec<u8>)
    -> View<u8> from input throws(DecodeError)                         // two eligible, one named
fn head_of(packet: Packet) -> View<u8> from packet                     // Packet is a struct with a Vec: only from makes it the origin
fn first(items: View<u8>) -> Option<View<u8>>                          // the origin covers the view inside Option
fn find(key: usize, table: View<u8>) -> Result<View<u8>, FindError>    // Copy scalar is not eligible, so table is the one
fn head(other: View<u8>) -> View<u8> from self                         // in a method, with a read or edit receiver
fn name(e: DecodeError) -> str                                         // no eligible parameter: accepted. A return of a view that is not static data is NX0202 at that return
fn edit_head(edit buf: Vec<u8>) -> ViewMut<u8>                      // a ViewMut result needs an edit origin
fn kind(bytes: View<u8>) -> str from static                            // the result borrows nothing
```

```text
fn pick(a: View<u8>, b: View<u8>) -> View<u8>                  // origin error: two eligible parameters, no from
fn make(n: usize) -> View<u8>                                  // signature accepted. Each return of a view that is not static data is NX0202 at that return, not at the ->
fn f(take p: Vec<u8>) -> View<u8> from p                    // origin error: a take parameter cannot be an origin
fn g(n: usize) -> View<u8> from n                              // origin error: a scalar has no borrowable storage
fn h(input: View<u8>) -> usize from input                      // origin error: the result borrows nothing
fn w(read src: View<u8>) -> ViewMut<u8> from src               // origin error: a ViewMut result needs an edit origin
fn p(input: View<u8>) -> usize throws(str)                     // rejected (NX0208): error types hold no views
fn k(a: View<u8>, b: View<u8>) -> View<u8> from a, b           // syntax error: one name only
fn m(input: View<u8>) -> View<u8> from other                   // origin error: other is not a parameter
fn s() -> View<u8> from self                                   // origin error: a free function has no self
static fn t() -> View<u8> from self { }                        // origin error inside a struct body: a static fn has no self
```

#### Type syntax

```ebnf
type       = named_type | array_type
named_type = path [ type_args ]
type_args  = "<" type { "," type } ">"                          (* no trailing comma, unlike generics *)
array_type = "[" type ";" expr "]"
```

`View<T>`, `ViewMut<T>`, `Vec<T>`, `Option<T>`, `Result<T, E>` and `void` are library or built-in names, not syntax. `[T; n]` is an inline array whose length is a constant expression. Tuple types have no syntax in any document, so they are not in the first grammar. A type argument list may put its closing `>` at the start of a line only inside `(` or `[`, where newline rule 2 suppresses the break (see [newlines and statement continuation](#newlines-and-statement-continuation)). `type_args` has no trailing comma, unlike `generics`. So `fn f<T,` followed by a line `>() { }` parses, and `Option<View<u8>,` followed by a line `>` is a syntax error, reported at that `>`.

```nex
View<u8>
ViewMut<f32>
[u8; 16]
[T; n]
Option<View<u8>>
Result<void, IoError>
fs.File
```

```text
View<>                           // error: empty argument list
[u8]                             // error: a fixed array needs a length. A slice is a View
[u8; ]                           // error: missing length
View<u8                          // error: unclosed
Option<View<u8>,
>                                // error: type_args has no trailing comma
(u8, u8)                         // error: tuples are not in the first grammar
```

**Decided, not implemented (ADR 0021).** `read` leaves `access_mode` and `receiver_mode`, the `=>` form leaves `fn_body`, and `CFn(A, B) -> R` is a new type form.

#### Statements

```ebnf
block           = "{" [ statement { NL statement } ] "}"
statement       = binding_stmt | discard_stmt | assignment_stmt | if_stmt | for_stmt
                | return_stmt | throw_stmt | comptime_assert | block | expr_stmt
binding_stmt    = ( "let" | "var" ) IDENT [ ":" type ] "=" expr | const_binding
discard_stmt    = "_" "=" expr
assignment_stmt = place assign_op expr
place           = postfix_expr
assign_op       = "=" | "+=" | "-=" | "*=" | "/=" | "%="
if_stmt         = "if" expr block [ "else" ( if_stmt | block ) ]
for_stmt        = "for" ( IDENT | "_" ) "in" expr ".." expr block
return_stmt     = "return" [ expr ]
throw_stmt      = "throw" expr
expr_stmt       = postfix_expr { "catch" [ catch_capture ] ( block | add_expr ) }
```

One statement sits on each line. `if` and `for` are statements only. `match` is an expression and can also stand alone as a statement. `for` takes a half-open integer range. Other iterables are Later. `while` is not in the first grammar. An assignment is a statement and has no value, so `a = b = c` is an error. A `place` must end in a name, a member selection or an index, and the parser rejects anything else, such as `f() = 1`. An expression statement starts with a postfix expression, so `-b` or `+ b` cannot begin one. An expression statement must be a call, a call followed by `?` or `catch`, or a `match`. Any other expression statement, such as a bare name or a member read, is rejected (NX0103), reported at the first line of the statement. NX0103 belongs to the syntax group, so it also stops semantic checking of the package (see [lexical and syntax errors](#lexical-and-syntax-errors)). A bare `return` is followed by a line break or `}`.

The *head restriction* settles one ambiguity. The head of an `if` or a `match` is the expression after the keyword. The head of a `for` is the two expressions of its range. Directly in a head, a path followed by `{` is the head followed by its body, never a struct literal. Directly means outside any `(`, `[` or `{` nested in the head. Inside those, a struct literal is allowed again. `if count > body.len {` and `match result {` rely on this rule. A `{` after `catch`, or after the `|` that closes `catch |e|`, is the fallback block, because `catch` still needs its operand. A `match` inside a head has a head of its own, and its own head takes the first `{`. The lexer's match-body rule uses the same boundary.

```nex
let count = usize(input[0])
var remaining = actual_size
const limit = 8
available -= requested
self.count = count
dst[i] = a[i] + b[i]
_ = write_statistics()
_ = save()?
if count > body.len {
    throw .truncated
} else if count == 0 {
    return
} else {
    packet.clear()
}
for i in 0..dst.len {
    dst[i] = a[i] + b[i]
}
for _ in 0..3 {
    ping()
}
match result {
    .ok(data) => print(data.len)
    .err(err) => print(err)
}
{
    let inner = 1
}
if p == (Point { x: 1 }) {
    return
}
if same(p, Point { x: 1 }) {
    return
}
match x catch { fallback() } {
    .a => 1
}
```

```text
x := 1                           // error: no := operator
let x                            // error: a binding needs an initializer
x++                              // error: no increment operator
a = b = c                        // error: assignment is not an expression
f() = 1                          // error: not a place
let a = 1; let b = 2             // error: ; does not end a statement
if (x) y                         // error: if needs a block
for i in items { }               // error: only a..b ranges in the first grammar
while x { }                      // error: while is not in the first grammar
if p == Point { x: 1 } { }       // rejected (NX0102): reported at the :, see lexical and syntax errors. Parenthesise the literal
-b                               // error: a statement cannot start with a unary operator
let y = if a { 1 } else { 2 }    // error: if is not an expression
count                            // rejected (NX0103): a name is not a call
input.len                        // rejected (NX0103): a member read is not a call
```

**Decided, not implemented (ADR 0021).** `for` takes the [four loop forms](#loop-forms), `break` and `continue` are statements, `let edit` borrows an element.

#### Expressions

```ebnf
expr           = or_expr
or_expr        = and_expr { "||" and_expr }
and_expr       = cmp_expr { "&&" cmp_expr }
cmp_expr       = catch_expr [ cmp_op catch_expr ]
cmp_op         = "==" | "!=" | "<" | "<=" | ">" | ">="
catch_expr     = add_expr { "catch" [ catch_capture ] ( block | add_expr ) }    (* Draft *)
catch_capture  = "|" IDENT "|"                                               (* Draft *)
add_expr       = mul_expr { ( "+" | "-" ) mul_expr }
mul_expr       = unary_expr { ( "*" | "/" | "%" ) unary_expr }
unary_expr     = ( "-" | "!" ) unary_expr | postfix_expr
postfix_expr   = primary { suffix }
suffix         = "(" [ args ] ")" | "[" subscript "]" | "." IDENT | "?"
args           = arg { "," arg } [ "," ]
arg            = [ "edit" | "take" ] expr                  (* a marker only where a name or self follows *)
subscript      = [ bound ] ".." [ bound ] | bound              (* slices are Prototype *)
bound          = [ "^" ] expr                                  (* from-end bounds are Prototype *)
primary        = literal | "self" | "." IDENT | struct_literal | path
               | "(" expr ")" | array_literal | match_expr
literal        = INT_LIT | FLOAT_LIT | STRING_LIT | "true" | "false"
struct_literal = path "{" [ field_init { list_sep field_init } [ list_sep ] ] "}"
field_init     = IDENT ":" expr
array_literal  = "[" [ element { "," element } [ "," ] ] "]"
element        = expr | ".." expr                              (* spreads are Prototype *)
match_expr     = "match" [ "edit" | "take" ] expr "{" [ arm { list_sep arm } [ list_sep ] ] "}"
arm            = pattern "=>" ( expr | block )
```

Precedence from tightest to loosest:

| Level | Operators | Associativity | Notes |
|---|---|---|---|
| 1 | call `( )`, index and slice `[ ]`, member `.`, propagate `?` | Left to right | `fetch()?.decode()?` applies the call, `?`, `.decode`, the call and `?` in that order |
| 2 | Prefix `-` and `!` | Right to left | `-a.b` is `-(a.b)` |
| 3 | `*` `/` `%` | Left | |
| 4 | `+` `-` | Left | |
| 5 | `catch` | Left | `a + b catch c` is `(a + b) catch c`. The right operand is an `add_expr`, so `x catch 0 + 1` is `x catch (0 + 1)` (Draft) |
| 6 | `==` `!=` `<` `<=` `>` `>=` | None | `a < b < c` is a syntax error. Parenthesise (Draft) |
| 7 | `&&` | Left | Short-circuits |
| 8 | Disjunction, two vertical bars | Left | Short-circuits |

Assignment, `..` and `=>` are not expression operators. `..` appears in subscripts, array spreads and `for` ranges. A `path` is read as far as it goes, so `a.b.c` is one path. A `.` suffix therefore applies after any other primary or suffix: `self`, a literal, a struct literal, an array literal, a `match`, a parenthesised expression, a call, an index or `?`. A call on a path like `usize(x)` is how conversions are written. `.name` is a contextual enum case. With a call suffix it constructs a payload case, so `.found(user)` and `.ok()` need no extra form. A `match` arm ends with a comma or a line break. How a block arm or a `catch` block yields its value is a semantic question for a later section of this reference, not a grammar one.

```nex
a + b * c
-x
!ok
a.len != dst.len || b.len != dst.len
fetch()?.decode()?
send(connect()?, read_message()?)?
input[1..]
body[..count]
tail[^1]
[]
[0, ..a]
Counter { count: block_size }
.missing_length
.found(user)
load() catch 0
load() catch |err| { return 0 }
usize(input[0])
```

```text
a < b < c                        // error: comparisons do not chain
a ?? b                           // error: no ?? operator
a ? b : c                        // error: ? is only the postfix operator
a & b                            // rejected (NX0101): & starts no token, because there are no bitwise operators
x as u8                          // error: no cast syntax. Write u8(x)
foo<u8>(x)                       // error: no explicit generic arguments in calls. Parses as comparisons, which do not chain
let r = 1..5                     // error: a range is not a value
let t = (a, b)                   // error: tuples are not in the first grammar
x[1..2..3]                       // error: one .. per subscript
x catch { fallback() } + 1        // error: catch sits above +, so its result is not an operand of +. Write (x catch { fallback() }) + 1
```

**Decided, not implemented (ADR 0021).** `catch` next to an operator needs parentheses, so level 5 of the table no longer reads `a + b catch c` as `(a + b) catch c`. Bitwise and shift operators are added at one level between `+` and `catch`, with [parentheses where they mix](proposals/language/operators.md#how-the-proposed-syntax-fits-nex), and `[value; count]` is an [array literal](#array-repeat).

#### Patterns

```ebnf
pattern      = "_" | IDENT | case_pattern
case_pattern = ( "." IDENT | IDENT "." path ) [ "(" [ pattern { "," pattern } [ "," ] ] ")" ]
```

A bare name binds. `_` ignores. A case pattern names an enum case, either contextually (`.ok(data)`) or with its type or module (`Lookup.found(_)`). The last segment is always the case. A payload pattern lists one pattern per payload value. The catalogue spells the list pattern `[first, ..rest]` and labels it Prototype, together with destructuring and `if let`. The first grammar leaves it out as a Draft cut, because the first slices need only enum case patterns. Literal, tuple and struct patterns, or-patterns and guards have no spelling in any document and are not in the first grammar either.

```nex
.ok(data)
.none
.found(_)
Lookup.found(_)
.some(.ok(x))
value
_
```

```text
.ok(data) | .none                // error: or-patterns are not in the first grammar
1                                // error: literal patterns are not in the first grammar
(a, b)                           // error: tuples are not in the first grammar
.ok(x) if x > 0                  // error: no guards
[first, ..rest]                  // error: the catalogue spells this list pattern (Prototype), and the first grammar leaves it out
```

**Decided, not implemented (ADR 0021).** A bare name is not a whole arm pattern. It stays a binding inside a case, unless it is spelled like a case of that payload's enum. `match` also accepts literal patterns.

#### Attributes

```ebnf
attribute = "@" IDENT [ "(" [ attr_arg { "," attr_arg } [ "," ] ] ")" ]     (* Prototype *)
attr_arg  = path | INT_LIT | STRING_LIT                       (* Prototype *)
```

An attribute precedes an item or a struct member. Any attribute name parses. Name resolution decides whether the name exists. The first version knows two attributes: `@repr(C)` on a struct or an enum, and `@export(C)` on a function. An attribute with any other name is rejected (NX0301), reported at the attribute. The catalogue also lists `@align`, `@must_use`, `@derive`, `@deprecated` and `@experimental` as prototypes, and `@requires` and `@ensures` as later. The first version does not know them either, so each is NX0301 there, and the `@derive(Copy)` row of [copy types](#copy-types) describes a planned spelling. **Prototype.** Checking where a known attribute may appear, and what its argument may be, is not specified here, except that `nex check` and `nex build` check `@export` (NX1004, [C boundary](#unsafe-code-and-the-c-boundary)). The corpus has two attribute programs: an unknown attribute name (NX0301) and an exported decoder that is accepted. It has none for where a known attribute may appear.

```nex
@repr(C)
struct Header { length: u8 }

@export(C) pub fn twice(x: u32) -> u32 {
    return x + x
}
```

```text
@repr(C                          // error: unclosed
repr(C)                          // error: missing @
@[repr(C)]                       // error: no bracket form
@repr(C) let x = 1               // error: attributes precede items and members, not statements
@frobnicate                      // rejected (NX0301): the first version knows no attribute named frobnicate
struct Header { length: u8 }
```

**Decided, not implemented (ADR 0021).** `@derive(Copy)`, `@derive(Ordered)`, `@derive(Key)` and `@extern(C)` are added. Each attribute has a fixed place and argument. Anything else is an error, as is a repeat. Of these rules only those of `@export(C)` are checked, by `nex check` and `nex build`.

| Attribute | Goes on |
|---|---|
| `@repr(C)` | A struct or enum |
| `@derive(Copy)`, `@derive(Ordered)`, `@derive(Key)` | A struct or enum |
| `@export(C)` | A non-generic `pub fn` with a body and C types only |
| `@extern(C)` | A top-level `fn` without a body |

`@extern(C)` replaces the spelling `@import(C)`, since `import` is a keyword.

#### Rules the productions do not state

1. **Head restriction.** Directly in an `if`, `for` or `match` head, `path {` is the head followed by its body. Inside any `(`, `[` or `{` nested in the head, and everywhere outside a head, `path {` is a struct literal (see Statements).
2. **Contextual words.** In a parameter list and before `fn`, `read`, `edit` and `take` are modes when another name or `fn` follows them. At the start of a call argument `edit` is a marker, and after `match` `edit` and `take` are modes, when a name or `self` follows. `drop` opens a block only at the start of a struct member and before `{`. `test` starts an item only before a string. `assert` is special only after `comptime`.
3. **Greedy paths.** A `path` takes every `.name` it can. `import` paths stop before `.{`.
4. **Statement forms.** A statement that begins with a postfix expression is an assignment when an assignment operator follows it, and an expression statement otherwise.
5. **Closing angle brackets.** Two `>` close two type argument lists, and `>=` after type arguments is split (see Punctuation).
6. **Newlines.** `NL` tokens come only from the rules in the lexical part.
7. **Unsupported places.** The parser rejects an assignment target that is not a name, a member or an index.

#### Forms the first grammar leaves out

- Tuples and destructuring, `if let`, list patterns, literal, or and guard patterns. The catalogue lists destructuring, `if let` and list patterns as Prototype and spells only the list pattern `[first, ..rest]`. The first grammar leaves all of them out because the first slices need only enum case patterns, which is a Draft cut.
- Explicit generic arguments in calls, value parameters in generic declarations such as `FixedBuffer<T, n>`, and `where` clauses.
- Closures, lazy iterators, `async`, `dyn`, reflection, `unsafe`, `comptime for` and `comptime fn`. These are Later and have no production. `async`, `dyn`, reflection (`meta`) and `unsafe` have reserved words. Closures and lazy iterators need no new word, and `comptime for` and `comptime fn` use the keyword `comptime`. `comptime if` is Prototype in the catalogue, and the first grammar leaves it out because the first slices need only `comptime assert`.
- Named call arguments, declared `init`, default parameters and the `struct Point(x: f32, y: f32)` shorthand.

**Decided, not implemented (ADR 0021).** Optional parameters with constant defaults are added and are passed by name (ruling 46). `init` and the shorthand stay out.
- Loops other than `for` over a range, and bitwise or shift operators.
- String interpolation, raw multiline strings and character literals. The catalogue calls raw multiline literals Core and the reference calls them a later convenience, and no document gives a spelling, so the first grammar has neither.

**Decided, not implemented (ADR 0021).** Loops over items and conditions, `break`, `continue`, `unsafe` and the bitwise and shift operators leave this list. So do raw multiline strings. The `r"..."` form, the [assertion message](#compile-time-assertions) and literal patterns are added. Named arguments, declared `init`, the struct shorthand, `=>` bodies, computed properties and `comptime fn` are cut rather than delayed, as are extension methods, uniform calls, `...values`, `option.take()` and looping over an `Option`. `len` stays a field-like read. The delayed features wait, and closures are the first to design once borrowing works.

### Lexical and syntax errors

**Draft.** A malformed token is rejected (NX0101). Any other violation of the productions, such as a line break the grammar does not allow, a keyword or reserved word used as a name, or `from` with more than one name, is a syntax error (NX0102). An expression statement must be a call, a call followed by `?` or `catch`, or a `match`, and any other one is NX0103 (see [statements](#statements)). In the text blocks of this Grammar part, a line marked `// error` with no code is NX0102.

An NX0102 diagnostic is reported at the line of the first token that cannot continue the parse. A line break counts as a token on the line it ends, and the end of the file counts as a token on the last line. A multi-line construct reports the line of that token, not the line where the construct starts. For the head restriction (see [statements](#statements)), the first such token is the first one that makes the head ill-formed. In `if p == Point { x: 1 } {` the head is `p == Point`, the first `{` opens the body, `x` starts a statement, and the `:` after it cannot continue that statement, so the diagnostic is reported at the `:`.

```text
if p == Point { x: 1 } { }       // rejected (NX0102): reported at the :, because x: 1 is not a statement
```

A token that the lexer rejected (a malformed token, NX0101) never gets an NX0102 of its own: its NX0101 is its diagnostic, and the parser reads it as one operand, name, type or pattern, or ends the statement or the item at it. After the first syntax error in an item or a statement, the rest of that item or statement produces no further diagnostic: a compiler reports one NX0102 for it, and goes on at the next item or statement.

An NX0101 diagnostic is reported at one place, by case.

| Malformed token | Reported at |
|---|---|
| An unterminated block comment | Its opening `/*` |
| An unterminated string, which is a line break or the end of the file before the closing quote | Its opening quote |
| An unknown string escape | Its backslash |
| A bad digit separator, a number that runs into a letter, a digit or `_`, or `0x` or `0b` with no digits | The first character of the number token |
| Malformed UTF-8 | Its first bad byte |
| A character that starts no token: a control character, a CR without LF, a non-ASCII character outside a comment or string, `&`, `'` or another character listed under punctuation tokens | That character |

When any file of a package has a lexical or syntax error, the checker reports the syntax diagnostics of every file of the package and does no semantic checking of any file of the package. It runs no name, type, ownership, error or constant check on any file, even on a file that has no syntax error. Each file may have several independent syntax diagnostics. Each corpus program has exactly one error, so a program with a syntax error has exactly one diagnostic. See [one diagnostic per program](#one-diagnostic-per-program).

```text
fn size(input: View<u8>) -> usize {
    let n = 1_                          // rejected (NX0101): trailing underscore, reported at the number token
    return input.len + missing          // not reported: the package has a lexical error, so no name is resolved
}
```

### Worked parses of the `Nex.md` examples

The first column names the example. The second says how the grammar derives it. The third lists the points where a rule rather than a production decided the parse. These derivations were done by hand.

| Example | Derivation | Decided by a rule |
|---|---|---|
| `DecodeError` and `payload` | `source_file` is an `enum_decl`, an `NL`, then a `fn_decl`. The enum body has two `enum_case`s with a trailing `,`. The signature is `fn_sig` with one `param`, a `result` and a `throws_clause`. The body has five statements. `if_stmt` has a `cmp_expr` and a `throw_stmt` whose operand is the primary `"." IDENT`. Two `binding_stmt`s follow, one a call on `usize` with an index suffix and one a `subscript` of the form `bound ..`. A second `if_stmt` and a `return_stmt` with a `subscript` of the form `.. bound` end it | `body.len {` is a path then the body (head restriction). `input[1..]` lexes `1`, `..`, `]`, because a float needs a digit after the point. No `NL` after `{`, before `}` or after the enum's commas |
| Tests `empty input` and `empty payload` | `test_decl` with a `STRING_LIT` and a `block`. Statements are `expr_stmt` calls on paths `expect.error` and `expect.equal`, and a `binding_stmt` whose initializer is a call with `?` | `[]` is an empty `array_literal`. `.missing_length` is a primary. `NL` is suppressed inside the call's parentheses |
| `inspect`, rejected and fixed | `fn_decl` with an `edit` parameter, a `binding_stmt` ending in `?`, an `expr_stmt` method call and a `return_stmt` of a member path. Both versions parse | NX0201 is a later-phase rejection. The first version has no syntax error |
| `Counter` and `main` | `const_decl` with `4_096`. `struct_decl` with a `field` and two `method_decl`s, one plain and one with `edit`. `assignment_stmt` with place `count`. `fn_decl` for `main` with no result and `throws(IoError)`. Its body is a `var` `binding_stmt` whose initializer is a `struct_literal`, the call `counter.reset()`, a `let` with `File.open("records.bin")?` and the statement `file.close()?` | The `,` after `count: usize` is a `list_sep`, and the blank line after it adds no `NL`. `edit` is a mode because `fn` follows. The struct literal is outside a head |
| `UserId`, `OrderId`, `Lookup`, `display_code` | One-line `struct_decl`s. `enum_decl` with the payload case `found(UserId)`. `fn_decl` with a `take` parameter and `return_stmt` whose operand is a `match_expr` with three `arm`s. Patterns are `case_pattern`s, one with the argument pattern `_` | `match result {` is a head, so the `{` opens the body, and the lexer marks it as a match body. Each arm ends with a `,`, so the next line gets no `NL` |
| `append_marker` | `fn_decl` with an `edit` parameter and `throws(AllocError)`. Two `expr_stmt`s. The first ends in `?`, the second has the argument `0xFF` | `0xFF` is `hex_int` |
| `min` | `fn_decl` with `generics` of one `generic_param` and two `constraint`s joined by `+`. `if_stmt` with `cmp_expr` `a < b` and a `return_stmt`, then a final `return_stmt` | In an expression `<` is always a comparison. `b {` is the head restriction again |
| `MathError` and `add` | One-line `enum_decl`. `fn_decl` whose `NL` after `)` is accepted before `throws`. Body is an `if_stmt` with a disjunction of two `!=` comparisons, a `throw_stmt`, then a `for_stmt` with a range `0 .. dst.len` and an `assignment_stmt` with place `dst[i]` | The signature `NL` is the parser rule in `fn_sig`. `0..dst.len` lexes `0`, `..`, `dst`, `.`, `len`. `dst.len {` is the head restriction |
| Error section: `match result`, `_ =` | `binding_stmt`, an `expr_stmt` that is a `match_expr` with two arms, and a `discard_stmt` | Arms are separated by `NL`. The second arm starts with `.`, and rule 5 does not suppress `NL` because the innermost bracket is a match body |
| `select_field` | `fn_sig` with two `param`s, `NL` then `result` with a `from_clause`, then `throws_clause` | The `NL` before `->` is the parser rule. `from input` has no `NL` inside it |
| Modules and `main` in the reference | `import_decl` with an `import_list`, with an alias and as a `pub import`. A `pub fn` with `return 1`. A `main` calling `print(rec.version())` | The path stops before `.{`. `pub import version.{version}` is an item, not a statement |
| `load() catch fallback`, `fetch()?.decode()?`, `send(connect()?, read_message()?)?` | `expr_stmt` or initializer with `catch_expr` and chained `suffix`es | `catch` at level 5 binds the whole `add_expr` to its left |
| Catalogue snippets: `Config { port: 8080 }`, `[0, ..a]`, `tail[^1]`, `interface Closable`, `struct File: Closable`, `fn finish<T: Closable>` | `struct_literal`; `array_literal` with a spread `element`; a `subscript` that is one `bound` with `^`; `interface_decl` with a `method_sig`; `struct_decl` with a `conformance`; `fn_decl` with `generics` | `[0, ..a]` is an array literal because it starts a primary. `tail[^1]` is an index because it follows one |

Rules that exist because an example needed them. Each was found while deriving these examples, when the plain productions could not parse them:

- `if count > body.len {`, `match result {` and `for i in 0..dst.len {` all read as a path followed by a struct literal. The head restriction was added.
- `-> View<u8> from input throws(...)` and `throws(MathError) {` start continuation lines. `fn_sig` now accepts an `NL` before `->` and before `throws` (ADR 0005).
- `type Bytes = View<u8>` ends a line with `>`. If `>` counted as a continuation token, the next item would join this one. `>` is not on the list (ADR 0005).
- `display_code` writes a comma after each arm and the error-section example does not. `list_sep` accepts both.
- `.missing => 1` begins a match arm, and `.len` begins a chained call. Rule 5 distinguishes them by the innermost bracket.
- `read`, `edit` and `take` are also method names (`option.take()`). They became contextual words, not keywords.
- Generic closers in `Option<View<u8>>` would lex as `>>`. The lexer has no such token.

### Left recursion and precedence

No production is left-recursive. The binary levels are loops, `lower { op lower }`, and `postfix_expr` is `primary { suffix }`, so no production reaches itself without consuming a token. Precedence comes from the nesting of the levels. A Pratt parser in slice 3 can implement the same levels with the binding powers in the table, with the loops as left-associative infix operators. `cmp_expr` takes one optional operator, so a second comparison is a syntax error.

### Labels at a glance

| Label | Productions |
|---|---|
| Core | Everything not listed below, including bindings, functions, structs, enums, `type`, `match`, `?`, `throws`, `_ =`, tests, interfaces with declared conformance, array types and literals |
| Prototype | `from_clause`, `generics`, `generic_param` and `constraint`, the `subscript` range form, `bound` with `^`, the spread `element`, `fn_body` with `=>`, `impl_decl`, `attribute` and `attr_arg` |
| Draft | Choices this grammar makes where no document fixes the spelling. They include digit-separator placement, the whitespace and escape sets, comparison non-associativity, `catch` and its capture, imports, the head restriction, the `for _` binding and the restriction of expression statements |

## Appendix: Stub declarations the corpus assumes

**Draft.** A corpus program may rely on the names below and on no other library name. Every stub is **provisional**. The library slices (slice 12 onward) define the real declarations, and when they differ, this appendix and the corpus change together. Nothing here has been parsed or checked. A bodiless `fn` is a syntax error outside an `interface` (see [functions and methods](#functions-and-methods)), and the grammar has no generic interfaces, so most stubs cannot be written as source. The appendix has two parts. The [parseable declarations](#parseable-declarations) are Nex source that the grammar accepts. The [described signatures](#described-signatures) use a notation that is *described, not parsed*.

### Names usable without an import

**Draft.** A program may use these names with no `import`.

- **Types.** `bool`, `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `isize`, `usize`, `f32`, `f64`, `void`, `str`, `String`, `View`, `ViewMut`, `Vec`, `Allocator`, `Option`, `Result` and `AllocError`.
- **Constraints.** `Copy` and `Ordered`.
- **Functions.** `print`, `assert` and [`replace`](#replace).
- **Cases.** `.some`, `.none`, `.ok` and `.err`, where the expected type is known.
- **`expect`.** Inside a `test` block only. The test runner supplies it.

**Decided, not implemented (ADR 0021).** `Discard` joins `Copy` and `Ordered` as a constraint, none of the three can be redeclared, and `assert` takes an optional message.

`File` and `IoError` are not in the prelude. A program writes `import std.fs.{File, IoError}` first, as the [main function](#the-main-function) example does. The other files of the program are modules and need an import too. `std` is the standard library, which every program can import. `Vec` and `AllocError` belong to the `alloc` layer and are visible to a hosted program. `print` belongs to `std` and is in the prelude because the reference examples call it with no import. No other name is available. In particular `Box`, `HashMap`, `Rc` and any formatting function are outside the corpus. `DecodeError` and `payload`, which the examples use, are not library names. Each program that uses them declares them, as the [typed errors](#typed-errors) section does.

```nex
import std.fs.{File, IoError}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

```text
fn main() throws(IoError) {             // rejected: IoError is not in scope. It needs an import
    let file = File.open("records.bin")?
    file.close()?
}
```

### Parseable declarations

**Draft.** The prelude holds these two enums. They show the shape of `Option` and `Result` in source form and are not for copying into a program, which would declare new types with the same names. `ok(T)` is written `.ok()` when `T` is `void`.

```nex
enum Option<T> {
    some(T),
    none,
}

enum Result<T, E> {
    ok(T),
    err(E),
}
```

### Described signatures

**Draft.** Each line below is a signature. `name: type` is a read-only member that is written with no parentheses, as in `input.len`. A line with `fn` is a method with an implicit receiver, `edit fn` and `take fn` give the receiver mode, and `static fn` has no receiver. `v[i]` and `v[a..b]` describe the index and range forms. The notation is not Nex source.

```text
View<T>                  Copy. A read-only range. Owns no elements
    len: usize
    v[i] -> T            i is a usize and T is Copy. Traps when i >= len
    v[a..b], v[a..], v[..b], v[..] -> View<T>     Same origin as v. Traps unless a <= b <= len
    fn get(i: usize) -> Option<T>                 T is Copy. .none when i >= len. Never traps

ViewMut<T>               Not Copy. An exclusive range over a mutable owner
    len: usize
    w[i] -> T            Readable when T is Copy. Assignable, as in w[i] = x. Traps when i >= len

str                      Copy. Borrowed UTF-8 text. A string literal is static data
    len: usize                                 The number of bytes
    fn bytes() -> View<u8> from self

[T; n]                   Not Copy. Inline elements. Has the members len, v[i], the range forms and
                         get of View<T>, and len is the constant n

Vec<T>                Not Copy. Owns growable storage and has cleanup
    static fn new() -> Vec<T>                                 new_in(Allocator.heap()). No request
    static fn new_in(mem: Allocator) -> Vec<T>                No request. Keeps mem
    fn allocator() -> Allocator                               The provider of the Vec. Leaves no loan
    len: usize
    b[i], b[a..b], b[a..], b[..b], b[..]                      As for View<T>. A range form gives a View<T> with origin b
    fn get(i: usize) -> Option<T>                             As for View<T>. T is Copy. .none when i >= len
    edit fn clear()                                           Logically empties b. Invalidates views, so it is an edit use
    edit fn reserve(additional: usize) throws(AllocError) Space for additional more elements. b is intact on failure
    edit fn push_reserved(take value: T)                      Uses spare capacity. Traps when there is none
    edit fn push(take value: T) throws(AllocError)        reserve(1) then push_reserved(value). Consumes value even on failure
    edit fn insert(i: usize, take value: T) throws(AllocError)   Before the element at i; i == len appends. Traps when i > len. Consumes value even on failure
    edit fn remove(i: usize) -> T                             Takes out the element at i and keeps the order. Traps when i >= len
    edit fn extend(values: View<T>) throws(AllocError)        T is Copy. Appends a copy of each element. A Vec or an array is accepted. b is intact on failure
    edit fn pop() -> Option<T>                                Takes out the last element, or .none
    fn clone(mem: Allocator) -> Vec<T> throws(AllocError)     T is Copy. A new Vec through mem with the same elements
    Conversion: a Vec<T> is accepted for a View<T> parameter, as a read use.
    It is accepted for a ViewMut<T> parameter when it is a mutable place, as an edit use

String                   Not Copy. Owns UTF-8 text. It has no members in the corpus

Allocator                Copy. Names where the storage of an owner comes from. Owns nothing
    static fn heap() -> Allocator              The heap of the process

File                     Not Copy. Owns an open file and has cleanup
    static fn open(path: str) -> File throws(IoError)
    take fn close() throws(IoError)                           Consumes the file on success and on failure

IoError, AllocError      Payload-free enums, so Copy. The corpus never names a case and matches them with _

Copy, Ordered            Constraint names. See the rules Copy types and Ordered and Copy constraints

Option<T>, Result<T, E>  The enums above. T and E are the payload types. E holds no view (Error types hold no views)

expect                   A test block only
    expect.error(actual: Result<T, E>, expected: E)   Handles a raw result. Records a failure unless actual is .err(expected)
    expect.equal(actual: T, expected: T)              T is an integer type or bool. Records a failure when they differ

print(value)             Reads one value of any integer type, bool, str or a payload-free enum and writes it. Returns void. Any other argument type is outside the corpus
assert(condition: bool)  Traps when the condition is false

replace(edit place: T, take fresh: T) -> T    Moves fresh into the place and returns the old value. See Replace
```

Every view a stub returns has the origin its note gives. `get` returns a plain element (in an `Option`), and `fn bytes() -> View<u8> from self` returns a view of the receiver. The rules for `Copy` and `Ordered` are in [copy types](#copy-types) and [Ordered and Copy constraints](#ordered-and-copy-constraints). `push`, `push_reserved` and `insert` take their value with `take`. The value is consumed even when `push` fails, and a non-`Copy` element is cleaned up exactly once (see [take arguments of failing calls](#take-arguments-of-failing-calls)). A call that none of these stubs describes is outside the corpus.
