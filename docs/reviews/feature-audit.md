# Feature audit

23 December 2026. Every feature of the catalogue and reference, judged against thirteen questions. **Verdicts are recommendations; nothing here changes an accepted decision.**

## The questions

1. What real program is awkward or impossible without it?
2. Is it needed daily or rarely?
3. Can a library or an existing feature do it?
4. Can you still see who owns the data, what can change and what work a call does?
5. Does it create a second way to do something?
6. Can a newcomer read it?
7. Are mistakes caught at compile time?
8. What does it add to the borrowing rules?
9. What does it do to speed, memory, code size and compile time? Measured, not assumed.
10. How does it interact with other features?
11. Are its error messages understandable?
12. Can it be added later without breaking code? If so, wait.
13. If it is wrong, can it be removed?

**Limits.** No code is generated yet, so question 9 is unmeasured for every language feature. "Keep" means no problem was found, not that it is proven. Four reviewers read the documents and checker source. Spot checks: `&` and `while` are syntax errors in a 19 December build of `nex check`; narrowing and `let x = 5` are rejected by the reference's own text (reference.md:2363, 2377). Other claims are unverified.

## Decide first: cheap now, breaking later

| Item | Problem | Proposal | Questions |
|---|---|---|---|
| Changes invisible at the call | `scan(packet, report)` does not show what changes | `scan(packet, edit report)`; run the planned reader study first | 4, 12 |
| Bare fields in methods | Adding a field can silently change what a name means, and writes look local | Require `self.` (reverses ADR 0003) | 4, 10 |
| `while`, `break`, `continue` | "Until empty" cannot be written; the words are not reserved | Add them, and reserve now | 1, 12 |
| `match` typos | `missing =>` instead of `.missing` catches everything and compiles | Reject unreachable arms and bindings named like a case | 7, 12 |
| `catch` precedence | `n + load() catch 0` reads as `(n + load()) catch 0`, always a type error | Bind `catch` tighter | 6, 11 |
| Two failure signatures | `-> Result<T, E>` and `throws(E)` mean the same but change which bodies are legal | Keep `throws` in signatures | 5 |
| Field defaults | A default may call a function: a hidden call | Constants only | 4 |
| Constant failures | `let x: u8 = 200 + 100` compiles and then traps | Reject | 7, 12 |
| Origin inference | A private field can make another package's signature fail | Infer from fewer types; require `from` otherwise | 12 |
| Package visibility | No package-only fields or methods | Decide before packages ship | 4, 12 |
| `^n` indexing | Repeats `len - n` and adds grammar | Cut | 5 |

## Owner decisions

Decided on 23 December 2026. Each still needs an ADR, a reference change and checker work.

