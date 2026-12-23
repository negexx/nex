# Nex feature decisions

Draft 0.2 · 13 December 2026 · Language and library options

[Basic concepts](reference.md) · [Overview](../../Nex.md) · [Decision record](../decisions/0003-language-surface.md) · [Roadmap](../roadmap.md)

**Core** is a design commitment. **Prototype** identifies a candidate to validate in the compiler or library. **Later** requires a separate proposal and evidence. **Defer** keeps a competing design out of the initial language. None of these labels indicates a shipped feature. API spellings outside the core are illustrative.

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
| Core | Field literals initialize named storage. A field without a default is required. Reject duplicates, inaccessible fields and omissions | Check in source order. No hidden constructor calls behind aggregate braces |
| Prototype | Use a validated `Request(url: url, method: .get)?` via a declared `init` or named `File.open(path)?`. Retain builders for genuinely staged operations | Prove complete initialization before publication and cleanup of every initialized field on failure |
| Later | `struct Point(x: f32, y: f32)` could abbreviate fields. Require explicit storage and support named arguments | Compare with braced declarations. Avoid hidden fields captured from constructor parameters |
| Core | Implicit receiver, optional `self.field` for shadowing, `fn`, `edit fn`, `take fn` and receiver-free `static fn` | Check permission changes at every caller. Ownership and error modes participate in interface hashes |
| Prototype | `fn area() -> f32 => width * height` for short operations. Ordinary methods for fallible getters and validation | Avoid field syntax hiding arbitrary work. Consider restricted computed properties only after an effects model |
| Core | Left-to-right evaluation and direct initialization of fresh same-type results | Inspect IR for a 4 KiB return. Verify earlier temporaries are cleaned on a later failure. Count relocation of named locals separately |
| Core | Typed errors yield ordinary results. Use `?` at each step, `match`, lazy `catch` or explicit conversion | Check `read()?.decode()?` short-circuiting. No implicit exception runtime. Consider result combinators such as `map_error` for explicit conversion |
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

Of the rows below, `nex check` enforces moves (a use after a transfer, a partial move and a move of what the function does not own: NX0203, NX0210 and NX0211), mutable places (NX0207) and the view rules that need no loan (NX0206 for a `ViewMut` result with no edit origin, and NX0208). Inside one function it also enforces conflicts with a loan or a live view (NX0201, NX0203, NX0204 and NX0209) and views that outlive their owner (NX0202). It follows no loan through the result of a call yet, and NX0205 is not checked.

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | A default `read` shares, `edit` borrows exclusively, `take` transfers. Allow `Copy` for eligible values. Keep `try_clone(alloc)?` explicit | Reject implicit duplication of an owner, double cleanup and reads after a transfer. Closing consumes even on error |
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

