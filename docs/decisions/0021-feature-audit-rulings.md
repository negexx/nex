# 0021. Feature audit rulings

- Status: accepted by the owner on 23 December 2026; partly refused by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (rulings 3, 11, 24, 34 and 46 refused; rulings 1 and 21 amended to `mut`, call-site `take`, and `let p = mut items[i]`). Numbered 0021 because the slice 8 work uses 0019 and 0020.
- Date: 2026-12-23
- Amended by [ADR 0058](0058-call-site-take.md): ruling 1, for `take` arguments.

## Context

The [feature audit](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions) ended in 47 decisions by the owner on 23 December 2026. Several reverse rulings in accepted records, so they need one record before the reference rules, the checker and the corpus change. Ruling 9 and ruling 32, and part of ruling 36, are implemented ([ADR 0022](0022-view-cuts.md), [ADR 0023](0023-call-loans.md)). The rest is not. Nothing here is measured.

## Decision

Numbers in the first column are those of the audit. The supporting designs are the [operator reference](../proposals/language/operators.md), [resource management and destructors](../proposals/language/ownership.md), [text](../proposals/api/text/string.md) and [maps](../proposals/api/collections/map.md). A design document binds only as far as a row here says. In the Supersedes column, "the reference" is the [language reference](../reference.md).

### Calls, names and control flow

| # | Ruling | Supersedes |
|---|---|---|
| 1 | `edit` is written at the call site for an argument the callee can change, as in `reset(edit packet)`. Nothing is written for a read argument, a method receiver or a `take` argument | [ADR 0003](0003-language-surface.md), row "Passing an owner": the declared `edit` mode is now also written by the caller. Implicit moves stay. The reference's "The call site writes no marker" |
| 2 | Fields stay bare in methods. A name that could be both a field and something outside the method is rejected. The fix is `self.name` or a rename | ADR 0003, row "Implicit receiver": `self.field` is no longer only optional. The reference's lookup order, which lets the field win over a module name. [ADR 0011](0011-names-and-modules.md), decision 4, in the same point |
| 3 | `for` is the one loop: `for i in 0..n`, `for x in items`, `for condition { }`, `for { }`, with `break` and `continue`. There is no `while` or `loop`. `break` and `continue` become reserved. Labelled `break` and `break` with a value are left out | [ADR 0007](0007-grammar-judgment-calls.md), row "`while`, `loop`, `break` and `continue` are not reserved" (for `break` and `continue`), and row "`for _ in a..b`" where it says other iterables are not in the grammar. `for _` stays |
| 4 | Only `_` catches everything in `match`. A bare name as a whole arm is an error. An arm that can never run is an error. A binding inside a case may not be spelled like a case of that payload's enum | The reference's "A bare name or `_` as a whole pattern covers every case" and "A duplicate or unreachable arm is accepted". [ADR 0012](0012-type-checking.md), "Arms that no value reaches": such an arm is now rejected, not only left off every path |
| 5 | Only `throws` declares a failing function. `-> Result<T, E>` in a signature is an error. `Result` stays a type for bindings, fields and generics | The reference's explicit `Result` return form (`throw` and return forms, `?`). ADR 0003, row "Fallible operation", keeps its meaning: `throws` still denotes a `Result` for the caller |
| 6 | `catch` next to an operator needs parentheses. `base + load() catch 0` is an error; write `base + (load() catch 0)` | ADR 0007, row "`catch` between comparison and addition": `a + b catch c` no longer means `(a + b) catch c` |
| 11 | `^n` indexing stays. A later binary exclusive-or `^` does not clash with the prefix form | Nothing |

### Constants, literals and types

