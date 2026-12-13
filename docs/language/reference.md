# Nex language reference

Draft 0.2 · 13 December 2026 · Language design

Nex compiles typed, ownership-checked programs to native code. Begin with [a small program](#the-main-function) or look up a rule below. **Core** describes chosen semantics. **Draft** details are proposed for the first grammar and conformance tests. **Later** marks future work. No working Nex compiler is assumed.

[Overview](../../Nex.md) · [Feature decisions](features.md) · [ADR 0003](../decisions/0003-language-surface.md)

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
| [As-if rule](#as-if-rule) | Observable behavior, evaluation order and optimization |
| [Undefined behavior](#undefined-behavior) | Rejection, recoverable failure, traps and foreign obligations |
| [Memory](#memory) · [Multithreading](#multithreading) | Allocation, aliasing and thread transfer |
| [Character sets and encodings](#character-sets-and-encodings) | UTF-8, bytes and source locations |
| [Phases of translation](#phases-of-translation) | From source files to checked native programs |
| [The main function](#the-main-function) | Entry points, error reporting and exit status |
| [Modules](#modules) | Files, imports, visibility and re-exports |
| [Contracts](#contracts) | Preconditions, assertions and typed failure |
| [Splice specifiers](#splice-specifiers) | Why Nex has no direct equivalent and what could replace it |

Also see [typed errors](#typed-errors), [tests and diagnostics](#tests-and-diagnostics) and the [grammar](#grammar).

## Comments

**Draft.** A line comment begins with `//` and ends before the next newline or at end of file. A block comment starts at `/*` and ends at its matching `*/`. Allow nesting so temporarily commenting out a block works. An unterminated comment points to its opening delimiter. Treat comments as token separators and preserve line boundaries for diagnostics.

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

**Draft.** Prefer the longest valid token. Treat the closing angle brackets of nested generic types contextually. A newline ends a complete statement outside continuation contexts. Continue inside call arguments and array literals, after an unfinished operator other than `>`, before a chained dot and before `->` or `throws` in a declaration header. A closing brace or end of file may finish a statement. Use one statement per line. The exact rules are in [newlines and statement continuation](#newlines-and-statement-continuation) and [ADR 0005](../decisions/0005-statement-continuation.md).

| Form | Meaning |
|---|---|
| `( )` · `[ ]` · `{ }` | Calls and grouping, arrays and indexing, blocks and named fields |
| `,` · `:` · `;` | Item separator, type or field separator, element/count boundary in `[u8; 16]` |
| `.` | Select a member of a module, type or instance |
| `.get` · `.missing_length` | Enum case inferred from a known expected type |
| `->` · `=>` | Function result type, match arm or proposed expression body |
| `<T>` · `T: A + B` | Type arguments and intersection of constraints |
| `=` · `+=` · `-=` | Initialization or assignment and compound update |
| `+ - * / %` · `== != < <= > >=` | Arithmetic and comparison |
| `!` · `&&` · two vertical bars | Boolean negation, short-circuit conjunction and disjunction |
| `..` · `^1` | Half-open range or slice and proposed from-end indexing |
| `?` · `_` | Propagate failure and discard a value explicitly |
| `@` | Attribute introducer, as in `@repr(C)` |

In `input[1..]` the missing upper bound is the length. With the proposed end-relative syntax, `input[^1]` requires a nonempty input and `^0` is the end boundary. A spread such as `[..a, ..b]` constructs storage and may copy elements. See [collections](features.md#collections-and-views).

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

Parameters are in scope throughout the body. A local enters scope after its initializer. Blocks restrict visibility to their lexical extent. A name in a nested scope may shadow an outer name. Duplicate bindings in the same scope are rejected in the draft. A method may use bare fields and distinguish shadowed ones with `self.field`.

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

### Lifetime

A borrow may end at its last use. Cleanup of an initialized owner occurs in reverse initialization order on scope exit, including early return and propagated failure. Ownership transfer cancels the previous owner's cleanup. Partial initialization cleans up only completed parts. Do not move fields out of a type with custom cleanup in the first subset.

```nex
let bytes = payload(packet)?
let size = bytes.len
packet.clear()
print(size)
```

Assume `packet` grants exclusive access. Moving `print(bytes.len)` after `clear()` instead of saving the size is rejected. A borrowed result inherits one eligible source. With multiple candidates, write `-> View<u8> from input throws(DecodeError)`. Track this dependency through results, options, matches and subslices. A literal backing a view must survive every use of that view. Reject escapes from temporary or local storage that cannot meet that obligation.

## Definitions and uniqueness

**Draft.** A definition introduces a type, function, constant or implementation in its owning module. Use a package identity, module path and declaration name to identify an item. Two functions named `parse` in one module conflict even if their parameters differ in the initial subset. The same name in two modules is valid.

Importing or re-exporting an item creates another binding to the same declaration. It cannot produce a second type or method body. A concrete type and interface pair admits one applicable implementation. Repeated generic instantiations with the same definition and arguments must agree across translation units. Diagnose conflicting native export names separately before linking. Nex source files do not textually include one another.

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

Search the nearest lexical bindings first, then the implicit receiver in a method, then module declarations and explicit imports, then the small prelude. Report conflicting imports at their declarations. A parameter named `count` wins over the field, so use `self.count` when both are needed. A contextual case like `.get` needs a known enum.

### Argument-dependent lookup

**Omitted.** Passing a value of type `images.Image` to `save(image)` never implicitly imports `images.save`. Use `images.save(image)` or explicitly import `save`. This avoids changes to free-function lookup when a dependency adds an unrelated declaration. There is no automatic conversion from a visible free function to an instance method.

## As-if rule

**Core.** The compiler may reorder or remove work only when it preserves the specified observable behavior. This includes I/O, observable cleanup, the first failure or trap reached, and the ordering obligations of future synchronization operations. Optimized and debug builds share the same arithmetic and ownership semantics.

```nex
send(connect()?, read_message()?)?
```

Evaluate arguments and field initializers from left to right. If `connect` fails, skip `read_message`. If the second call fails, release the acquired connection before propagating. Enter `send` only when both operands succeed. Boolean conjunction and disjunction short-circuit.

A bounds check may disappear after a proof of safety. Constructing a fresh packet into its result storage avoids a separate temporary. Returning a named packet can still require relocation. Verify physical costs in generated code.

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

A fixed array owns inline elements. A `Buffer<T>` owns growable storage and carries access to a compatible allocator. A `View<T>` borrows a contiguous range and a `ViewMut<T>` grants exclusive access. Borrow conversion can form a pointer and length without copying elements. Constructing an owned buffer from borrowed elements requires explicit storage and a valid copy or transfer policy.

A live borrowed range blocks invalidating actions on its owner. Use a checked split operation to obtain disjoint exclusive ranges. A scoped allocator must outlive all owners relying on it. The first implementation restricts allocator handles to stable providers. No tracing collector or automatic reference counting is required.

### Multithreading

**Later.** Begin with single-threaded safe code. A worker transfer must prove exclusive ownership, no outstanding conflicting borrows and transferability of reachable resources. A handle tied to its creating thread stays there even if it has exactly one owner.

A future scoped worker must finish before borrowed storage expires. Shared mutation needs a synchronization contract, including visibility, cancellation and cleanup. Atomic orderings, thread-local initialization and a complete concurrent memory model remain open. No concurrent safety result is claimed.

## Character sets and encodings

**Draft.** Read source as UTF-8. Reject malformed sequences at their source byte range. Accept LF and CRLF as line endings and keep raw byte offsets for diagnostics. Derive line and display coordinates from the original source snapshot. Restrict identifiers to the spelling above initially. Comments and strings may contain non-ASCII text.

```nex
let text = "café"
let bytes = text.bytes()
```

A string literal denotes borrowed static UTF-8 text. The final precomposed character occupies two bytes, giving five bytes total. `str` slices must start and end on character boundaries. Bytes are arbitrary, so validating `str.from_utf8(bytes)?` may scan the input. `String` owns the storage. The draft escape set includes `\n`, `\r`, `\t`, `\0`, `\\` and `\"`. Raw multiline strings are a later convenience.

## Phases of translation

1. Read the selected entry point, package metadata and reachable UTF-8 source snapshots.
2. Tokenize and parse declarations, expressions and test items. Retain source ranges.
3. Resolve module paths, names and visibility. Report duplicates and cycles.
4. Type-check signatures and bodies. Resolve access modes, contextual literals and generic requirements. Evaluate required constants with target widths.
5. Build control flow. Track initialization, moved values, borrows and returned origins, including error paths.
6. Lower checked operations, cleanup and results to typed Nex IR. Select reachable specializations and preserve source locations.
7. For native output, verify generated LLVM IR, emit objects and link the selected target. A check-only job stops before code generation.

These are semantic dependencies. The compiler may cache or interleave work when the result agrees with a clean build. See [compiler architecture](../architecture.md).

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

**Draft adapter.** Complete ordinary cleanup first. On error, attempt to write a short static error name to standard error. Reporting failure must not mask status 1. Neither a heap allocation nor exception unwinding is required by this convention. Traps stay fatal. A library requires no entry point. Freestanding startup is target-specific.

## Modules

**Draft.** One source file defines one module. Resolve local dotted paths from the package source root. `src/network/http.nex` maps to `network.http`. `import network.http` binds `http`. A standalone file may act as a target without a manifest. Dependencies are declared separately for package builds.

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
- Diagnose ambiguous roots, name collisions, missing members and import cycles. Resolve a package conflict through a manifest alias. Importing code performs no arbitrary runtime initialization.
- A Nex export does not guarantee a native symbol or foreign layout. Use the proposed `@export(C)` and `@repr(C)` contracts separately.

## Contracts

A signature is a checkable promise about types, permissions and possible failures. The body must obey it on every exit. Declaring `take` permits consuming a value even if the operation fails. A claimed result origin must be valid in each successful branch.

| Tool | Purpose |
|---|---|
| `throws(E)` | A caller can handle an expected failure |
| `assert(condition)` | A violated invariant traps |
| `comptime assert(condition)` | A false condition rejects the build |
| `@requires` and `@ensures` | Later syntax for side-effect-free caller obligations and result guarantees |

Use a typed error for malformed input. An optional or disabled contract may never be the sole protection against invalid memory access. The draft has no general facility to turn an unchecked assertion into an optimizer assumption.

## Splice specifiers

**No direct equivalent.** C++26 can use a reflected entity in source syntax. Nex starts with bounded constant evaluation and ordinary typed declarations. There is no token insertion syntax, textual substitution or arbitrary declaration generator.

```nex
// Later experiment, outside the initial grammar
comptime for field in meta.fields(T) {
    print(field.name)
}
```

Read-only inspection could expose public metadata. Expansion would type-check each generated operation, preserve privacy and record dependencies on the inspected definitions. Limit generated work and identify the originating declaration in diagnostics. Prefer a narrow `@derive(Eq)` before general code generation.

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

An explicit `Result` return type without `throws` uses explicit variants. Never wrap a returned result twice. A non-void success path must provide a value. Each `?` applies to a single call, as in `fetch()?.decode()?`. Initially require identical error types or an explicit mapping. A raw result can be returned, forwarded to a handler or matched. An unused binding does not constitute handling.

```nex
let result = payload(bytes)
match result {
    .ok(data) => print(data.len)
    .err(err) => print(err)
}
_ = save_statistics()
```

`_ = expr` evaluates once and drops the result, including owned payloads. Omitting `_ =` for an ignored result is an error. `_ = save()?` propagates failure and ignores only success. The draft `load() catch fallback` evaluates its fallback only on error. A `catch |err|` block must produce a compatible fallback or exit the enclosing control flow.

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

## Grammar

**Draft.** This is the complete grammar of the first Nex syntax, in two parts. The lexical part turns UTF-8 source into tokens. The syntactic part turns tokens into modules, declarations, statements and expressions. It covers **Core** forms and the **Prototype** forms that the first slices need. **Later** forms keep a reserved word and have no production.

The grammar is hand-written and not machine-checked in slice 1. No parser, grammar tool or compiler has run it on a program, and nothing has tested it for ambiguity, so it can contain mistakes. The slice 3 parser and the conformance corpus are the executable check. The accept and reject lines below are predictions made from the productions by hand, not tool output.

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

Lower-case names are syntactic productions. Upper-case names are either tokens produced by the lexical part (`IDENT`, `INT_LIT`, `FLOAT_LIT`, `STRING_LIT`, `NL`) or single characters (`BOM`, `HT`, `LF`, `CR`). A quoted word in the syntactic part is a keyword or punctuation token. The words `read`, `edit`, `take`, `test` and `assert` are quoted too, but they are `IDENT` tokens whose spelling matters only at the position shown. Everywhere else they are ordinary names, so `option.take()` is a method call.

A production with no label is **Core**. `(* Prototype *)` marks forms that `Nex.md` or the [feature catalogue](features.md) call prototype: the `from` clause, generics and constraints, slices, spreads and from-end bounds, expression bodies, `impl` and attributes. `(* Draft *)` marks a spelling that this grammar proposes because no earlier document fixes it. Where `Nex.md` gives a form no label (`if`, `for`), it is baseline control flow and counts as Core.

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
let a = 1 /* never closed      // error: unterminated comment, reported at the /*
let é = 2                      // error: identifiers are ASCII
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
let _ = 1               // error: _ is a token, not a name. Write _ = expr to discard
let 1st = 2             // error: a number may not run into a letter
let fn = 3              // error: keyword
let async = 4           // error: reserved for later
```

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
1__0                    // error: doubled underscore
1_                      // error: trailing underscore
0b102                   // error: 2 is not a binary digit
0x                      // error: no digits
0x_FF                   // error: underscore before the first digit
10u8                    // error: suffix
30s                     // error: suffix, held for a later duration literal
let x = 1.              // error: 1 then ., then nothing
let y = .5              // error: . then 5
"a\qb"                  // error: unknown escape
'a'                     // error: character literals are not in the grammar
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

`NL` is a token only where none of the rules below suppresses it. Where a rule suppresses it, the same text is whitespace. A block comment that contains a line break counts as a line break at its position, and blank lines and comment-only lines collapse into the one `NL`.

The lexer keeps a stack of open brackets. `(` and `[` push a bracket of their own kind. A `{` pushes a *match body* when a `match` keyword has claimed it, and a plain brace otherwise. Each `match` keyword claims the first later `{` at its own bracket depth that no earlier `match` has claimed and that does not open a `catch` block. A `{` opens a catch block when the token before it is `catch` or the `|` that closes `catch |name|`. So in `match x catch { 0 } {` the first `{` is the catch block and the second is the match body. The head restriction in the statements section guarantees that no struct literal can sit between a `match` and its body brace at the same depth. A closing bracket pops. A line break between two tokens yields one `NL` unless one of these rules applies. Rule 4 is checked before rule 5.

1. There is no `NL` before the first token or after the last token of a file.
2. There is no `NL` while the innermost open bracket is `(` or `[`.
3. There is no `NL` directly after `{` or directly before `}`.
4. There is no `NL` after a continuation token. The continuation tokens are `,` `.` `->` `=>` `=` `:` `from` `catch` `..`, the arithmetic operators `+ - * / %`, the comparisons `== != < <= >=`, `&&`, `||`, and `+= -= *= /= %=`. The comparison `>` is not on the list, because it also closes type argument lists. See [ADR 0005](../decisions/0005-statement-continuation.md).
5. There is no `NL` before a line whose first token is `.` (not `..`), unless the innermost open bracket is a match body. A line that starts with `.` inside a match body begins an arm, unless rule 4 already joined it to the line before.

Every other line break yields an `NL`, and the syntactic part decides where an `NL` is allowed: between statements in a `block`, between items in a `source_file`, in `list_sep`, after an attribute, and before `->` or `throws` in a function header. A line break anywhere else is a syntax error. The continuation list is closed. In particular `else`, `catch`, `from` and `{` cannot start a continuation line. A line cannot start with `>` either, so a type argument list can break after `<` or after a comma, but its closing `>` stays on the line of the last argument.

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

`test` is contextual and is recognised only at the start of an item when a string literal follows. `comptime_assert` is also a statement. It is the only `comptime` form in the grammar. `comptime if`, `comptime for` and `comptime fn` are not in the first grammar.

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
```

#### Structs, enums, interfaces and implementations

```ebnf
struct_decl    = [ "pub" ] "struct" IDENT [ generics ] [ conformance ] struct_body
enum_decl      = [ "pub" ] "enum" IDENT [ generics ] [ conformance ] enum_body
conformance    = ":" path
struct_body    = "{" [ struct_member { list_sep struct_member } [ list_sep ] ] "}"
struct_member  = { attribute [ NL ] } ( field | method_decl )
field          = [ "pub" ] IDENT ":" type [ "=" expr ]
enum_body      = "{" [ enum_case { list_sep enum_case } [ list_sep ] ] "}"
enum_case      = IDENT [ "(" type { "," type } [ "," ] ")" ]
interface_decl = [ "pub" ] "interface" IDENT
                 "{" [ method_sig { list_sep method_sig } [ list_sep ] ] "}"
impl_decl      = "impl" path "for" type
                 "{" [ method_decl { list_sep method_decl } [ list_sep ] ] "}"   (* Prototype *)
list_sep       = "," | NL
```

A struct body lists fields and methods. A field without a default is required in every struct literal. The comma and the line break are interchangeable separators, and one trailing separator is allowed. Several members on one line need commas. Enum cases carry no discriminant syntax and no methods. A payload case lists the payload types in parentheses. `interface` bodies hold method signatures without bodies. `impl` is a separate declaration of conformance. The bodies of `interface` and `impl` use the same separators. Generics on a struct or enum are Prototype.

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
from_clause   = "from" ( IDENT | "self" )                      (* Prototype *)
throws_clause = "throws" "(" type ")"
generics      = "<" generic_param { "," generic_param } [ "," ] ">"     (* Prototype *)
generic_param = IDENT [ ":" constraint { "+" constraint } ]
constraint    = path
```

A parameter without a mode is `read`. The grammar requires a written type on every parameter. `Nex.md` says public parameter types are explicit, which could be read to let private ones omit them. No document shows that, so the grammar does not allow it. A plain method has no modifier and reads its receiver. `edit fn` mutates, `take fn` consumes and `static fn` has no receiver. A free function has no modifier. The result type defaults to `void` when `->` is absent. `throws(E)` follows the result and its origin clause. The signature can continue on the next line before `->` or `throws`, which `Nex.md` does in `select_field` and `add`. That is a parser rule, decided in [ADR 0005](../decisions/0005-statement-continuation.md#resolved-cases). A line cannot start with `from` or `{`. The `from` clause names one parameter or `self`. Its semantic rules are in [ADR 0006](../decisions/0006-origin-clause.md).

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

The origin clause has its own edge cases. These lines show signatures only. A `fn` with no body parses only as an interface member (`method_sig`). Anywhere else it needs a body, so read each line as if it had one. The first block parses and satisfies the origin rules of [ADR 0006](../decisions/0006-origin-clause.md). Each line of the second block parses and is rejected by the origin check, except the one marked syntax error.

```text
fn payload(input: View<u8>) -> View<u8> throws(DecodeError)            // one eligible parameter, inferred
fn select_field(input: View<u8>, edit scratch: Buffer<u8>)
    -> View<u8> from input throws(DecodeError)                         // two eligible, one named
fn first(items: View<u8>) -> Option<View<u8>>                          // the origin covers the view inside Option
fn find(key: usize, table: View<u8>) -> Result<View<u8>, FindError>    // Copy scalar is not eligible, so table is the one
fn head(other: View<u8>) -> View<u8> from self                         // in a method, with a read or edit receiver
fn name(e: DecodeError) -> str                                         // no eligible parameter: accepted only if every return path returns static data
fn edit_head(edit buf: Buffer<u8>) -> ViewMut<u8>                      // a ViewMut result needs an edit origin
```

```text
fn pick(a: View<u8>, b: View<u8>) -> View<u8>                  // origin error: two eligible parameters, no from
fn make(n: usize) -> View<u8>                                  // origin error unless every return path is static data. A view of a local is NX0202
fn f(take p: Buffer<u8>) -> View<u8> from p                    // origin error: a take parameter cannot be an origin
fn g(n: usize) -> View<u8> from n                              // origin error: a scalar has no borrowable storage
fn h(input: View<u8>) -> usize from input                      // origin error: the result borrows nothing
fn w(read src: View<u8>) -> ViewMut<u8> from src               // origin error: a ViewMut result needs an edit origin
fn p(input: View<u8>) -> usize throws(Rest)                    // origin error if Rest holds a View: error types hold no views
fn k(a: View<u8>, b: View<u8>) -> View<u8> from a, b           // syntax error: one name only
fn m(input: View<u8>) -> View<u8> from other                   // origin error: other is not a parameter
fn s() -> View<u8> from self                                   // origin error: a free function has no self
static fn t() -> View<u8> from self { }                        // origin error inside a struct body: a static fn has no self
```

#### Type syntax

```ebnf
type       = named_type | array_type
named_type = path [ type_args ]
type_args  = "<" type { "," type } ">"
array_type = "[" type ";" expr "]"
```

`View<T>`, `ViewMut<T>`, `Buffer<T>`, `Option<T>`, `Result<T, E>` and `void` are library or built-in names, not syntax. `[T; n]` is an inline array whose length is a constant expression. Tuple types have no syntax in any document, so they are not in the first grammar. A type argument list has no form with `>` on its own line, because a line cannot start with `>` (see Newlines).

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
(u8, u8)                         // error: tuples are not in the first grammar
```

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

One statement sits on each line. `if` and `for` are statements only. `match` is an expression and can also stand alone as a statement. `for` takes a half-open integer range. Other iterables are Later. `while` is not in the first grammar. An assignment is a statement and has no value, so `a = b = c` is an error. A `place` must end in a name, a member selection or an index, and the parser rejects anything else, such as `f() = 1`. An expression statement starts with a postfix expression, so `-b` or `+ b` cannot begin one. The checker rejects an expression statement that is not a call, a call followed by `?` or `catch`, or a `match`. A bare `return` is followed by a line break or `}`.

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
match x catch { 0 } {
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
if p == Point { x: 1 } { }       // error: head restriction. Parenthesise the literal
-b                               // error: a statement cannot start with a unary operator
let y = if a { 1 } else { 2 }    // error: if is not an expression
```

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
args           = expr { "," expr } [ "," ]
subscript      = [ bound ] ".." [ bound ] | bound              (* slices are Prototype *)
bound          = [ "^" ] expr                                  (* from-end bounds are Prototype *)
primary        = literal | "self" | "." IDENT | struct_literal | path
               | "(" expr ")" | array_literal | match_expr
literal        = INT_LIT | FLOAT_LIT | STRING_LIT | "true" | "false"
struct_literal = path "{" [ field_init { list_sep field_init } [ list_sep ] ] "}"
field_init     = IDENT ":" expr
array_literal  = "[" [ element { "," element } [ "," ] ] "]"
element        = expr | ".." expr                              (* spreads are Prototype *)
match_expr     = "match" expr "{" [ arm { list_sep arm } [ list_sep ] ] "}"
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
a & b                            // error: no bitwise operators
x as u8                          // error: no cast syntax. Write u8(x)
foo<u8>(x)                       // error: no explicit generic arguments in calls. Parses as comparisons, which do not chain
let r = 1..5                     // error: a range is not a value
let t = (a, b)                   // error: tuples are not in the first grammar
x[1..2..3]                       // error: one .. per subscript
x catch { 0 } + 1                // error: catch sits above +, so its result is not an operand of +. Write (x catch { 0 }) + 1
```

#### Patterns

```ebnf
pattern      = "_" | IDENT | case_pattern
case_pattern = ( "." IDENT | IDENT "." path ) [ "(" [ pattern { "," pattern } [ "," ] ] ")" ]
```

A bare name binds. `_` ignores. A case pattern names an enum case, either contextually (`.ok(data)`) or with its type or module (`Lookup.found(_)`). The last segment is always the case. A payload pattern lists one pattern per payload value. Literal, tuple, struct and list patterns, or-patterns and guards have no spelling in the documents and are not in the first grammar.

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
[first, ..rest]                  // error: list patterns are not in the first grammar
```

#### Attributes

```ebnf
attribute = "@" IDENT [ "(" [ attr_arg { "," attr_arg } [ "," ] ] ")" ]     (* Prototype *)
attr_arg  = path | INT_LIT | STRING_LIT
```

An attribute precedes an item or a struct member. Any attribute name parses. Name resolution decides whether the name exists. The first slices name only `@repr(C)` and `@export(C)`. The catalogue also lists `@align`, `@must_use`, `@derive`, `@deprecated` and `@experimental` as prototypes, and `@requires` and `@ensures` as later.

```nex
@repr(C)
struct Header { length: u8 }

@export(C) pub fn size(input: View<u8>) -> usize {
    return input.len
}
```

```text
@repr(C                          // error: unclosed
repr(C)                          // error: missing @
@[repr(C)]                       // error: no bracket form
@repr(C) let x = 1               // error: attributes precede items and members, not statements
```

#### Rules the productions do not state

1. **Head restriction.** Directly in an `if`, `for` or `match` head, `path {` is the head followed by its body. Inside any `(`, `[` or `{` nested in the head, and everywhere outside a head, `path {` is a struct literal (see Statements).
2. **Contextual words.** `read`, `edit` and `take` are modes when another name or `fn` follows them. `test` starts an item only before a string. `assert` is special only after `comptime`.
3. **Greedy paths.** A `path` takes every `.name` it can. `import` paths stop before `.{`.
4. **Statement forms.** A statement that begins with a postfix expression is an assignment when an assignment operator follows it, and an expression statement otherwise.
5. **Closing angle brackets.** Two `>` close two type argument lists, and `>=` after type arguments is split (see Punctuation).
6. **Newlines.** `NL` tokens come only from the rules in the lexical part.
7. **Unsupported places.** The parser rejects an assignment target that is not a name, a member or an index.

#### Forms the first grammar leaves out

- Tuples and destructuring, `if let`, list patterns, literal, or and guard patterns. The catalogue lists destructuring as a prototype but fixes no spelling beyond the list pattern.
- Explicit generic arguments in calls, value parameters in generic declarations such as `FixedBuffer<T, n>`, and `where` clauses.
- Closures, lazy iterators, `async`, `dyn`, reflection, `unsafe` and `comptime if`, `for` and `fn`. These are Later and appear only in the reserved-word list.
- Named call arguments, declared `init`, default parameters and the `struct Point(x: f32, y: f32)` shorthand.
- Loops other than `for` over a range, and bitwise or shift operators.
- String interpolation, raw multiline strings and character literals. The catalogue calls raw multiline literals Core and the reference calls them a later convenience, and no document gives a spelling, so the first grammar has neither.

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

No production is left-recursive. Each binary level is written as a loop, `lower { op lower }`, and `postfix_expr` is `primary { suffix }`, so no production begins with itself. The only cycles run from `expr` down to `primary` and back through `"(" expr ")"`, `array_literal` or `match_expr`, and each of those starts with a terminal before it re-enters `expr`. `block`, `type`, `pattern` and `statement` recurse the same way, through `{`, `[`, `<` or `(`. Prefix `unary_expr` and `if_stmt` recurse after a terminal, so they are right recursion. Precedence comes from the nesting of the levels. A Pratt parser in slice 3 can implement the same levels with the binding powers in the table. The loops become left-associative infix operators. `cmp_expr` takes one optional operator, so a second comparison is a syntax error.

### Labels at a glance

| Label | Productions |
|---|---|
| Core | Everything not listed below, including bindings, functions, structs, enums, `type`, `match`, `?`, `throws`, `_ =`, tests, interfaces with declared conformance, array types and literals |
| Prototype | `from_clause`, `generics` and `constraint`, the `subscript` range form, `bound` with `^`, the spread `element`, `fn_body` with `=>`, `impl_decl`, `attribute` |
| Draft | Choices this grammar makes where no document fixes the spelling. They include digit-separator placement, the whitespace and escape sets, comparison non-associativity, `catch` and its capture, imports, the head restriction, the `for _` binding and the restriction of expression statements |