1. **`edit` is required at the call site** for an argument the callee can change. Nothing is written for reading, for a method receiver or for `take`.
2. **Fields stay bare in methods, and a clash is an error.** A name that could be both a field and something outside the method is rejected, with `self.name` or a rename as the fix.
3. **One loop keyword.** `for i in 0..n`, `for x in items`, `for condition { }` and `for { }`, with `break` and `continue`. There is no `while` or `loop`. Only `break` and `continue` need reserving. Still to check against the grammar; labelled `break` and `break` with a value are left out.
4. **Only `_` catches everything in `match`.** A bare name as an arm is an error, an arm that can never run is an error, and a binding inside a case may not be spelled like one of that payload's cases.
5. **Only `throws` declares a failing function.** `-> Result<T, E>` in a signature is an error. `Result` stays as a type for bindings, fields and generics.
6. **`catch` next to an operator needs parentheses.** `base + load() catch 0` is an error; write `base + (load() catch 0)`. This amends ADR 0007.
7. **Field defaults are constants.** A default cannot call a function, so building a struct does no hidden work.
8. **Certain failures are compile errors.** Where literals and constants alone show that an operation must overflow, divide by zero or index out of bounds, it is rejected, in `let` as in `const`. For this check only, a `let` initialized by a constant expression counts as that value; it does not become a `const`. `var`, parameters and function results never count.
9. **A borrowed result is inferred only from parameters that visibly hold data:** views, arrays, `Buffer`, `String` and the receiver. Borrowing from any other struct parameter needs `from`. This tightens ADR 0006, so a private field cannot change a signature's meaning.
10. **Package-level visibility waits.** Fields and methods stay private to a file or `pub`. Adding a package level later breaks nothing, so it waits for a program that needs it. Functions and types already have this level through `lib.nex`, which the table above overlooked.
11. **`^n` indexing stays.** A later binary exclusive-or `^` would not clash with the prefix form.
12. **`match` states what its bindings get.** `match x` lends each payload, `match edit x` lends it for changes, and `match take x` moves it out and consumes `x`. Matching a temporary gives the values themselves. `Copy` payloads are copied. A per-binding form can be added later. The `Pool` document's `.some(edit x)` changes to `match edit`.
13. **A single field may be moved out of a struct the function owns.** The moved field is unusable and the struct cannot be used as a whole until the field is assigned again, which needs a `var`. Other fields stay usable. Borrowed structs, array and buffer elements, and types with a user cleanup hook do not allow it. A field moved on one continuing branch is moved after the merge. This changes a Core rule that forbids it "initially"; move state becomes per field.
14. **Conversions and bit operations follow the operator reference** on `codex/operator-reference`: `T(x)` for lossless conversions, `T.checked`, `T.truncating` and `F.nearest`; `&`, `|`, `^`, complement and shifts with parentheses where they mix; `checked_`, `wrapping_` and `saturating_` methods. `overflowing_*` is dropped. Float to integer stays rejected until rounding, NaN and range are decided.
15. **`Self` in interfaces, and user types can be `Ordered`,** by `@derive(Ordered)`, which compares fields in order, or a written `compare(other)` returning `Order`. `<` and the other comparisons work on them and in generic code. `f32` and `f64` stay unordered.
16. **A struct is `Copy` only with `@derive(Copy)`,** and only when every field is `Copy`.
17. **A `drop { }` block is the cleanup hook,** as designed on `codex/resource-management`. It cannot be called, returns nothing and cannot fail; it runs before the fields are cleaned in reverse order. A type with `drop` cannot be `Copy` or have single fields moved out. Still open: how a consuming `close()` stops `drop` from running again.
18. **The C boundary uses views on export and pointers elsewhere.** An `@export(C)` function may take `View<T>` and `ViewMut<T>`; the compiler writes them as pointer and length in a C header, and rejects types C cannot express. `Ptr<T>` and `PtrMut<T>` with `unsafe { }` and `unsafe fn` cover the rest. C functions are declared by hand with `@extern(C)`; reading C headers can come later. Still open: traps inside a C host, callbacks, and the checks on views built from C input. Needs its own design and ADR.
19. **Different named fields do not conflict within a function.** `append(edit out, scratch)` is allowed; the same field, array elements and `self` with one of its fields still conflict. Signatures are unchanged, so a method call still borrows what its signature says. This reopens the whole-owner rule in an accepted ADR.
20. **A `ViewMut` can be lent as a `View`.** The `ViewMut` cannot be written while the read-only window or anything from it is in use.
21. **`let p = items[i]` borrows a non-`Copy` element,** and `let edit p` borrows it for changes. The container cannot change while the borrow is in use. A `Copy` element is still copied by a plain `let`. Returning a borrowed element from a function is not covered.
22. **`[value; count]` repeats a `Copy` value** that is evaluated once, with a count known while compiling; very large arrays are rejected. Number suffixes are not added now and can be later.
23. **An integer literal with nothing else to type it is an `i64`, a float literal an `f64`,** so `let x = 5` is accepted. The type never depends on the size of the value. This changes a Draft rule in the reference.
24. **A generic that throws a value away declares `T: Discard`.** `Discard` means the argument is not a `Result`. Without it, dropping a `T` is an error in the body, so callers are checked from the signature alone.
25. **`Copy`, `Ordered` and `Discard` cannot be redeclared.** A declaration with one of these names is an error. This reverses the shadowing ruling in ADR 0014.
26. **A freestanding mode waits.** Every program is hosted for now. Adding the mode later breaks nothing.
27. **Attributes have a fixed place and argument,** and anything else is an error, as is a repeat. `@repr(C)`: struct or enum. `@derive(Copy | Ordered)`: struct or enum. `@export(C)`: a non-generic `pub fn` with a body and C types only. `@extern(C)`: a top-level `fn` without a body; it replaces the `@import(C)` of ruling 18, since `import` is a keyword.
28. **Assertion messages and raw strings are added.** `assert` and `comptime assert` take an optional string literal message, with no interpolation. `r"..."` is a one-line string with no escapes. `"""` opens a raw multiline string: the text starts on the next line, the closing `"""` sits on its own line, its indentation is removed from every line, a less indented line is an error, and the first and last line breaks are not part of the text. Neither combines with `f"..."` yet.
29. **NX0305 advises renaming the module.** Manifest aliases wait for the dependency design.
30. **Cut: written `read`, `init` constructors and named arguments, the `struct Point(x: f32)` form, `=>` function bodies and computed properties.** `len` stays a field-like read, `packet.len`, because it is a stored value.
31. **Cut: extension methods and uniform calls, `...values`, `option.take()` and looping over an `Option`.**
32. **Cut: `take` on a view, structs that hold views but stay local, and `impl` for one exact generic instance.** Returnable view structs need their own design later.
33. **Cut from the catalogue: actors and green threads, hazard pointers and RCU, region isolation, `NativeVec`, splicing, `comptime fn`, compile-time predicates, `nameof` and `typeof`, `PartialOrder`, duration suffixes, and calendar and timezones.** `with_lock`, channels and `@requires` stay, as their designs have them.
34. **A written file that is dropped unclosed on success is an error.** It applies when a function writes to a `File` it owns and lets it go on a successful path without `close()`. Read-only use, early exits by `?` or `throw`, and a file that is returned, passed on or stored are not reported. `_ = file.close()` ignores the failure on purpose.
35. **A struct may declare several interfaces (`struct S: A + B`), `match` accepts literal patterns, and module-level values are `const` only.**
36. **Three surprising rules are fixed.** A `ViewMut` parameter without `edit` is rejected at the signature; named constant arrays are static data; and whether a generic call type-checks does not depend on the order of its arguments.
37. **`@derive(Key)` replaces separate `Eq` and `Hash` for map keys; `impl I for S` is only for a type declared elsewhere; `try_clone` stays on `Buffer`, `String` and `Map` when their elements can be cloned.** `Key` joins `Copy` and `Ordered` in the `@derive` list of ruling 27.
38. **The delayed features wait,** and each can be added without breaking code. **Closures are the first thing to design once borrowing works,** since `with_lock` needs them.
39. **A skipped linked directory is warned about; files in `tests/` and `benches/` import the package as an outside user does; `nex fmt` and `nex lsp` move earlier; the manifest `source` key is removed,** so sources live in `src/`.
40. **`drop` always runs, exactly once for every value.** A `take fn close()` that releases a resource itself marks it released, for example by zeroing the handle, and `drop` checks that. There is no word that switches `drop` off.
41. **Floats convert to integers by name.** `T.checked(f)` gives `.none` for a fraction, a value out of range, an infinity or NaN. `T.saturating(f)` drops the fraction, stops at the limits and gives 0 for NaN. Rounding is written first, as in `u32.checked(f.round())`. `f32.nearest(x)` narrows `f64`.
42. **A trap ends the process, inside a C host too,** after a hook that the host may set for logging. Nothing unwinds across the C boundary.
43. **C callbacks are added now,** as a C function pointer type, written `CFn(A, B) -> R` for the moment. Only top-level functions can be passed, never closures. A top-level, non-generic function with C types and no `throws` can be passed without a marker; extra data goes through `PtrMut<u8>`; `Option<CFn(..)>` is the nullable form; calling a received `CFn` needs `unsafe`.
44. **`Map` is the still-split design:** dense `keys` and `values` with insertion order, a position index, a 64-bit AES-based keyed hash with SipHash where AES is missing, no stored hash for integer keys, and growth in place for large maps. Where `String` keys keep a hash it has 64 bits.
45. **The C function pointer type is spelled `CFn(A, B) -> R`.** `fn(..)` stays free for Nex function values.
46. **Optional parameters are named, with constant defaults.** `fn open(path: str, mode: Mode = .read)`; a call leaves the argument out or writes `mode: .append`. Required arguments are never named. This reverses the named-argument part of ruling 30 and takes default parameters out of the delayed list of ruling 38.
47. **`nex size` and waiting for a thread in its destructor are cut; `@no_trap` is delayed; `File.open` stays callable anywhere,** with no passed-in I/O capability.