| # | Ruling | Supersedes |
|---|---|---|
| 7 | A field default is a constant expression. It cannot call a function | The reference's "It has to be a constant only where constant evaluation reads that field". ADR 0012, "Order of constants and lengths", as far as it lets a default be non-constant |
| 8 | An operation that literals and constants alone show must overflow, divide by zero or index out of bounds is rejected, in `let` as in `const`. For this check only, a `let` initialized by a constant expression counts as that value; it does not become a `const`. `var`, parameters and function results never count | The reference's "No rule in this reference folds arithmetic", its `200 + 100` and `bytes[1 + 1]` examples, and the definition of a constant index |
| 14 | Conversions and bit operations follow the operator reference: `T(x)` for lossless conversions, `T.checked(x)`, `T.truncating(x)` and `F.nearest(x)`; `&`, `\|`, `^`, `~`, `<<`, `>>` and their assignments, with parentheses where they mix; `checked_`, `wrapping_` and `saturating_` methods. `overflowing_*` and `Overflow<T>` are dropped. Float to integer stays rejected (reversed by ruling 41) | ADR 0007, row "Other forms left out" does not name these; the reference's "Bitwise and shift operators are not in the first grammar" |
| 15 | Interfaces may name `Self`. A user type can be `Ordered`, by `@derive(Ordered)`, which compares fields in order, or by a written `compare(other)` returning `Order`. `<`, `<=`, `>`, `>=` work on it, also in generic code. `f32` and `f64` stay unordered | [ADR 0014](0014-generics.md): "`Ordered` is satisfied by the integer types only, and `Copy` and `Ordered` cannot be declared (NX0604)" |
| 16 | A struct is `Copy` only with `@derive(Copy)`, and only when every field is `Copy` | ADR 0014's same NX0604 sentence, for `@derive(Copy)`. The reference already states the rule as Prototype |
| 22 | `[value; count]` repeats a `Copy` value, evaluated once, with a count known while compiling. Very large arrays are rejected. Number suffixes are not added now | Nothing. ADR 0007's rejection of suffixes stands |
| 23 | An integer literal with nothing else to type it is an `i64`, a float literal an `f64`, so `let x = 5` is accepted. The type never depends on the size of the value | The reference's Draft rules that such a `let` or `var` is NX0405, and that an untyped literal too large for `i64` is a `u64` in expressions that expect nothing |

### Ownership and borrowing

| # | Ruling | Supersedes |
|---|---|---|
| 9 | A borrowed result is inferred only from parameters that visibly hold data: views, arrays, `Buffer`, `String` and the receiver. Borrowing from any other struct parameter needs `from` | [ADR 0006](0006-origin-clause.md), row "One eligible parameter, no `from`", and the reference's [borrowable storage](../reference.md#borrowable-storage) as the test for inference. A private field can no longer change a signature's meaning |
| 12 | `match x` lends each payload, `match edit x` lends it for changes, `match take x` moves it out and consumes `x`. A temporary scrutinee gives the values themselves. `Copy` payloads are copied. A per-binding form may come later | [ADR 0017](0017-slice-8-rulings.md), row "A pattern binds a whole non-`Copy` borrowed value": a lent binding is allowed, not an extraction. ADR 0017's NX0210 for payload bindings, and the reference's rejection of them |
| 13 | A single field may be moved out of a struct the function owns. The field is unusable, and the struct cannot be used as a whole, until the field is assigned again, which needs a `var`. Other fields stay usable. Borrowed structs, array and buffer elements and types with `drop` do not allow it. A field moved on one continuing branch is moved after the merge. Move state becomes per field | The Core rule in the reference's [partial moves](../reference.md#partial-moves). ADR 0017, rows "The code for taking a value out" and clarification 3, where the root is owned and the step is a field. [ADR 0018](0018-move-checking.md): one bit per local |
| 19 | Within a function, different named fields do not conflict: `append(edit out, scratch)` is allowed. The same field, array elements, and `self` with one of its fields still conflict. Signatures are unchanged, so a method call borrows what its signature says | ADR 0017, "Whole-owner conflicts stay: no field-precise borrowing". [ADR 0009](0009-ownership-rulings.md) rows on two arguments of one root, where the two are different fields |
| 20 | A `ViewMut` can be lent as a `View`. The `ViewMut` cannot be written while the read-only window, or anything from it, is in use | The reference's "A `ViewMut<T>` does not convert to `View<T>`" (NX0401) |
| 21 | `let p = items[i]` borrows a non-`Copy` element and `let edit p = items[i]` borrows it for changes. The container cannot change while the borrow is in use. A `Copy` element is still copied by a plain `let`. Returning a borrowed element is not covered | ADR 0017, "an element, as in `let g = files[0]`, is NX0211". Other ways of moving an element out stay NX0211 |