- **Core.** Use declared conformance, signatures including receiver permissions and typed failure, static dispatch and independent checking of generic bodies. An unrelated method of the same name is insufficient. A consuming signature expresses more than the validity of a call expression.
- **Prototype.** Permit a separate `impl Closable for File` when the package owns the type or interface. Require one applicable implementation. Keep ordinary external utilities as namespaced functions. Defer unrestricted extension methods, universal function call syntax and argument-dependent lookup.
- **Prototype.** Support `<T: Ordered + Copy>` and multiple constrained parameters. Later add `where`, named combinations, associated types such as `Iterator.Item`, constants such as `T.max`, default methods and explicit resolution of conflicting defaults. Explore bounded compile-time predicates before arbitrary structural concepts.
- **Checked by `nex check` since slice 6.** Declared conformance with exact signatures and the privacy of the method (`Ordered` and `Copy` cannot be declared), constraints at every generic use, generic bodies against their constraints, `Ordered` for the integer types only, and a `Result` as a type argument of a generic that drops its value. `nex check --emit=instances` lists the instances that a package reaches. A compare method for `Ordered`, `@derive(Copy)`, associated types and `where` are not part of this version. See [conformance](reference.md#conformance) and the [constraints](reference.md#ordered-and-copy-constraints).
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
| Core | Borrowed `str`, owned `String`, arbitrary `View<u8>`, raw multiline literals and explicit validation at byte boundaries | UTF-8 validation may scan all bytes. A static text literal and a borrowed substring require no owned copy |
| Prototype | `i32.parse(text)?`, `u32.parse_prefix(text)?`, `format_into(storage, ...)?` and direct writer interpolation. `format(alloc, ...)?` produces owned text | Check literal format types at compile time. Test overflow, invalid digits, exact capacity and a short destination. Expose writer failures |
| Core | Fixed widths, binary and hexadecimal literals, readable `1_000_000` grouping. Ordinary overflow traps. Named `checked_add`, `wrapping_add`, `saturating_add` and `overflowing_add` support explicit policies | Compare boundary results in every build mode. Keep numerical narrowing explicit |
| Prototype | `to_bits`, `f32.from_bits`, endian byte conversions, bit counts, leading/trailing zeros, rotates, reversal, byte swap, power-of-two tests | Restrict reinterpretation to valid representations. Never turn arbitrary bits into owners, references or enum cases |
| Prototype | `PartialOrder` can report unordered comparisons. `Ordered` supports a total `compare` with `.less`, `.equal`, `.greater` | Test NaNs and signed zero. Require a total policy when sorting floats. Avoid adding a separate spaceship token |
| Prototype | Typed `Duration.seconds(30)`, monotonic `Instant.now()` and wall-clock `SystemTime` | Verify conversion overflow and clock source. Consider reserved `30s` and `250ms` later. Avoid arbitrary literal suffixes |
| Later | `clamp`, `gcd`, `lcm`, `midpoint`, `lerp`, `hypot`, numeric constants and platform calendar/timezone libraries | Test extreme integer midpoints and numerical error. Timezone data adds a versioned external dependency |

## Compile-time work and diagnostics

| Stage | Choice and alternatives | Cost or validation |
|---|---|---|
| Core | Target-width `const`, static module initialization and compile-time assertions with messages | Limit steps, recursion and memory. Reject hidden runtime initialization, ambient clock reads and undeclared inputs |
| Prototype | `comptime` evaluation, scoped local mutation, pure loops, `comptime if` for targets and known predicates, later `comptime fn` | Parse both branches. A size test alone cannot authorize arbitrary operations. Verify invalid predicates and reproducible caches |
| Prototype | Transparent aliases for tuples, arrays and callbacks. Distinct wrappers for domain IDs. `nameof`, `typeof` and layout queries | No runtime lookup needed. Retained strings occupy space. Check renaming, generic arguments and target layout |
| Prototype | `@must_use`, `@experimental`, `@deprecated`, `@export(C)` and `@repr(C)`. Later study `@inline`, `@noinline`, `@cold` and branch hints with profiles | Test diagnostic location and explicit discard. Keep ABI obligations separate from optimization hints |
| Prototype | `@derive(Copy, Eq, Hash, Debug)` for eligible fields. Later `Ordered`, `Default`, serialization and deserialization | Reject resource duplication, private access violations and incompatible field requirements. Validate equality/hash agreement |
| Prototype | `SourceLocation` and `caller_location()` as a caller-sensitive default. `test` uses `expect.error`, `expect.equal`, `expect.approx`, option and boolean checks | Verify the caller line across wrappers. Remap paths and measure metadata size. Exclude test artifacts from normal outputs |
| Later | `meta.fields`, `meta.methods`, `meta.variants`, name and membership queries, then `comptime for` and controlled derivation | Enforce privacy, expansion limits and dependency invalidation. Avoid arbitrary interceptors, textual splicing and partial declarations |
| Later | `@requires`, `@ensures` with explicit violation semantics. Keep required memory checks in every build | Separate recoverable input errors, programmer invariants and optimizer facts. Measure checks and preserve side-effect order |

## Systems and tooling

- **Prototype.** [Automatic safety proofs](../plans/safety-and-effects.md#automatic-safety-proofs) use ordinary guards to remove redundant bounds checks. Preserve the first observable failure and keep every check whose safety is uncertain.
- **Prototype.** [Checked guarantees](../plans/safety-and-effects.md#checked-guarantees) let a function opt into `@no_alloc`, `@no_trap` or both. Include callees and cleanup. Reject unproven promises. These proposed attributes are outside the current language and independent of general `@requires` and `@ensures` contracts.
- **Prototype.** [`nex explain`](../plans/safety-and-effects.md#explaining-a-function) traces a decision to a guard, operation or callee. Check text and JSON against the same facts and measure the cost of collecting explanations.
- **Prototype.** Preserve separate freestanding `core`, allocator-backed `alloc` and hosted `std`. Support `nex check file.nex`, `nex run file.nex`, `nex build file.nex`, `nex fmt file.nex` and `nex test file.nex` before requiring a package. A manifest and lockfile describe package builds. Keep filesystem paths platform-aware and distinguish borrowed from owned paths.
- **Later.** Encapsulate lock release in a guard, with optional `with_lock`. Test propagation while holding a guard. Define synchronized shared access before introducing mutexes, reader/writer locks, thread-local storage, atomics, barriers, latches or semaphores.
- **Later.** Explicit worker joins, scoped workers and cooperative stop tokens precede async tasks. A destructor that joins can block. Require transfer checks, cancellation cleanup and a rule for every live borrow at suspension. Study sender/receiver composition and explicit executors without requiring a global scheduler. Parallel algorithms are opt-in. Defer hazard pointers and read-copy-update to specialist libraries.
- **Later.** Compare automatic vectorization with fixed-lane `Vec<f32, 8>` and target-dependent `NativeVec<f32>`. Specify masks, selection, partial tails, checked loads and stores, alignment and CPU support. Measure scalar fallbacks, bandwidth and floating-point behavior before standardizing linear algebra APIs.

## Adoption tests

1. Check both success and failure paths through `File.open` and `file.close`. Verify exactly-once cleanup, a diagnostic on reuse, and distinct propagation and discard.
2. Run the decoder against empty, zero-length, truncated and valid inputs. Count allocations, compare addresses and inspect generated code for payload copies.
3. Compare a lazy iterator pipeline with an equivalent loop. Count allocations, code size and rebuild time alongside throughput. Test that mutation during a live iterator borrow is rejected.
4. Force allocator and format-buffer exhaustion. Verify unchanged owners where promised and no uninitialized reads or double destruction.
5. Compare incremental and clean results after changing a parameter mode, returned origin, generic body, derived field, compilation target or public re-export. Keep performance claims tied to measured builds.