Where these differ from the tables and verdict lists here, the decisions win.

## Missing, and blocking real programs

| Gap | Effect |
|---|---|
| Owned payloads cannot be taken out of an enum or `Option` | `pop`, recursive `Box` trees and owned state are write-only |
| No taking a struct apart | An owned field can never be moved out |
| No narrowing or float conversions | An encoder cannot write a length byte |
| No bit operations | No flags, hashes or packed headers |
| No `Self` in interfaces | `compare(other)` cannot be declared, so user types cannot be sorted |
| No `@derive(Copy)` | Every struct moves, including a one-number ID |
| No cleanup hook | A C handle or socket cannot be wrapped safely |
| No raw pointers or `unsafe` syntax | The first goal, a decoder callable from C, cannot be written |
| Two fields in one call conflict | `append(out, scratch)` inside a method is rejected |
| A `ViewMut` cannot be read as a `View` | A filled output cannot be passed to a reader |
| No borrow of one element | Repeated `items[i].x` |
| No repeat array literal | A 4,096-byte scratch array must be written out |

## Specification holes

- Signed `minimum / -1` and `%` are unspecified.
- Float division by zero is unclear.
- `@export(C)` is accepted on a function with no C signature, such as one taking a `View`. Placement and arguments of attributes are unspecified.
- A generic call can be rejected because of the callee's body, so editing a body can break callers.
- The catalogue's `Closable` example consumes a field, which the rules reject.
- A user interface named `Copy` silently replaces the built-in one.
- `print` and `Buffer` are in the prelude, but `core` promises no heap or system.
- NX0305 advises a manifest alias that the manifest cannot express.
- The catalogue calls raw strings and assertion messages Core; the grammar has neither.
- `README`-level text still says there is no working compiler.