### Failure cleanup, the C boundary and modules

| # | Ruling | Supersedes |
|---|---|---|
| 10 | Package-level visibility waits. Fields and methods stay private to a file or `pub`. Functions and types already have a package level through `lib.nex` | Nothing |
| 17 | A `drop { }` block in a struct is the cleanup hook, as in [the design](../proposals/language/ownership.md#proposed-user-defined-cleanup). It cannot be called, returns nothing and cannot fail. It runs before the fields, which are cleaned in reverse declaration order. A type with `drop` cannot be `Copy` or have single fields moved out | The reference's cleanup order, which has no user hook. ADR 0017 left a `@drop` hook out of slice 8; the hook is a block, not an attribute |
| 18 | An `@export(C)` function may take `View<T>` and `ViewMut<T>`, written as pointer and length in a C header. Types C cannot express are rejected. `Ptr<T>`, `PtrMut<T>`, `unsafe { }` and `unsafe fn` cover the rest. C functions are declared by hand with `@extern(C)`; reading C headers may come later. The boundary needs its own design and ADR | The reference's "`unsafe`. Raw pointers have no syntax yet" and the list of attributes the first version knows |

### Generics, attributes, literals and modules

| # | Ruling | Supersedes |
|---|---|---|
| 24 | A generic that throws a value away declares `T: Discard`, which means that the argument is not a `Result`. Without it, dropping a `T` is an error in the body, so callers are checked from the signature alone | [ADR 0014](0014-generics.md), "S9. Result conditions", and its consequences on the per-type condition and on results through interfaces. The reference's [results through type parameters](../reference.md#results-through-type-parameters) |
| 25 | `Copy`, `Ordered` and `Discard` cannot be redeclared. A declaration with one of these names is an error | ADR 0014, "Built-in constraint names can be shadowed (final behaviour)" |
| 26 | A freestanding mode waits. Every program is hosted for now. Adding the mode later breaks nothing | Nothing |
| 27 | Attributes have a fixed place and argument, and anything else is an error, as is a repeat. `@repr(C)`: struct or enum. `@derive(Copy)` and `@derive(Ordered)`: struct or enum. `@export(C)`: a non-generic `pub fn` with a body and C types only. `@extern(C)`: a top-level `fn` without a body | The `@import(C)` of ruling 18, since `import` is a keyword. [ADR 0011](0011-names-and-modules.md), "An attribute other than `repr` and `export` is NX0301", as far as it does not know `derive` and `extern`. The reference's unspecified attribute places and arguments |
| 28 | `assert` and `comptime assert` take an optional string literal message, with no interpolation. `r"..."` is a one-line string with no escapes. `"""` opens a raw multiline string: the text starts on the next line, the closing `"""` sits on its own line, its indentation is removed from every line, a less indented line is an error, and the first and last line breaks are not part of the text. Neither raw form combines with `f"..."` yet | [ADR 0007](0007-grammar-judgment-calls.md), row "`comptime assert` message form". The reference's one-argument form, and its omission of raw multiline strings |
| 29 | The NX0305 message advises renaming the module. Manifest aliases wait for the dependency design | The reference's "A manifest alias for the dependency settles it", which the manifest cannot express |

### Cuts and delays

| # | Ruling | Supersedes |
|---|---|---|
| 30 | Cut: written `read`, `init` constructors, named arguments, the `struct Point(x: f32)` form, `=>` function bodies and computed properties. `len` stays a field-like read, `packet.len`, because it is a stored value. Ruling 46 reverses the cut of named arguments for optional parameters | The reference's written `read` mode and expression body (Prototype). ADR 0007, row "Other forms left out", as far as it only delays named arguments. The catalogue's rows for these |
| 31 | Cut: extension methods and uniform calls, `...values`, `option.take()` and looping over an `Option` | The catalogue's later and prototype rows for these |
| 32 | Cut: `take` on a view, structs that hold views but stay local, and `impl` for one exact generic instance. Returnable view structs need their own design | The reference's [views stored in structs](../reference.md#views-stored-in-structs) and view holders (Prototype), its `take` view parameters, and [ADR 0014](0014-generics.md), "S6. Methods of an impl for an exact type" |
| 33 | Cut from the catalogue: actors and green threads, hazard pointers and RCU, region isolation, `NativeVec`, splicing, `comptime fn`, compile-time predicates, `nameof` and `typeof`, `PartialOrder`, duration suffixes, and calendar and timezones. `with_lock`, channels and `@requires` stay, as their designs have them | The catalogue's rows for these. ADR 0007, row "`comptime if`, `comptime for` and `comptime fn`", for `comptime fn` |
| 38 | The delayed features wait, and each can be added without breaking code. Closures are the first thing to design once borrowing works, since `with_lock` needs them | Nothing |

### Checks, traits and library behaviour

| # | Ruling | Supersedes |
|---|---|---|
| 34 | Replaced by [ADR 0042](0042-must-finish-types-and-the-drop-block.md). A written `File` that is dropped unclosed on success is an error. It applies when a function writes to a `File` it owns and lets it go on a successful path without `close()`. Read-only use, early exits by `?` or `throw`, and a file that is returned, passed on or stored are not reported. `_ = file.close()` ignores the failure on purpose | The reference's "no diagnostic is required for a missing `close`" |
| 35 | A struct may declare several interfaces (`struct S: A + B`), `match` accepts literal patterns, and module-level values are `const` only | The grammar's single-path `conformance`. ADR 0007, row "Other forms left out", for literal patterns |
| 36 | A `ViewMut` parameter without `edit` is rejected at the signature. Named constant arrays are static data. Whether a generic call type-checks does not depend on the order of its arguments | The reference's read-only `ViewMut` parameter (NX0207) and its definition of static data. [ADR 0014](0014-generics.md), "Order of arguments (known gap)" |
| 37 | `@derive(Key)` replaces separate `Eq` and `Hash` for map keys. `impl I for S` is only for a type declared elsewhere. `try_clone` stays on `Buffer`, `String` and `Map` when their elements can be cloned. `Key` joins the `@derive` list of ruling 27 | The reference's `impl` for any type. The catalogue's `@derive(Eq, Hash)` |
| 39 | A skipped linked directory is warned about. Files in `tests/` and `benches/` import the package as an outside user does. `nex fmt` and `nex lsp` move earlier. The manifest `source` key is removed, so sources live in `src/` | The [package manifest](../contracts.md#package-manifest-and-module-paths)'s `source` key and silent skip. [ADR 0011](0011-names-and-modules.md), as far as it has either |

### Cleanup, numbers, the C boundary and the map

| # | Ruling | Supersedes |
|---|---|---|
| 40 | `drop` always runs, exactly once for every value. A `take fn close()` that releases a resource itself marks it released, for example by zeroing the handle, and `drop` checks that. There is no word that switches `drop` off | Nothing. It closes the point ruling 17 left open |
| 41 | Floats convert to integers by name. `T.checked(f)` gives `.none` for a fraction, a value out of range, an infinity or NaN. `T.saturating(f)` drops the fraction, stops at the limits and gives 0 for NaN. Rounding is written first, as in `u32.checked(f.round())`. `f32.nearest(x)` narrows `f64` | Ruling 14's "Float to integer stays rejected", and the same line of the operator reference |
| 42 | A trap ends the process, inside a C host too, after a hook that the host may set for logging. Nothing unwinds across the C boundary | Nothing |
| 43 | C callbacks are added now, as a C function pointer type, written `CFn(A, B) -> R` for the moment (ruling 45 settles the spelling). Only top-level functions can be passed, never closures. A top-level, non-generic function with C types and no `throws` can be passed without a marker; extra data goes through `PtrMut<u8>`; `Option<CFn(..)>` is the nullable form; calling a received `CFn` needs `unsafe` | The audit's deferral of callbacks |
| 44 | `Map` is the still-split design: dense `keys` and `values` with insertion order, a position index, a 64-bit AES-based keyed hash with SipHash where AES is missing, no stored hash for integer keys, and growth in place for large maps. Where `String` keys keep a hash it has 64 bits | The earlier layout and the SipHash-1-3 default of the [map proposal](../proposals/api/collections/map.md) |
| 45 | The C function pointer type is spelled `CFn(A, B) -> R`. `fn(..)` stays free for Nex function values | Nothing |
| 46 | Optional parameters are named, with constant defaults: `fn open(path: str, mode: Mode = .read)`. A call leaves the argument out or writes `mode: .append`. Required arguments are never named | The named-argument part of ruling 30, and default parameters in the delayed list of ruling 38 |
| 47 | `nex size` and waiting for a thread in its destructor are cut. `@no_trap` is delayed. `File.open` stays callable anywhere, with no passed-in I/O capability | Nothing |

### Readings taken here

The owner can veto these.

- Ruling 2: parameters and locals keep shadowing a field, because they are inside the method. The clash is between a field and a module declaration, import or prelude name.
- Ruling 9: a struct parameter that only holds data through its fields does not count for inference, so one view parameter beside it is still inferred. It may be named by `from`.
- Ruling 12 and 4: "a temporary gives the values themselves" is about payloads; `match make() { s => ... }` is a bare arm and is an error.

## Clarifications

Added on 29 December 2026. None of them is implemented.

- **Ruling 1.** `edit` at the start of an argument is a mode when a name or `self` follows.
- **Ruling 2.** A prelude name counts as something outside the method. See Consequences.
- **Ruling 4.** A binding may not be spelled like a case of the payload's enum. See Consequences.
- **Ruling 15.** A written `compare` also needs the type to declare `: Ordered`.

## Open points

- Ruling 41: the float rounding methods, such as `round`, are not designed.
- The C boundary: the checks on views built from C input, and its own design and ADR. Answered for `View<u8>` by [ADR 0035](0035-c-exports.md).
- Ruling 42: how a host sets the trap hook.
- Ruling 43: the calling rules of `CFn`, such as where a `CFn` may be stored.
- Ruling 46: the diagnostic codes and the grammar for optional parameters are not designed.
- Ruling 32: whether `impl` for an array or built-in type with arguments, such as `[u8; 3]`, is cut too. Answered by [ADR 0022](0022-view-cuts.md): cut too.
- Ruling 33: whether `nameof` and `typeof` stay reserved words, and whether constants may still call functions, as `Nex.md` proposes.
- Ruling 34: which operations count as writing. Withdrawn: [ADR 0042](0042-must-finish-types-and-the-drop-block.md) replaces ruling 34.
- Ruling 35: which literals are patterns and how exhaustiveness treats them.
- Ruling 37: whether "declared elsewhere" means another module or another package (answered by [ADR 0037](0037-conformance-coherence-and-dispatch.md): another module), what makes an element cloneable, and whether `Key` is protected from redeclaration like the constraints of ruling 25.
- Ruling 39: the code of the warning, and whether the contract has warnings at all.
- Ruling 40: how it reads with a trap, which runs no cleanup, and with a value that is only partly constructed. Answered by [ADR 0042](0042-must-finish-types-and-the-drop-block.md).
- The single `for` is not yet checked against the grammar, in particular the head restriction with `for condition {` and `for {`, and whether `x` in `for x in items` borrows or copies and takes `edit`.
- `catch` with an operator on its right, as in `load() catch 0 + 1` (today `0 + 1` is the fallback) or `load() catch 0 == 1`.
- Ruling 9: whether `Option` or `Result` of a view as a parameter counts as visibly holding data. Answered by [ADR 0023](0023-call-loans.md), row "Visibly holds data".
- The size limit of ruling 22.
- No diagnostic code is assigned for any new rejection, and none for a write under the window of ruling 20.
- Ruling 24: where `Discard` is declared when a method of a generic type drops the type's own `T`, whether `Ordered` implies it, and what a call through a constraint to a generic method does.
- Ruling 25: whether a generic parameter or an import alias counts as a declaration.
- Ruling 27: how one type derives both `Copy` and `Ordered`. `@derive(Copy, Ordered)` is not stated, and a second `@derive` may count as a repeat. Also whether `@export(C)` may go on a method. Ruling 37 adds `Key` to the same question. [ADR 0035](0035-c-exports.md) answers the method question: it is NX1004.

## Consequences

Each ruling changes the [reference](../reference.md), the [diagnostic registry](../contracts.md#diagnostic-codes), the corpus and its coverage manifest together with the change that implements it. Until then the reference keeps today's rule and marks the decision beside it.

- **Front end.** New grammar for raw strings, the assertion message, call-site `edit`, the four `for` forms, `break`, `continue`, `match edit` and `match take`, `let edit`, `drop`, `Self`, `unsafe`, `[value; count]`, the bit operators, `CFn`, several interfaces and literal patterns. Written `read` and `=>` bodies leave the grammar. The head restriction and the grammar-example test move with it.
- **Checker.** Name lookup (2), arm reachability and case-like names (4), signatures (5), constant folding over `let` (8), literal defaults (23), `Ordered` and `Copy` derivation (15, 16). The ownership checker needs move state per field (13), field-precise loans (19), payload and element loans (12, 21), a shared loan of a `ViewMut` (20), narrower inference (9) and `drop` in the cleanup lowering (17). Generics need the `Discard` constraint in place of the call-graph conditions (24) and reserved constraint names (25). Attribute places and arguments are checked (27), and the NX0305 message changes (29). It also needs the unclosed-file check (34), the signature and static-array rules and order-independent inference (36), `Key` derivation and the `impl` restriction (37), and float conversions (41). View holders and exact-instance `impl`s are removed (32).
- **Package and tools.** The manifest loses `source`, linked directories warn, `tests/` and `benches/` get their import rule, and `fmt` and `lsp` move earlier (39).
- **Library and runtime.** `Map` follows the layout of ruling 44; the trap hook (42) and the callback type (43) belong to the C boundary design.
- **Corpus.** Every case that passes a mutable argument needs `edit` at the call. Cases that rely on `-> Result` signatures, untyped `let` as NX0405, bare-name arms, field or payload moves as NX0210, element moves as NX0211, whole-owner conflicts between fields, folding-free arithmetic, or `ViewMut` to `View` as NX0401 change their expectation or are replaced, as do cases that rely on a generic dropping its `T` or on a shadowed constraint name, on view holders, on read-mode `ViewMut` parameters or on `impl`s for exact instances.
- **Breaks callers.** Adding a case to an enum can break callers whose binding has that name (ruling 4). A new prelude name breaks methods that use a field of that name bare (ruling 2).
- **Harder.** Loan and move tracking per field costs checker time and memory, which has to be measured against slice 8's bounds.
- **Revisit.** A package visibility level (10), per-binding match modes (12), returning a borrowed element (21) number suffixes (22), returnable view structs (32) and closures (38).
