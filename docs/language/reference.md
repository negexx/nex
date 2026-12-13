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

Also see [typed errors](#typed-errors), [tests and diagnostics](#tests-and-diagnostics) and the [draft grammar](#grammar-excerpt).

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

**Draft.** Prefer the longest valid token. Treat the closing angle brackets of nested generic types contextually. A newline ends a complete statement outside continuation contexts. Continue inside call arguments and array literals, after an unfinished operator, before a chained dot and through a declaration awaiting its body. A closing brace or end of file may finish a statement. Use one statement per line.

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

## Grammar excerpt

**Draft.** This excerpt covers the key declaration and call forms. Names such as `type`, `expr`, `block`, `path` and `base` denote productions still to be completed. Newlines in display code allow continuation. This is not a full parser grammar.

```ebnf
binding    = ("let" | "var" | "const") name [":" type] "=" expr
param      = ["read" | "edit" | "take"] name ":" type
function   = ["pub"] ["static" | "read" | "edit" | "take"] "fn" name
             [generics] "(" [params] ")" ["->" type ["from" name]]
             ["throws" "(" type ")"] block
discard    = "_" "=" expr
failure    = "throw" expr
member     = base "." name
enum_case  = "." name
test_item  = "test" string block
import     = ["pub"] "import" path ["as" name | "." "{" selections "}"]
```

Receiver modifiers require a method context. A static method has no implicit instance. The complete grammar, stable diagnostic codes and executable conformance corpus remain work for slice 1.