## Corrections to recent proposals

- `show` in the text design must be a declared interface; matching by method name contradicts how conformance works.
- Closure syntax in Nex is `x => ...`, not `|x|`.
- `while` affects the Deque, PriorityQueue and text designs.
- `PriorityQueue<…, A = Heap>` and the others need default type parameters, which the grammar lacks.

## Verdict for every feature

### Modules, packages, tools

**Keep:** file as module; imports, lists and `as`; no wildcards or argument-dependent lookup; `pub import`; import cycles rejected (risky); ambiguous-root error; no import-time code; libraries without `main`; three `main` forms; `nex.toml` subset and `name`; standalone files; no dependency build scripts; `core`, `alloc`, `std`; borrowed and owned paths; `check`, `--json`, `--emit`; `build`, `run`, `test`, `new`; `--timings`, `--emit=ir/asm`; debug and release with equal meaning; `throws` as contract; `assert`; `comptime assert`; unsafe-site report; automatic vectorization.

**Change:** file-private visibility (no package level); signatures naming unimportable types; `lib.nex` required for imported packages; linked directories skipped silently; `tests/` and `benches/` folders have no import rule; hosted prelude against `core`; freestanding selector and trap hook; ambient `File.open` against passed-in I/O; `unsafe` earlier, one block form; `@export(C)`, `@repr(C)`; importing C functions needs a declaration; `@no_trap` needs a fixed proof list; `fmt` and `lsp` earlier; adoption test 3 depends on lazy pipelines.

**Cut:** manifest `source` key; `src/` without a manifest; join in a destructor; `with_lock`; barriers, latches and semaphores from `std`; region isolation; sender/receiver; actors and green threads; hazard pointers and RCU; `NativeVec`; `@requires`/`@ensures` as a language form; splicing; `nex size` as a command.

**Defer:** manifest aliases; lock file; registry; scoped workers; stop tokens; mutex, reader/writer lock; thread-local storage; atomics; async and executors; parallel algorithms; C system-header import; callbacks, variadics, unwinding, C++ classes; `offsetof`; zero-sized types; inline assembly; fixed-lane SIMD; reflection; `comptime for`; `explain`, `bench`, `doc`, `add`, `update`; size mode, LTO, PGO.

Owned worker transfer with a mandatory join, and the transferability check, are kept but not for now.

### Calls, types, control flow, errors

**Keep:** comments; newline statements; commas or newlines; naming; `let`, `var`, `const`; local inference; written parameter and result types; nested shadowing only; `_ =`; `bool` without truthiness; fixed-width integers; `f32`, `f64`; `void`; widening; integer and float literals; string literals; type aliases; nominal structs; no by-value recursion; field literals; staged builders; enums with payloads; `.case`; default `read`; `static fn`; no overloading; left-to-right evaluation; direct initialization; overflow traps; comparisons; boolean operators; compound assignment; checked indexing; assignment as statement; blocks; `if` without a value; `for` over ranges; `return`; exhaustive `match`; nested patterns; `Option`; `Result`; `throw`; `?` on `Result` (risky); `catch |err|`; must-handle; `edit` and `take` in signatures (risky until loans exist).

**Change:** `let x = 5` rejected; conversions; wrapping and checked operations are undefined; constant failures; `==` on plain enums; bit operators; call-site `edit`; bare fields; field defaults; loops; bare-name catch-all; unreachable arms; owned payload binding; literal patterns, so `match` can give conditional values; `catch` precedence; `@derive(Copy)`.

