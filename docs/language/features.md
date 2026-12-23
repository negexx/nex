# Nex feature decisions

Draft 0.2 · 13 December 2026 · Language and library options

[Basic concepts](reference.md) · [Overview](../../Nex.md) · [Decision record](../decisions/0003-language-surface.md) · [Roadmap](../roadmap.md)

**Core** is a design commitment. **Prototype** identifies a candidate to validate in the compiler or library. **Later** requires a separate proposal and evidence. **Defer** keeps a competing design out of the initial language. None of these labels indicates a shipped feature. API spellings outside the core are illustrative.

The [owner decisions of 23 December 2026](../reviews/feature-audit.md#owner-decisions) are included below, cited by number. [ADR 0019](../decisions/0019-feature-audit-rulings.md) (proposed) records them; each still needs a reference change and checker work.

## Sources and scope

The compiler implementation remains [C++23](../decisions/0002-cpp23-compiler.md). These sources describe the inspirations. The proposed Nex rules and tests below are independent design choices.

| Source | Ideas adapted for Nex |
|---|---|
| [C# 12](https://learn.microsoft.com/en-us/dotnet/csharp/whats-new/csharp-version-history#c-version-12) | Collection expressions, fixed storage, aliases, concise construction, read access and experimental APIs |
| [C# 13](https://learn.microsoft.com/en-us/dotnet/csharp/whats-new/csharp-13) | Borrowed types in generic APIs, scoped synchronization, variadic collections and suspension boundaries |
| [C# 14](https://learn.microsoft.com/en-us/dotnet/csharp/whats-new/csharp-14) | Span conversions, lambda modifiers, name queries and single-file tooling. Also evaluate properties, extension members and conditional updates |
| [Earlier C#](https://learn.microsoft.com/en-us/dotnet/csharp/whats-new/csharp-version-history) | Interpolation handlers, list patterns, required fields, expression bodies, raw strings and indexing from the end |
| [C++11](https://en.cppreference.com/w/cpp/11.html) | Unique owners, cleanup, type inference, aliases, scoped enums, lambdas, arrays, alignment, typed clocks and atomics |
| [C++14](https://en.cppreference.com/w/cpp/14.html) | Capture initializers, generic lambdas, binary literals, digit grouping, exchange and richer constant evaluation |
| [C++17](https://en.cppreference.com/w/cpp/17.html) | Direct construction, destructuring, static branches, memory resources, must-use results, borrowed text and numeric conversion |
| [C++20](https://en.cppreference.com/w/cpp/20.html) | Concepts, ranges, comparisons, spans, source locations, static initialization, formatting, bit utilities, cancellation and modules |
| [C++23](https://en.cppreference.com/w/cpp/23.html) | Expected values, composition of fallible operations, receiver permissions and non-owning multidimensional access |
| [C++26](https://en.cppreference.com/w/cpp/26.html) | Fixed-capacity collections, borrowed callables, checked arithmetic, contracts, reflection, expansion, SIMD, execution and freestanding facilities |

## Calls and construction

```nex
const max_retries = 3

struct Config {
    port: u16,
    retries: u8 = max_retries,
}

let config = Config { port: 8080 }
let file = File.open("records.bin")?
file.close()?
```

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | `let` fixes a binding, `var` permits mutation and `const` requires constant evaluation. Infer locals, require explicit public parameter and non-void result types | Reject runtime input in `const`. A private implementation edit must leave the interface stable |
| Core | Field literals initialize named storage. A field without a default is required. A default is a constant and cannot call a function (decision 7). Reject duplicates, inaccessible fields and omissions | Check in source order. No hidden constructor calls behind aggregate braces |
| Prototype | Use a validated `Request(url: url, method: .get)?` via a declared `init` or named `File.open(path)?`. Retain builders for genuinely staged operations | Prove complete initialization before publication and cleanup of every initialized field on failure |
| Later | `struct Point(x: f32, y: f32)` could abbreviate fields. Require explicit storage and support named arguments | Compare with braced declarations. Avoid hidden fields captured from constructor parameters |
| Core | Implicit receiver and bare fields in methods. A name that could be both a field and something outside the method is an error, fixed with `self.name` or a rename (decision 2). `fn`, `edit fn`, `take fn` and receiver-free `static fn` | Check permission changes at every caller. Ownership and error modes participate in interface hashes |
| Prototype | `fn area() -> f32 => width * height` for short operations. Ordinary methods for fallible getters and validation | Avoid field syntax hiding arbitrary work. Consider restricted computed properties only after an effects model |
| Core | Left-to-right evaluation and direct initialization of fresh same-type results | Inspect IR for a 4 KiB return. Verify earlier temporaries are cleaned on a later failure. Count relocation of named locals separately |
| Core | Typed errors yield ordinary results. Use `?` at each step, `match`, lazy `catch` or explicit conversion. Only `throws` declares a failing function; `-> Result<T, E>` in a signature is an error (decision 5). `catch` next to an operator needs parentheses (decision 6) | Check `read()?.decode()?` short-circuiting. No implicit exception runtime. Consider result combinators such as `map_error` for explicit conversion |
| Core | A call writes `edit` for an argument the callee can change, as in `scan(packet, edit report)`. Nothing is written for reading, a method receiver or `take` (decision 1) | The reader sees what a call can change |
| Core | One loop keyword: `for i in 0..n`, `for x in items`, `for condition { }` and `for { }`, with `break` and `continue`. No `while` or `loop` (decision 3) | Check against the grammar. Labelled `break` and `break` with a value are left out |
| Core | Only `_` catches everything in `match`. A bare-name arm, an arm that can never run and a binding spelled like one of the payload's cases are errors (decision 4). `match x` lends each payload, `match edit x` lends it for changes and `match take x` moves it out (decision 12) | Matching a temporary gives the values themselves. `Copy` payloads are copied |
| Core | An operation that literals and constants alone show must overflow, divide by zero or index out of bounds is a compile error, in `let` as in `const` (decision 8) | A `let` with a constant initializer counts for this check only. `var`, parameters and results never do |
| Core | An integer literal with nothing else to type it is `i64`, a float literal `f64`, so `let x = 5` is accepted (decision 23) | The type never depends on the value's size |
| Defer | Package-level visibility for fields and methods. They stay private to a file or `pub` (decision 10) | Adding it later breaks nothing |
| Defer | Conditional assignment through optionals, unrestricted custom compound operators, implicit conversions and automatic overload ranking | Prefer `if let` and named operations. Conditional moves complicate ownership at merges. Reserve `?` for propagation |

## Collections and views

```nex
let a: [u8; 2] = [1, 2]
let b: [u8; 3] = [0, ..a]
let tail = b[1..]
let last = tail[^1]
```

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | Infer a fixed array for a nonempty ordinary literal. Context supplies element types for `[]` and `.get`. Inline `[T; n]` stores exactly n elements | Check integer ranges and element count. No implicit allocation. Refuse ambiguous empty literals |
| Core | `[value; count]` repeats a `Copy` value evaluated once, with a count known while compiling (decision 22) | Very large arrays are rejected. Number suffixes are not added now |
| Core | `let p = items[i]` borrows a non-`Copy` element and `let edit p` borrows it for changes (decision 21). A `ViewMut` can be lent as a `View` (decision 20) | The container cannot change while the borrow is in use. Returning a borrowed element is not covered |
| Core | Built-in array and buffer to `View<T>` borrows. Permit `ViewMut<T>` only with exclusive access. Allow a shorter shared reborrow | O(1) descriptor formation. Reject a returned view into expired backing storage and mutations during a live shared borrow |
| Prototype | Static spreads over `Copy` elements, half-open slices and from-end indexing. Dynamic concatenation uses explicit storage | Spreads can copy O(n) bytes. Slices borrow. Test empty inputs, `^0` as a boundary and invalid distances |
| Prototype | Tuple, struct and fixed-array destructuring, ignored `_`, `if let` and list patterns like `[first, ..rest]` in a match | Borrow the remainder of a view. Require a length check for uncertain input. Track partial moves and cleanup |
| Prototype | Prefer `sum([1, 2, 3])` with a view parameter to a second variadic convention | Later consider `...values: View<i32>` lowered to bounded temporary storage. Avoid generic pack and fold machinery for this use |
| Prototype | `FixedBuffer<T, n>` has dynamic length, inline capacity and a fallible `push`. `Buffer<T>` grows with an allocator | Exercise zero capacity, last slot and overflow. Destroy only initialized elements. Inline capacity increases object size |
| Later | Lazy `filter`, `map`, `take`, `skip`, `zip`, `enumerate`, `chain` and capability-limited reversal. Terminal `count`, `sum`, `find`, `any`, `all`, `for_each` and `collect(alloc)?` | Compare against a loop for passes, allocation, compile time and binary size. Preserve the backing borrow through the pipeline |
| Later | Borrowed multidimensional views with explicit extents and strides. Consider optional values as zero-or-one iterators | Prove address bounds and exclusive non-overlap. Keep contiguous views distinct from iterators |
| Later | Borrowed `str` lookup in `HashMap<String, V>` and lazy `get_or_insert_with(key, factory)` | Equal keys must hash alike. Verify zero temporary key allocations on lookup and zero factory calls on a hit |
| Later | Prefer generational pools for deletion-heavy graphs. Compare segmented stable storage for workloads needing stable addresses | Check stale handles, generation wrap and pool identity. Measure fragmentation and lookup overhead |

## Ownership and memory

Of the rows below, `nex check` enforces only moves: a use after a transfer, a partial move and a move of what the function does not own (NX0203, NX0210 and NX0211). It checks no loan or view yet, and implements none of the 23 December decisions.

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | A default `read` shares, `edit` borrows exclusively, `take` transfers. A struct is `Copy` only with `@derive(Copy)` and only when every field is (decision 16). Keep `try_clone(alloc)?` explicit | Reject implicit duplication of an owner, double cleanup and reads after a transfer. Closing consumes even on error |
| Core | A single field may be moved out of a struct the function owns; it is unusable, and the struct unusable as a whole, until reassigned through a `var` (decision 13) | Not from borrowed structs, elements or types with `drop`. Move state is per field |
| Core | A `drop { }` block is the cleanup hook. It cannot be called, returns nothing and cannot fail, and runs before the fields are cleaned in reverse order (decision 17). See [resource management](resource-management-and-destructors.md) | A type with `drop` is not `Copy`. Open: how a consuming `close()` stops `drop` running again |
| Core | Different named fields do not conflict within a function; the same field, array elements and `self` with one of its fields still do (decision 19) | Signatures are unchanged, so a method call borrows what its signature says |
| Core | A borrowed result is inferred only from parameters that visibly hold data: views, arrays, `Buffer`, `String` and the receiver. Other structs need `from` (decision 9) | A private field cannot change a signature's meaning |
| Prototype | `swap(a, b)`, `replace(current, next)` and `option.take()` permit ownership extraction from initialized storage | Evaluate replacements before mutation. Reject overlapping exclusive accesses. Count cleanup of the returned owner |
| Prototype | `Box(alloc, value)?` for unique heap ownership. Constructors preserve allocation failure and allocator identity | One allocation where storage is needed. A moved handle preserves the allocation. Exercise recursive ownership and cleanup depth |
| Prototype | System, counting, failing and debug allocators. A buffer retains a stable handle. Fixed storage never silently grows on the heap | Measure extra handle space and indirect calls. Inject failure at every allocation point |
| Later | Fixed arenas, dynamic arenas, pools and scoped allocator lifetimes | Reject owners escaping a local arena. Bulk memory release still needs a policy for resources requiring destruction |
| Later | Explicit `Rc<T>`, `Arc<T>`, `Weak<T>` and `share()` for justified shared graphs | Reference traffic, cycles and synchronization. Ordinary assignment moves the handle. Arc alone cannot make arbitrary payloads thread-safe |
| Prototype | `@align(64)`, `alignof`, `sizeof`, `offsetof`, `@repr(C)` and explicit enum representation | Verify alignment and padding on each ABI. Prefer byte decoding to packed references. Do not equate 64-byte alignment with a universal cache-line size |
| Later | Zero-sized policy and marker types may share storage under native layout | Test size, alignment, arrays and cleanup even when no storage is needed. Keep foreign layout separate |

## Interfaces and closures

```nex
interface Closable {
    take fn close() throws(IoError)
}

struct File: Closable {
    handle: Handle,

    pub take fn close() throws(IoError) {
        handle.close()?
    }
}

fn finish<T: Closable>(take resource: T) throws(IoError) {
    resource.close()?
}
```

- **Core.** Interfaces can name `Self`, and a user type is `Ordered` by `@derive(Ordered)`, which compares fields in order, or a written `compare(other)` returning `Order`. `<` and the other comparisons then work on it and in generic code; `f32` and `f64` stay unordered (decision 15).
- **Core.** Use declared conformance, signatures including receiver permissions and typed failure, static dispatch and independent checking of generic bodies. An unrelated method of the same name is insufficient. A consuming signature expresses more than the validity of a call expression.
- **Prototype.** Permit a separate `impl Closable for File` when the package owns the type or interface. Require one applicable implementation. Keep ordinary external utilities as namespaced functions. Defer unrestricted extension methods, universal function call syntax and argument-dependent lookup.
- **Prototype.** Support `<T: Ordered + Copy>` and multiple constrained parameters. Later add `where`, named combinations, associated types such as `Iterator.Item`, constants such as `T.max`, default methods and explicit resolution of conflicting defaults. Explore bounded compile-time predicates before arbitrary structural concepts. A generic that throws a value away declares `T: Discard`, meaning not a `Result` (decision 24). `Copy`, `Ordered` and `Discard` cannot be redeclared (decision 25).
- **Checked by `nex check` since slice 6.** Declared conformance with exact signatures and the privacy of the method (`Ordered` and `Copy` cannot be declared), constraints at every generic use, generic bodies against their constraints, `Ordered` for the integer types only, and a `Result` as a type argument of a generic that drops its value. `nex check --emit=instances` lists the instances that a package reaches. A compare method for `Ordered`, `@derive(Copy)`, associated types and `where` are not part of the checker yet. See [conformance](reference.md#conformance) and the [constraints](reference.md#ordered-and-copy-constraints). Decisions 24 and 25 change two of these behaviours and are not implemented.
- **Later.** Use `impl Printable` only as a possible shorthand or opaque result. Use `dyn Printable` for explicitly borrowed dynamic dispatch and `Box<dyn Printable>` for an owned dynamic object. Restrict eligible interfaces. Measure code size against inlining and indirect calls.

```nex
numbers.map(x => x * 2)
numbers.for_each([edit total](x) => { total += x })
let larger = [limit = config.limit](x: usize) => x > limit
let task = [take job]() => { process(job) }
```

**Later.** Infer parameter types from context and capture modes from use when there is no list. An explicit capture list is complete. `[]` forbids local captures, `[data]` borrows, `[edit data]` borrows exclusively and `[take data]` captures ownership. `[name = expr]` initializes a new binding at closure creation. Parameter modifiers such as `(edit item)` describe arguments separately. Consider default lambda arguments and explicitly generic lambdas after ordinary inference.

A closure owning a file may read it many times. A closure calling `file.close()?` consumes it and can run at most once. Track shared, exclusive and consuming call permissions separately from capture modes. Prefer a specialized callable for inlining. A borrowed callable reference can share code with no required heap storage at the cost of a possible indirect call. Reject escaping borrowed captures.

## Text, numbers and time

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | Borrowed `str`, owned `String`, arbitrary `View<u8>`, raw multiline literals and explicit validation at byte boundaries. `r"..."` is a one-line raw string and `"""` a raw multiline string; neither combines with `f"..."` yet (decision 28) | UTF-8 validation may scan all bytes. A static text literal and a borrowed substring require no owned copy |
| Prototype | `i32.parse(text)?`, `u32.parse_prefix(text)?`, `format_into(storage, ...)?` and direct writer interpolation. `format(alloc, ...)?` produces owned text | Check literal format types at compile time. Test overflow, invalid digits, exact capacity and a short destination. Expose writer failures |
| Core | Fixed widths, binary and hexadecimal literals, readable `1_000_000` grouping. Ordinary overflow traps. Named `checked_`, `wrapping_` and `saturating_` methods support explicit policies; `overflowing_*` is dropped. `T(x)` converts without loss, `T.checked`, `T.truncating` and `F.nearest` cover the rest, and `&`, `\|`, `^`, `~` and shifts need parentheses where they mix (decision 14, [operator reference](operator-reference.md)) | Compare boundary results in every build mode. Keep numerical narrowing explicit. Float to integer stays rejected for now |
| Prototype | `to_bits`, `f32.from_bits`, endian byte conversions, bit counts, leading/trailing zeros, rotates, reversal, byte swap, power-of-two tests | Restrict reinterpretation to valid representations. Never turn arbitrary bits into owners, references or enum cases |
| Prototype | `PartialOrder` can report unordered comparisons. `Ordered` is a total `compare` returning `Order` (decision 15); `f32` and `f64` stay unordered | Test NaNs and signed zero. Require a total policy when sorting floats. Avoid adding a separate spaceship token |
| Prototype | Typed `Duration.seconds(30)`, monotonic `Instant.now()` and wall-clock `SystemTime` | Verify conversion overflow and clock source. Consider reserved `30s` and `250ms` later. Avoid arbitrary literal suffixes |
| Later | `clamp`, `gcd`, `lcm`, `midpoint`, `lerp`, `hypot`, numeric constants and platform calendar/timezone libraries | Test extreme integer midpoints and numerical error. Timezone data adds a versioned external dependency |

## Compile-time work and diagnostics

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | Target-width `const`, static module initialization and compile-time assertions with messages. The message is an optional string literal with no interpolation, on `assert` and `comptime assert` (decision 28) | Limit steps, recursion and memory. Reject hidden runtime initialization, ambient clock reads and undeclared inputs |
| Prototype | `comptime` evaluation, scoped local mutation, pure loops, `comptime if` for targets and known predicates, later `comptime fn` | Parse both branches. A size test alone cannot authorize arbitrary operations. Verify invalid predicates and reproducible caches |
| Prototype | Transparent aliases for tuples, arrays and callbacks. Distinct wrappers for domain IDs. `nameof`, `typeof` and layout queries | No runtime lookup needed. Retained strings occupy space. Check renaming, generic arguments and target layout |
| Prototype | `@must_use`, `@experimental`, `@deprecated`, `@export(C)` and `@repr(C)`. Later study `@inline`, `@noinline`, `@cold` and branch hints with profiles. `@repr(C)`, `@derive`, `@export(C)` and `@extern(C)` have a fixed place and argument; a wrong one or a repeat is an error (decision 27) | Test diagnostic location and explicit discard. Keep ABI obligations separate from optimization hints |
| Prototype | C boundary: an `@export(C)` function may take `View<T>` and `ViewMut<T>`, written as pointer and length in the C header; `Ptr<T>` and `PtrMut<T>` with `unsafe { }` and `unsafe fn` cover the rest; C functions are declared with `@extern(C)` (decision 18) | Reject types C cannot express. Open: traps in a C host, callbacks and checks on views built from C input |
| Prototype | `@derive(Copy)` and `@derive(Ordered)` are decided (decisions 15 and 16). `@derive(Eq, Hash, Debug)` for eligible fields. Later `Default`, serialization and deserialization | Reject resource duplication, private access violations and incompatible field requirements. Validate equality/hash agreement |
| Prototype | `SourceLocation` and `caller_location()` as a caller-sensitive default. `test` uses `expect.error`, `expect.equal`, `expect.approx`, option and boolean checks | Verify the caller line across wrappers. Remap paths and measure metadata size. Exclude test artifacts from normal outputs |
| Later | `meta.fields`, `meta.methods`, `meta.variants`, name and membership queries, then `comptime for` and controlled derivation | Enforce privacy, expansion limits and dependency invalidation. Avoid arbitrary interceptors, textual splicing and partial declarations |
| Later | `@requires`, `@ensures` with explicit violation semantics. Keep required memory checks in every build | Separate recoverable input errors, programmer invariants and optimizer facts. Measure checks and preserve side-effect order |

## Systems and tooling

- **Prototype.** [Automatic safety proofs](../plans/safety-and-effects.md#automatic-safety-proofs) use ordinary guards to remove redundant bounds checks. Preserve the first observable failure and keep every check whose safety is uncertain.
- **Prototype.** [Checked guarantees](../plans/safety-and-effects.md#checked-guarantees) let a function opt into `@no_alloc`, `@no_trap` or both. Include callees and cleanup. Reject unproven promises. These proposed attributes are outside the current language and independent of general `@requires` and `@ensures` contracts.
- **Prototype.** [`nex explain`](../plans/safety-and-effects.md#explaining-a-function) traces a decision to a guard, operation or callee. Check text and JSON against the same facts and measure the cost of collecting explanations.
- **Prototype.** Preserve separate freestanding `core`, allocator-backed `alloc` and hosted `std`. Support `nex check file.nex`, `nex run file.nex`, `nex build file.nex`, `nex fmt file.nex` and `nex test file.nex` before requiring a package. A manifest and lockfile describe package builds. Keep filesystem paths platform-aware and distinguish borrowed from owned paths. See [files and byte streams](file-io.md). A freestanding mode waits, and every program is hosted for now (decision 26).
- **Later.** Encapsulate lock release in a guard, with optional `with_lock`. Test propagation while holding a guard. Define synchronized shared access before introducing mutexes, reader/writer locks, thread-local storage, atomics, barriers, latches or semaphores. The proposed direction is in [threads](threads.md).
- **Later.** Explicit worker joins, scoped workers and cooperative stop tokens precede async tasks. A destructor that joins can block. Require transfer checks, cancellation cleanup and a rule for every live borrow at suspension. Study sender/receiver composition and explicit executors without requiring a global scheduler. Parallel algorithms are opt-in. Defer hazard pointers and read-copy-update to specialist libraries.
- **Later.** Compare automatic vectorization with fixed-lane `Vec<f32, 8>` and target-dependent `NativeVec<f32>`. Specify masks, selection, partial tails, checked loads and stores, alignment and CPU support. Measure scalar fallbacks, bandwidth and floating-point behavior before standardizing linear algebra APIs.

## Adoption tests

1. Check both success and failure paths through `File.open` and `file.close`. Verify exactly-once cleanup, a diagnostic on reuse, and distinct propagation and discard.
2. Run the decoder against empty, zero-length, truncated and valid inputs. Count allocations, compare addresses and inspect generated code for payload copies.
3. Compare a lazy iterator pipeline with an equivalent loop. Count allocations, code size and rebuild time alongside throughput. Test that mutation during a live iterator borrow is rejected.
4. Force allocator and format-buffer exhaustion. Verify unchanged owners where promised and no uninitialized reads or double destruction.
5. Compare incremental and clean results after changing a parameter mode, returned origin, generic body, derived field, compilation target or public re-export. Keep performance claims tied to measured builds.