**Cut:** written `read`; `init` and named arguments; `struct Point(x: f32)`; `=>` function bodies; computed properties; custom operators, implicit conversions, conditional assignment; `-> Result` in signatures.

**Defer:** assert messages; unused warnings; raw strings; character literals and suffixes; default parameters; `for item in items`; or-patterns and guards; `if let` and destructuring patterns; tuples; `?` on `Option`; `map_error`.

### Ownership, borrowing, memory, collections

**Keep:** single owner and cleanup; `read` default; `take`; receiver modes; mutable-place rule; implicit moves; move states; `Copy` rules; arrays never `Copy`; cleanup order and conditional cleanup; `take` consumed on failure; call and nested-call exclusivity; last-use borrow end; `View`, `ViewMut`, `str`; owner-to-view conversion; half-open slices; spreads; `from`; errors hold no views; static literals; origins through `Option` and `Result`; views as variadics; `Buffer`; borrowed map lookup; `replace`; counting allocators; `repr`, `sizeof`, `alignof`, `@align`; narrow `unsafe`. **Risky:** `edit` parameters; temporaries living to the statement's end; no views as elements or type arguments, which also blocks token lists and iterators.

**Change:** read-mode `ViewMut`; `try_clone` (documents disagree); partial moves; owned payloads; silent missing `close` (warn); a cleanup hook rather than `defer`; whole-owner conflicts; `ViewMut` to `View`; origin inference; named constant arrays as temporaries; destructuring; `Box` spelling and reading; one allocator design.

**Cut:** written `read`; `take` of a view; `^n`; local-only view holders; `...values`; `Option` as iterator; `option.take()`.

**Defer:** unused-value diagnostics; writable parts and `split_at_mut`; `from a, b`; `if let`; list patterns; `FixedBuffer<T, n>`; iterators; multidimensional views; `get_or_insert_with`; pools and segmented storage; `swap`; arenas; `Rc`, `Arc`, `Weak`; `offsetof`; zero-sized sharing.

**Conflicts with this session's proposals:** `FixedBuffer`, `Pool`, iterators and writable parts are judged "defer" here because value generics or new borrow rules do not exist yet.

### Generics, interfaces, closures, text, numbers, compile time

**Keep:** generic functions, structs and enums; checking bodies once; multiple constraints; `Copy` constraint; view ban on type arguments (risky); monomorphization, instance listing and limit; declared conformance; modes and `throws` in signatures; static methods; conformance privacy; one implementation per pair; `str`, `String`, bytes; validation at the boundary; `parse`; `format_into`; owned `format`; fixed-width integers and literals; no implicit conversion; contextual literals; overflow traps; named overflow operations; bit casts, endian and rotates; total `compare`; `const`; `comptime assert`; aliases; wrapper types; layout queries; `@derive(Copy)`, derived `Ordered`; unknown attributes rejected; `assert`; `test` blocks and `expect`.

**Change:** type inference depending on argument order; `Ordered` closed to users; `Result` conditions through `T` (reject them flatly); `struct S: I` limited to one; `impl` only for external types; add `Self`; capture lists for `edit` and `take` only; `f"..."` with a declared `Show`; narrowing and bit operations; unannotated literals; constant failures; enum equality; static initialization meaning `const` only; attribute rules; `Eq` and `Hash` against `Key`.

**Cut:** shadowing `Copy`/`Ordered`; compile-time predicates; `impl` for one exact instance; resolving conflicting defaults; extension methods; argument-dependent lookup; argument `impl I`; initialized captures; default or generic lambdas; `overflowing_add`; `PartialOrder`; duration suffixes; calendar and timezone; `comptime fn`; splicing; `nameof`, `typeof`; boolean expectation forms.

**Defer:** explicit type arguments; value generics; shared generic code; `where`; generic interfaces; associated types and constants; default methods; opaque `impl`; `dyn` and `Box<dyn>`; closures and their permissions; raw strings; `parse_prefix`; `Duration`, clocks; math helpers; assertion messages; compile-time calls and blocks; `comptime if`; reflection; `@must_use`, deprecation and inline attributes; `Debug`, `Default`, serialization derives; contracts; `expect.approx`; `SourceLocation`.

## Suggested order

1. The breaking decisions in the first table.
2. Owned payloads and destructuring, finished together with loans.
3. Conversions, bit operations, `while`.
4. `Self`, then `@derive(Copy)` and `Ordered`.
5. The `unsafe` and C boundary, before the decoder milestone.
6. Closures, as a proposal of their own.
7. Concurrency, after borrowing is finished.
