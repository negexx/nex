# Nex

**A proposed native systems language for writing fast software with explicit control over memory and resources.**

Design overview · Draft 0.2 · 13 December 2026

[Language reference](docs/reference.md) · [Proposals](docs/proposals/README.md) · [Design changes](docs/decisions/0003-language-surface.md)

Nex aims to make three questions easy to answer when reading a function. **Who owns the data? What can change? What work might this call perform?** The answers should be visible in the types, the operations at the call site and the contracts of the libraries involved.

The performance ambition is to compete with well-written C, C++ and Rust on native workloads. The usability ambition is to let people write ordinary code without routinely naming lifetimes, selecting a runtime or inspecting generated assembly to discover an allocation.

> **Project status**  
> This is a design proposal. All syntax, commands, diagnostics and measurements below describe intended behavior or experiments. A partial compiler exists: `nex check` checks names, types, results and ownership, and `nex build` compiles a subset for Windows x86-64, which includes `Vec` on the process heap and not `String`, floating point or generics. No benchmark result is claimed. “Core” identifies a proposed commitment, “prototype” identifies a hypothesis to test, and “later” identifies work outside the first implementation.

### Nex at a glance

| Question | Proposed answer |
|---|---|
| What does it produce? | Ahead-of-time compiled native libraries and executables |
| What is the default programming model? | Statically typed values, explicit mutation, functions, structs and tagged unions |
| Who manages memory? | Owners release resources deterministically. Borrowed views allow temporary access without copying data |
| What does the first prototype have to prove? | A safe zero-copy decoder can work across module boundaries and be called from C |
| What is the largest technical risk? | Making borrowing simple enough for everyday use while preserving safety and efficient data access |
| How will the project measure success? | Correctness tests, matched native benchmarks, feedback time after edits and evidence from real programs |

## Contents

1. [Purpose and scope](#purpose-and-scope)
2. [A first program](#a-first-program)
3. [Values, ownership and borrowing](#values-ownership-and-borrowing)
4. [Types, control flow and errors](#types-control-flow-and-errors)
5. [Memory, allocation and libraries](#memory-allocation-and-libraries)
6. [Generics and compile-time execution](#generics-and-compile-time-execution)
7. [Concurrency and foreign code](#concurrency-and-foreign-code)
8. [Compiler architecture](#compiler-architecture)
9. [Developer tools](#developer-tools)
10. [Feature costs and trade-offs](#feature-costs-and-trade-offs)
11. [Performance and verification](#performance-and-verification)
12. [Language and library priorities](#language-and-library-priorities)
13. [Roadmap and open decisions](#roadmap-and-open-decisions)
14. [Design references](#design-references)

## Purpose and scope

### Who Nex is for

Consider a developer maintaining a C++ application that processes millions of records. A new decoder needs to read untrusted lengths, avoid copying payloads and coexist with the existing application. That developer should be able to write one library in Nex, expose a small C interface, link it into the application and measure the result. Rewriting the application should be unnecessary.

This use case gives Nex a concrete starting point. It demands native code, predictable data layout at the boundary, safe views into existing memory, recoverable errors and competitive speed. It also gives a small team a practical way to evaluate a new language.

| First use cases | What they exercise |
|---|---|
| Binary parsers, codecs and text processing | Borrowed data, malformed input, low allocation rates |
| Native libraries for existing applications | C interoperability, stable external layouts, small deployment footprint |
| Command-line tools and build utilities | Startup, useful diagnostics, file I/O, iteration speed |
| Numerical loops and data processing | Contiguous storage, vectorization, bounds checks, floating-point rules |

Longer-term candidates include game engine subsystems, embedded applications and infrastructure services. Each introduces additional requirements, such as frame-time consistency, interrupt handling or scalable asynchronous I/O. GPU programming, a browser runtime, a full application framework and hard real-time guarantees fall outside the initial scope.

### How to resolve competing goals

1. **Preserve the meaning of safe code.** Optimized builds must respect ownership, checked operations and declared numerical behavior.
2. **Make consequential costs discoverable.** A programmer should be able to identify allocation, growth, copying, blocking, synchronization and dynamic dispatch through APIs and tools.
3. **Make common data operations fast.** Prefer contiguous storage, small values, direct calls and loops the optimizer can analyze.
4. **Keep the edit cycle short.** Checking code should work without running native code generation or a linker.
5. **Add complexity when a real program earns it.** A feature proposal should include a motivating example, a simpler alternative, its cost and a test that could justify rejecting it.

When these goals conflict, keep the safe behavior, expose the cost and investigate the slow path. For example, a bounds check that the compiler cannot prove redundant stays in a release build.

### What Nex borrows

| Influence | Idea worth adopting | Adaptation for Nex |
|---|---|---|
| C | Straightforward native interfaces and direct storage control | Declare external layout explicitly and isolate unchecked access |
| C++ | Deterministic cleanup and specialization | Constrain implicit behavior and keep cleanup rules small |
| Rust | Ownership, exhaustive matching, typed results and integrated tooling | Test a smaller set of rules for returning borrowed data |
| Zig | Explicit allocators, I/O interfaces and compile-time evaluation | Begin with narrow APIs and bounded constant evaluation |
| Swift, Hylo and Mojo | Value semantics, controlled transfer and tracking the source of views | Start with one owner per returned view and measure rejected programs |
| C# | Lightweight views over several kinds of storage | Separate the lifetime of a view from the location of its backing bytes |
| Go | Fast feedback and a consistent toolchain | Provide one driver and a separate check-only path |
| Kotlin, TypeScript and Python | Clear handling of absence, narrowing and readable everyday code | Use nominal types, local inference and ordinary control flow |

## A first program

Suppose a record starts with one unsigned byte giving the payload length. The remaining bytes may contain additional records. This function returns a view of the first payload.

```text
// src/records.nex

pub enum DecodeError {
    missing_length,
    truncated,
}

pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }

    let count = usize(input[0])
    let body = input[1..]

    if count > body.len {
        throw .truncated
    }

    return body[..count]
}
```

`View<u8>` describes a contiguous sequence of bytes. The view carries a start address and a length. It owns none of the bytes. Slicing produces another view. The conversion from `u8` to `usize` makes the index width explicit.

The order of operations matters. Checking the first byte before reading it handles empty input. Taking the suffix before checking the payload length avoids computing an unchecked end offset. As written, both error variants need only a tag.

| Input bytes in hexadecimal | Expected result |
|---|---|
| Empty input | `.err(.missing_length)` |
| `00` | An empty view |
| `03 4E 65 78 FF` | A view of `4E 65 78`, the bytes for “Nex”. The trailing byte remains outside the view |
| `03 4E 65` | `.err(.truncated)` |

The intended cost is constant work to locate the payload, zero heap allocations and zero payload bytes copied, including on failure. The returned descriptor and result tag still occupy space. Whether the optimizer eliminates redundant checks is a separate measurement.

### Tests in the same file

```nex
test "empty input" {
    expect.error(payload([]), .missing_length)
}

test "empty payload" {
    let bytes = payload([0])?
    expect.equal(bytes.len, 0)
}
```

The parameter supplies the element type of `[]`. The raw result gives `expect.error` its error type. A propagated failure fails the test. See [tests and diagnostics](docs/reference.md#tests-and-diagnostics).

### What the compiler should reject

```text
fn inspect(edit packet: Vec<u8>) -> usize throws(DecodeError) {
    let bytes = payload(packet)?
    packet.clear()
    return bytes.len
}
```

`clear` logically invalidates the contents even when the underlying allocation stays in place. The proposed checker rejects the mutation while the view remains live.

```text
error[NX0201]  cannot clear packet while the view named bytes is live

    let bytes = payload(packet)?
                        ^^^^^^ view starts here
    packet.clear()
    ^^^^^^^^^^^^^^ would invalidate the view
    return bytes.len
           ^^^^^^^^^ last use of the view

help  Save the length before clearing the packet.
```

A valid version retains only the information the caller needs.

```text
fn inspect(edit packet: Vec<u8>) -> usize throws(DecodeError) {
    let bytes = payload(packet)?
    let size = bytes.len
    packet.clear()
    return size
}
```

If decoding fails, `?` propagates the error before the clear. On success, the borrow ends at its last use. The original owner remains with the caller in both cases.

## Values, ownership and borrowing

### One owner, temporary access

**Core.** Every live resource with deterministic cleanup has an owner. Ownership can move. A moved value cannot be read, moved again or destroyed by its former owner. This is often called *affine ownership*. It permits a value to go unused and lets the compiler arrange cleanup.

| Form | Caller grants | Obligation |
|---|---|---|
| `data: T` | Temporary shared access | No conflicting mutation or destruction while borrowed |
| `edit data: T` | Temporary exclusive access | No overlapping access through another path until the borrow ends |
| `take data: T` | Ownership of a value | Callee returns it, transfers it or cleans it up |
| `take n: u32` | A copy of a `Copy` value | Original remains available |
| `View<T>` | Read-only access to a contiguous range | Storage and contents remain valid for the view |
| `ViewMut<T>` | Exclusive access to a range | Cannot be copied into a second active mutable view |

Parameter modes are declared. A call writes `edit` for an argument the callee can change, as in `scan(packet, edit report)`. It writes `take` before a named non-`Copy` argument that the callee takes, as in `destroy(take packet)`. It writes nothing for reading, such as `inspect(packet)`, or for a method receiver. An owning binding or assignment, and a `take fn` receiver, transfer a non-`Copy` owner implicitly. Scalars and other `Copy` types duplicate in value contexts; a struct is `Copy` only with `@derive(Copy)` and only when every field is. `let p = items[i]` borrows a non-`Copy` element, and `let edit p` borrows it for changes. A deep copy such as `clone(alloc)` remains explicit. A `ViewMut` parameter without `edit` is rejected. Changing a parameter mode is an API change. Show the consuming call in any subsequent use-after-move diagnostic.

A move transfers responsibility. Large inline values may still require moving bytes. The compiler should report expensive copies and moves it can identify. Construct same-type fresh results directly in their destination. Treat eliminating relocation of a named local as a separate optimization.

### Where a returned view comes from

**Prototype.** If a function takes one borrowed input that visibly holds data (a view, array, `Vec`, `String` or the receiver), a returned view inherits that source. Borrowing from any other struct parameter needs `from`. This explains the omitted lifetime annotation in `payload`. With multiple plausible sources, a public signature can identify one.

```text
fn select_field(input: View<u8>, edit scratch: Vec<u8>)
    -> View<u8> from input throws(DecodeError)
```

A caller can reuse `scratch` immediately after the call while continuing to read the result. The compiler checks the implementation against the declaration, including every early return. A view into scratch space or a local temporary would violate the contract.

The dependency must survive wrapping a view in `Result` or `Option`, matching it and deriving subviews. Export the dependency in the module interface so callers can be checked without reading the implementation.

If a function genuinely chooses between unrelated owners, the first version requires a different API. It can return a source identifier and a range, return an owned value or invoke a consumer while the chosen input is still borrowed. Record how often programmers need these workarounds before adding general lifetime parameters.

### Mutation, cleanup and failure

Start with conservative whole-owner borrowing. While a view into a growable buffer is live, an operation taking exclusive access to that buffer conflicts with the view. This catches reallocation, removal and logical invalidation. Within a function, different named fields do not conflict; the same field, array elements and `self` with one of its fields do. Signatures are unchanged, so a method call borrows what its signature says. A checked `split_at_mut` library primitive can grant two disjoint ranges after a single split-point check.

Resources are cleaned up in reverse initialization order on normal scope exit, early return and propagated errors. A partially built collection cleans up only initialized elements. Moving a resource cancels cleanup at the old location. A single field may be moved out of a struct the function owns, and the struct cannot be used as a whole until the field is assigned again. A type's custom cleanup is a `drop { }` block, which cannot be called, returns nothing and cannot fail; such a type allows no field move and is not `Copy`. `drop` always runs, exactly once for every value, and `close()` marks what it released so that `drop` can check. Letting a written `File` go on a successful path without `close()` is an error.

A destructor can run arbitrary work. Programs that must handle a failed file flush should call a fallible `finish` or `close` explicitly. Cleanup provides a fallback for releasing resources. A fatal trap aborts execution and carries no promise of running destructors.

### The safety boundary

Safe Nex should prevent use after free, double destruction, reads of uninitialized values and unchecked out-of-bounds memory access. These goals assume correct compiler behavior and correct implementations of trusted primitives and foreign contracts. Resource leaks, excessive memory use, logic bugs and deadlocks remain possible.

Arbitrary stored borrows (including local structs that hold views), self-referential values, mutable global state and references captured by escaping closures are outside the first safe subset. Requiring an explicit workaround is preferable to accepting a program whose lifetime the checker cannot establish.

## Types, control flow and errors

### Everyday syntax

**Core.** Use braces for blocks, `let` for immutable bindings initialized at runtime or earlier, `var` for mutable bindings, `const` for required compile-time values, `fn` for functions and `pub` for exported declarations. Infer local types from expressions. Public parameter types and non-void returns are explicit. An omitted return type means `void`. A field default is a constant. A bare field name in a method that also names something outside it is an error. `for` is the only loop, with `break` and `continue`. Only `_` catches everything in `match`; `match edit x` lends payloads for changes and `match take x` moves them out. Modules follow files, imports bind names explicitly and only the library root publishes package exports.

By [convention](docs/reference.md#names-and-identifiers), use `PascalCase` for types and `snake_case` for functions, variables, fields, modules, enum cases and constants. For example, `DecodeError.missing_length` names a case of `DecodeError`.

### Calls and bindings

```nex
const block_size = 4_096

struct Counter {
    count: usize,

    fn is_empty() -> bool {
        return count == 0
    }

    edit fn reset() {
        count = 0
    }
}

fn main() throws(IoError) {
    var counter = Counter { count: block_size }
    counter.reset()
    let file = File.open("records.bin")?
    file.close()?
}
```

Assume `File` and `IoError` are in scope. Methods have an implicit receiver. A name that could be both a field and something outside the method is an error; write `self.count` or rename. A plain method reads, `edit fn` mutates and `take fn close()` consumes even on failure. Use `Type.member` for associated operations, `value.member` for instance access and `module.name` for imported declarations. Hosted fallible main reports an unhandled error and exits with status 1 after normal cleanup. Success exits with 0. See [entry points](docs/reference.md#the-main-function).

```text
struct UserId { value: u64 }
struct OrderId { value: u64 }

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

`UserId` and `OrderId` have the same fields but distinct identities. Adding a variant to `Lookup` makes incomplete matches fail to compile. A pattern can expose the relevant payload only in the matching branch.

Prefer structs, enums, functions and composition. Defer class inheritance, implicit user-defined conversions other than a declared `from` case, open-ended operator overloading and implicit dynamic dispatch. Add constrained interfaces when generic code needs them.

### Data representation and arithmetic

| Area | Proposed rule | Consequence |
|---|---|---|
| Integers | Fixed-width signed and unsigned types, plus target-sized `usize` and `isize` | Serialization code must choose widths and byte order explicitly |
| Ordinary integer arithmetic | Trap on overflow in every build mode. Offer checked, wrapping and saturating operations by name. An operation that constants alone show must fail is a compile error | Some operations need extra checks. Programmers can choose different semantics explicitly |
| Literals and conversions | An untyped integer literal is `i64`, a float literal `f64`. `T(x)` converts without loss; narrowing and float-to-integer conversion are named. Bit operators and shifts need parentheses where they mix | `let x = 5` is accepted. Conversions that can change a value are visible |
| Floating point | Begin with `f32` and `f64`. Preserve documented evaluation rules by default | Reassociation and relaxed approximations need explicit permission. Cross-platform bit identity requires separate validation |
| Arrays | `[T; n]` stores a fixed number of elements inline | No allocator is required. `[value; count]` repeats a `Copy` value. A large local array can exhaust the stack |
| Indexing | Indexing checks bounds. A fallible `get` returns `Option` | Use fallible access for uncertain input. Keep unchecked access inside audited primitives |
| Text | `str` is a borrowed, valid UTF-8 sequence. `String` owns its bytes | Byte offsets require valid character boundaries for text slicing. Use byte views for arbitrary data |
| External data | Native layout is private unless explicitly specified | Define wire encodings independently from in-memory structs |

### Absence, errors and traps

- `Option<T>` represents a value that may be absent. Safe references are non-null. A non-null pointer may use its unused null representation for `.none` where the target and layout contract permit it.
- A failing function is declared only with `throws(E)`; `-> Result<T, E>` in a signature is an error. `Result` stays a type for bindings, fields and generics. Omitting `-> void` in `fn save() throws(IoError)` gives `Result<void, IoError>`. Success returns the payload or falls through for void. `throw .failed` returns the error variant. A raw call yields the result. No exception unwinding is required.
- Use `?` per fallible step, handle the raw result with `match` or `catch`, or write `_ = save()` to explicitly ignore it. `catch` next to an operator needs parentheses, as in `base + (load() catch 0)`. A bare unhandled result is an error. Conversion between error domains must be declared: `?` wraps an error only through a case that the error enum marks `from`.
- A trap represents a violated program invariant. It terminates the first runtime with a diagnostic when possible. Malformed files, I/O failures and allocation exhaustion should have recoverable APIs.

Use a single recoverable-error mechanism initially. An error enum containing an offset and a reason can be allocation-free. A large error payload can enlarge every returned result. Format human-readable messages at the outer boundary, where the application can choose an output buffer and a language.

## Memory, allocation and libraries

### Make growth visible

**Core.** The minimal environment requires no tracing collector, global allocator, automatic reference-counting regime or background scheduler. An application can add managed facilities explicitly. A platform may still need startup code, compiler support routines, a trap handler and a system linker.

A borrowed view, a fixed array and a growable buffer serve different purposes. Their names and APIs should tell the programmer when memory can move.

```text
fn append_marker(edit bytes: Vec<u8>) throws(AllocError) {
    bytes.reserve(1)?
    bytes.push_reserved(0xFF)
}
```

Here `reserve(1)` requests space for one **additional** byte. It may grow the allocation and must leave the original buffer intact on failure. `push_reserved` uses existing capacity and traps if the caller violated its precondition. A normal convenience operation such as `push` can combine both steps.

A growable container needs access to a compatible allocator when it reallocates and when it is destroyed. For the prototype, store a stable allocator handle in the owning container and restrict these handles to implementations that outlive the container. Measure the extra space and indirect calls. Caller-owned fixed storage suits contexts that cannot pay those costs. Scoped arena handles need an explicit lifetime rule before they can safely escape. The first `Vec` of the compiler stores such a handle, and the only one that a program can get is the process heap; nothing about the extra space or the indirect calls is measured yet.

### Allocation strategies

| Strategy | Good fit | Cost or failure mode |
|---|---|---|
| Caller-provided slice | Decoders, serialization, temporary output | Capacity limits and explicit handling of insufficient space |
| Inline fixed-size storage | Small bounded collections | Larger enclosing values and possible stack pressure |
| General allocator | Dynamic collections and independent lifetimes | Fragmentation, allocation failures and variable latency |
| Arena, later | A batch of records or compiler syntax nodes | Memory retained until reset. Every dependent view must end before reset |
| Explicit shared ownership, later | Long-lived objects with multiple independent owners | Reference traffic, possible cycles and synchronization for shared threads |

For a graph with deletion, try a table of nodes and handles containing a slot and generation. Validate the handle on lookup. Specify identity across tables, stale-handle behavior and generation wraparound. That keeps the cost local to graph operations.

### Library layers

| Layer | Proposed contents | Assumptions |
|---|---|---|
| `core` | Scalar operations, slices, arrays, options, results, basic iteration and formatting into existing storage | No required heap or operating system |
| `alloc` | Growable buffers, owned text, maps and allocation interfaces | An allocator supplied by the program or an owning object |
| `std` | Files, clocks, processes, terminal I/O and later networking and threads | A hosted environment with platform services |
| Packages | Codecs, frameworks, specialized containers and domain tools | Explicit dependencies and documented platform requirements |

Pass I/O services into code that needs them. A test can substitute a reader that returns short reads or a clock that advances by a chosen amount. Ordinary pure functions such as `payload` should require no service object.

Explicit parameters improve visibility, but a function can call other code or use an allocator stored in an object. A future `noalloc` contract would need to check reachable calls, indirect dispatch, cleanup and foreign declarations. Until then, publish allocation behavior in library documentation and test it with a counting allocator.

## Generics and compile-time execution

### Start with one code generation strategy

**Prototype.** Type-check generic bodies against their declared constraints. Generate machine code for the concrete instances a program uses, a technique called *monomorphization*. Cache instances and report their code size. Use this same strategy for debug and release builds initially.

```text
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}
```

A constraint tells the checker which operations are available. An ordinary call with two `u32` values can become a direct comparison. The compiler should reject a type that cannot provide the requested ordering. A user type is ordered by `@derive(Ordered)` or a written `compare(other)`. `f32` and `f64` stay unordered. Map keys use `@derive(Key)`.

### When sharing code makes sense

A generic routine that copies a sequence of bytes may be shareable across many types. A routine that destroys elements or compares values may need type-specific behavior. Sharing can save compilation time and executable space at the cost of extra information passed to each call, possible indirect dispatch and fewer optimization opportunities.

Equal size alone is insufficient. A non-null 64-bit pointer has a spare representation for absence. A full-range `u64` already occupies every 64-bit pattern. Arrays of their optional forms can therefore have different strides. A shared implementation must account for the layouts of derived types, alignment, cleanup, calling conventions and operations used by the body.

**Later.** Compare specialization against shared implementations for measured sources of code growth. Keep language behavior identical across build modes. An inline hint should never silently select different ownership or arithmetic rules.

### Bounded compile-time work

Begin with literals, arithmetic, array lengths and calls to a restricted set of pure constant functions. Evaluate with the target's integer widths and report the source expression on overflow. Set limits on evaluation steps, recursion depth and memory. A failed limit should point to the expensive expression.

General compile-time execution, type construction and reflection can wait. If introduced, declare all file inputs, include the target and compiler version in cache keys and prohibit ambient clock, network and random input during constant evaluation. Reproducible output also depends on the linker, dependency graph and build environment.

## Concurrency and foreign code

### Concurrency in stages

**Later.** Start the language prototype with single-threaded safe code. When the ownership model is stable, the first concurrent API should transfer an owned value to a worker and join the worker to recover its result.

1. Require that a transferred value and its reachable resources are safe to use on the destination thread. A unique owner can still contain a thread-affine handle.
2. Reject a transfer while the caller retains a live borrow. Prevent use of the moved value after transfer.
3. Add scoped parallel work over proven disjoint slices. All workers must finish before the parent storage can be reused or destroyed, including on failure.
4. Introduce locks, atomics and explicit sharing only after specifying visibility, ordering, cancellation and cleanup. An internal lock must protect every access to its associated mutable state.

Region isolation, actors and green threads are cut. Async syntax needs an independent case. Closures are the first delayed feature to design once borrowing works.

### C interoperability

**Prototype.** Support one documented target ABI first. A practical starting point for the current development environment is Windows x86-64 using the Microsoft calling convention and object format. Add Linux x86-64 as the second target to expose accidental platform assumptions.

The record decoder exposes this C-facing wrapper. The source is the `payload` decoder with one exported function.

```nex
@export(C)
pub fn nex_payload_size(input: View<u8>) -> usize throws(DecodeError) {
    let body = payload(input)?
    return body.len
}
```

`nex build` writes a header beside the library with this declaration.

```c
#include <stddef.h>
#include <stdint.h>

int32_t nex_payload_size(
    const uint8_t *input,
    size_t input_len,
    size_t *out
);
```

The wrapper returns 0 on success, 1 for a missing length, 2 for truncation and 3 for a detectable invalid argument: a null `out`, a null input with a nonzero length or a length above `PTRDIFF_MAX`. It writes `out` only on success. A null input is permitted only with zero length, and is then an empty view. The caller must supply valid storage for all non-null ranges and a writable, aligned output separate from the input. No thread may change the input during the call. The wrapper retains no pointers.

This API returns a scalar and writes through a caller-owned pointer. It avoids exporting a Nex enum, string or slice layout. It cannot verify every foreign pointer. The trusted adapter validates what it can, constructs a short-lived view and calls the safe implementation.

Test the C boundary in both directions. Check sizes, alignment, field offsets, calling conventions and return values with a native C compiler. An `@export(C)` function may also take `View<T>` and `ViewMut<T>`, which the compiler writes as pointer and length in a C header; types C cannot express are rejected. `Ptr<T>` and `PtrMut<T>` cover other cases, and C functions are declared by hand with `@extern(C)`. A trap ends the process, inside a C host too; nothing unwinds across the boundary. A hook that the host may set for logging is not built. Callbacks use a C function pointer type, written `CFn(A, B) -> R` for the moment, and take only top-level functions. The checks on views built from C input are settled for `View<u8>` only ([ADR 0035](docs/decisions/0035-c-exports.md)), which is also the only view an export may take today. Wider views, `ViewMut`, `Ptr<T>`, `@extern(C)` and callbacks are not built.

Treat variadic functions, cross-language unwinding and direct C++ class interoperability as separate projects.

### Unsafe operations

Use a narrow `unsafe { }` block or `unsafe fn` for raw pointer dereferencing, unchecked memory operations and calls whose contracts cannot be expressed in safe types. Continue ordinary type checking inside that boundary. Document why each operation has valid storage, alignment, lifetime and access permissions.

A safe public wrapper must enforce the assumptions on behalf of every safe caller. If the caller must uphold an unchecked condition, keep the API unsafe. A package report should identify unsafe sites and foreign dependencies for review.

## Compiler architecture

### Implementation proposal

Build the first compiler in **C++23** with CMake, Ninja and CTest. A dedicated backend translates a small typed Nex intermediate representation (IR) through LLVM's native C++ API. Direct access to LLVM's optimization, debug information and target APIs motivates the choice. The compiler team takes responsibility for C++ lifetimes, build times and compatibility with the chosen LLVM release. Nex's own ownership rules and C interface stay unchanged.

Keep LLVM headers, types and linkage private to the backend so the checker builds independently. Use RAII, stable typed IDs and explicit source-buffer ownership inside the compiler. A small test interpreter will check the decoder subset before native code generation. See the [compiler architecture](docs/architecture.md), [implementation decision](docs/decisions/0002-cpp23-compiler.md) and [roadmap](docs/roadmap.md).

| Stage | Responsibility | Useful output for developers |
|---|---|---|
| Source and parsing | Read UTF-8, tokenize, recover from syntax errors and keep source ranges | Syntax tree, formatting and precise diagnostics |
| Names and modules | Resolve imports, visibility and declarations | Public interface and dependency graph |
| Type checking | Infer local types, validate calls, constraints, conversions and matches | Typed program and editor information |
| Control flow | Make branches, initialization, moves, early returns and borrow sources explicit | Inspectable per-function control flow |
| Ownership checking | Compute live accesses, check conflicts and validate returned views | Explanations of where each borrow starts and ends |
| Cleanup and lowering | Insert cleanup on the correct paths, lower checked operations and instantiate reachable generics | Intermediate code with explicit costs |
| Native generation | Translate valid operations and proven facts to LLVM, optimize and emit objects | IR, assembly, per-function sizes and timings |
| Link and package | Resolve libraries, startup code, external symbols and debug information | Executable or library with a dependency report |

Only emit optimizer assumptions such as non-overlapping access when the language rules and the particular operation justify them. A mistaken assumption can change program behavior in optimized builds. The compiler should retain source locations through lowering so a trap or profiler sample leads back to the original code.

### Incremental builds

Partition work by module and function. Cache parsed sources, checked interfaces, relevant generic bodies and native objects separately. Distinguish the following edits in both the design and benchmarks.

- **Private implementation change.** Recheck the edited function and regenerate affected objects. Reuse dependent checks when the exported contract is unchanged.
- **Public signature or layout change.** Invalidate all consumers that relied on the changed facts.
- **Generic or inlined body change.** Regenerate downstream instances even if the public signature stayed identical.
- **Target or flag change.** Invalidate affected layouts, constant results and native artifacts.

A cached build must agree with a clean build. Test this by applying sequences of edits, compiling both ways and comparing diagnostics and observable behavior. Add parallel work after establishing correct dependency tracking.

### Build modes

| Mode | Intended behavior |
|---|---|
| `check` | Parse, resolve, type-check and verify ownership without emitting native objects |
| `debug` | Prioritize short builds, source-level debugging and useful trap messages |
| `release` | Optimize native code while preserving checked semantics |
| `size`, later | Optimize for deployed code size and report the throughput trade-off |

Offer link-time optimization and profile-guided optimization as explicit experiments once normal release builds are reliable. Record profile provenance and compare total build cost against the measured runtime benefit.

## Developer tools

### One command-line entry point

The proposed `nex` driver shares compiler services with the editor. The first useful workflow should fit in a terminal.

```sh
nex new records
cd records
nex check
nex test
nex run
nex build --release
```

| Proposed command | Purpose | Stage |
|---|---|---|
| `nex check --json` | Structured diagnostics with codes, ranges, related locations and fix suggestions | First checker |
| [`nex explain`](docs/plans/safety-and-effects.md#explaining-a-function) | Show why checks remain or can be removed and whether a function can allocate or trap | Developer release prototype |
| `nex build`, `nex run` | Build or execute the selected target | First native output |
| `nex test` | Run unit tests, examples and expected compilation failures | First native output |
| `nex new` | Create a conventional project | Initial developer release |
| `nex fmt` | Format code consistently | Earlier than the developer release; stage not yet set |
| `nex build --timings` | Show analysis, code generation, linking and cache reuse | Before compiler optimization |
| `nex build --emit=ir`, `--emit=asm` | Inspect lowered operations and generated instructions | Performance work |
| `nex bench`, `nex size` | Run a repeatable workload and attribute code size by module and generic instance | Performance work |
| `nex lsp` | Provide editor navigation, hover and diagnostics | Earlier than the first plan; stage not yet set |
| `nex doc` | Generate API documentation | After interfaces stabilize |
| `nex add`, `nex update` | Select dependency versions and update the lockfile explicitly | After local packages |

For automated tools, diagnostic identifiers and a versioned JSON schema matter more than English message stability. A suggested edit should carry the source revision it applies to. A formatter should be deterministic and preserve comments. A second formatting pass should make no changes.

### Project and package layout

```text
records/
  nex.toml          # package identity, targets and direct dependencies
  nex.lock          # exact resolved dependency versions and content hashes
  src/
    lib.nex         # public API
    main.nex        # optional command-line application
  tests/
    decode.nex
  benches/
    records.nex
  build/            # generated output and local caches
```

Start with local packages, explicit imports and one manifest format. Sources live in `src/`; files in `tests/` and `benches/` import the package as an outside user does. A later registry needs version selection, integrity checks, offline builds and a documented update policy. Avoid automatic execution of arbitrary dependency build scripts in the first package manager. Generate C headers for supported exported types before attempting to import arbitrary system headers.

## Feature costs and trade-offs

The estimates below assume a small team reusing a native backend. **Low** means a change mostly local to one component. **Medium** spans several compiler or library components. **High** requires coordinated semantic, diagnostic and testing work. **Very high** introduces a new analysis, execution model or major toolchain subsystem. These are relative engineering judgments, not elapsed-time estimates.

| Feature | Runtime or storage cost | Build and implementation cost | Main compromise |
|---|---|---|---|
| Nominal types and local inference | Usually no extra runtime representation | Low to medium. Resolve constraints and explain ambiguous expressions | More explicit conversions |
| Tagged unions and matching | Tag, possible padding and branches | Medium. Check coverage and moves in each arm | Large payloads can inflate all variants |
| Ownership and deterministic cleanup | Cleanup calls, possible state flags and physical moves | High. Track state across every exit | Some resource patterns need restructuring |
| Borrowed slices and returned views | Descriptor, remaining bounds checks, possible register pressure | High. Track source and last use across branches | Conservative rejection of valid code |
| Explicit allocators and I/O | Handle storage and possible indirect calls | Medium. Design consistent library contracts | More parameters and lifetime responsibilities |
| Static generic specialization | Fast direct calls, possible instruction-cache pressure | Medium to high. Repeated machine code and debug information | Longer builds and larger binaries |
| Shared generic code | Metadata, indirect calls and possible layout work | Very high. Verify when sharing is valid | Reduced specialization opportunities |
| Constant evaluation | No runtime evaluation of computed constants. Generated tables occupy space | Medium initially, high for unrestricted execution | More work before the program runs |
| C interfaces | Normal call costs, validation and any required conversions | High across targets. Maintain ABI tests and adapters | Some contracts remain trusted |
| Thread transfer and isolation | Scheduling and communication still cost time | Very high. Reason about aliases, ordering and failures | Restrictions on shared mutable designs |
| Incremental compiler and editor | No direct application overhead | High. Persistent caches, memory use and invalidation tests | More compiler states to maintain |

### Costs that can surprise users

A zero-allocation function can still copy a megabyte. A constant-time operation can block on a lock. A generic abstraction with no indirect calls can cause instruction-cache misses. A function that merely returns can trigger a chain of destructors.

For that reason, library documentation should describe the dimensions that matter for each operation. For `buffer.reserve`, document when it allocates, how many elements might move, which views it invalidates and what remains true after failure. For `payload`, document the returned view's source, length validation and absence of copying.

### Where a small team should spend its time

Prioritize the ownership checker, diagnostics, conformance tests and one reliable native target. Reuse a platform linker, debugger, profiler and C compiler. Budget ongoing work for backend updates, platform differences, library compatibility and regression testing. A public package registry and multiple native backends would add permanent operational and maintenance responsibilities.

## Performance and verification

### What counts as competitive

Compare complete implementations that perform the same work with the same input validation, error behavior, data layout and CPU features. The following are **proposed acceptance targets** for deciding what to investigate. They are intentionally limited to named workloads.

| Question | Initial target | How to test it |
|---|---|---|
| Can Nex process caller-owned data cheaply? | Zero heap allocations and zero payload copies in `payload` on every path | Count allocator calls, verify view addresses and inspect generated code |
| Can native loops rival established languages? | Within 5% of the fastest equivalent C, C++ or Rust throughput on selected steady-state loops | Compare checksums, generated instructions, vectorization and repeated timings |
| Are the ownership rules usable? | The decoder and ordinary resource-management examples require no unsafe user code or named lifetime parameters | Compile positive and negative examples across module boundaries |
| Is the edit cycle short? | Warm `nex check` under one second at p95 on a defined 10,000-line multi-module fixture after a private edit | Publish the fixture, machine and cache state. Measure edit-to-executable separately |
| Is deployment lean? | Explain every mandatory linked component. No mandatory heap, collector or scheduler in a freestanding core test | Inspect sections, symbols and dependencies. Separate debug information from shipped code |
| Are optimized builds trustworthy? | Identical specified behavior across checkable reference cases, debug and release execution | Compare outputs, failure paths and cleanup events under randomized tests |

The 5% threshold is an investigation trigger. If results vary more than the proposed difference, improve the experiment before ranking implementations. A particular executable size or speed ratio should never become a universal language promise.

### What a hot loop should look like

```text
enum MathError { length_mismatch }

fn add(a: View<f32>, b: View<f32>, edit dst: ViewMut<f32>)
    throws(MathError) {
    if a.len != dst.len || b.len != dst.len {
        throw .length_mismatch
    }

    for i in 0..dst.len {
        dst[i] = a[i] + b[i]
    }
}
```

The half-open range visits every valid output index. The input ranges may overlap each other. Exclusive access to the output prevents it from overlapping either input during the loop. An in-place operation such as adding a vector to itself through an output alias would need a different API.

The length test and access rules give the optimizer a chance to remove repeated checks and process multiple elements per instruction. Look for both in the emitted code. If a large input saturates memory bandwidth, increasing the vector width may produce little speedup. Test both cache-resident and streaming inputs.

### Benchmark suite

| Program | Vary | Record |
|---|---|---|
| Record decoder | Empty, truncated, short and full records, mixed randomly | Records per second, failure cost, copied bytes and allocations |
| Vector addition and reduction | Array length, alignment, cache residency and allowed floating-point rules | Elements per second, memory bandwidth and remaining checks |
| Vec of owned resources | Growth pattern and injected allocation failure at each allocation point | Copies, peak memory, latency and exactly-once cleanup |
| Graph with deletions | Node churn, stale handles and traversal locality | Lookup time, memory per node and rejected stale accesses |
| C boundary | Scalar calls, small records and batches using the same external library | Time per call, conversions and data movement |
| Generic multi-module application | Type count, private edit, public change and generic body change | Cold and warm times, peak compiler memory, cache hits and code size |

Publish inputs, expected outputs, compiler versions, target CPU, flags, link mode, hardware and raw timing samples. Use warm-up where appropriate and repeat runs in varied order. Report median and p95 alongside the number of samples. Measure startup separately from steady-state throughput. Show each workload, including regressions, before any aggregate score.

### Correctness before speed

Maintain tests for programs that must compile **and** programs that must fail. A negative test should check the diagnostic code and relevant location. A failure caused by an unrelated syntax error should fail the test suite.

| Test | Expected outcome |
|---|---|
| Return a view into a local array | Reject the returned borrow |
| Save the length, clear the owning packet and return the saved integer | Accept |
| Clear the packet before the view's last use | Reject the conflicting access |
| Transfer an owner on one branch and read it after the branches merge | Reject unless every continuing path restores ownership |
| Fail halfway through constructing a collection | Clean up initialized elements exactly once |
| Reserve beyond addressable capacity | Return an error before arithmetic wraps or storage changes |
| Change a generic body in another module | Rebuild affected instances and agree with a clean build |

Use generated inputs to test the parser, type checker and decoder. Compare the decoder against a small reference implementation for every possible one-byte length and boundary case. Test unsafe library internals with available memory diagnostics. Treat crashes in the compiler and disagreements between build modes as release blockers for the affected feature.

## Language and library priorities

[Feature decisions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) tracks the C# 12–14 and C++11–26 options, their costs, alternatives and validation. These are Nex language and library influences. The compiler stays on C++23.

- **Core.** Specify evaluation order, direct construction, checked arithmetic, borrowed UTF-8, contextual literals and precise cleanup before optimizing. Prefer declared interfaces and static calls. Keep implicit conversions limited to safe built-in borrows, literal typing and a declared `from` case at `?`.
- **Prototype.** Test bounded constant evaluation, fixed-capacity collections, allocation-free parsing and formatting, allocator failure, caller locations and a single-file workflow. Prioritize actual users of each API.
- **Later.** Compare lazy iteration with hand-written loops, borrowed callbacks with specialization, and portable SIMD with automatic vectorization. Require explicit evidence before adding reflection, async execution, richer sharing or parallel scheduling.

## Roadmap and open decisions

### Milestones

| Stage | Deliverable | Exit condition |
|---|---|---|
| 0 · Semantics | Short language reference, ownership examples and expected diagnostics | A reviewer can predict which sample programs compile and explain why |
| 1 · Checker | Parser, modules, type checking, control flow, view origins, built-in result types and `nex check` | Accept the decoder and reject stale views, escaping locals and use after move across modules |
| 2 · Native library | One LLVM target, scalar arithmetic, slices, result layout, traps and C exports | A C test host calls the Nex decoder, checks all outcomes and measures allocations |
| 3 · Usable core | User-defined resource types, cleanup, generic constraints, buffers, allocation errors and tests | A growable collection survives injected failures without leaks or double cleanup |
| 4 · Developer release | Manifest, formatter, test runner, incremental builds, documentation and timing reports | A fresh checkout builds and tests the sample package with documented commands |
| 5 · Performance and portability | Second target, benchmark reports, optimizer validation and C ABI tests | Publish comparable results and explain material regressions |
| 6 · Expansion | Evaluate thread transfer, richer view rules, code sharing and bounded metaprogramming independently | Each addition solves a measured problem and passes its own safety and performance tests |

This sequence describes dependencies. It makes no commitment to release dates. The first credible demonstration is a native library that can process existing buffers without copying, explain an invalid borrow and return a useful error to a C caller.

### Decisions to revisit with evidence

| Question | Working choice | Evidence that would change it |
|---|---|---|
| How much lifetime syntax should users see? | Infer one source, declare ambiguous dependencies | Real libraries routinely need values borrowed from several owners |
| How precise should mutation checking be? | Protect the whole owner, except different named fields within a function; provide checked splitting | Correct algorithms repeatedly need unsafe workarounds for independent fields |
| How should containers remember allocation policy? | Store a stable allocator handle | Many small containers show excessive overhead or require scoped allocators |
| Should generic implementations share code? | Specialize reachable instances | Timings and size reports identify repeated code generation as a dominant cost |
| Should the compiler have another backend? | One native backend plus check-only mode | Native code generation dominates the edit cycle after caching and link improvements |
| When is automatic shared ownership justified? | Explicit library types only | Representative programs spend disproportionate effort managing shared graphs |
| What should become stable first? | Source semantics for the core and the documented C boundary | Real integrations need a stronger compatibility contract than source and C interoperability provide |

Before declaring a stable release, document language compatibility, package versioning, supported platforms, the memory model and which layouts are public. Keep compiler internals, native Nex-to-Nex ABI and experimental features free to evolve until users have a demonstrated need for stability.

## Design references

The [feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) records the costs and priorities of proposed features. [ADR 0002](docs/decisions/0002-cpp23-compiler.md) explains the compiler toolchain choice.

- *Systems Language Feature Cost Analysis* surveys candidate features and language ecosystems.
- *Language Design Review* checks central claims, identifies misleading comparisons and proposes experiments.

Selected primary references explain the mechanisms that informed the proposal.

- [Rust lifetime elision](https://doc.rust-lang.org/reference/lifetime-elision.html) and [vector borrowing](https://doc.rust-lang.org/book/ch08-01-vectors.html) provide a baseline for the returned-view experiment.
- [Mojo interior origins](https://mojolang.org/releases/v1.0.0/) and [Swift region-based isolation](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0414-region-based-isolation.md) illustrate distinct approaches to invalidation and transfer.
- [Zig's I/O interface](https://ziglang.org/download/0.16.0/release-notes.html) and [C# ref structs](https://learn.microsoft.com/en-us/dotnet/csharp/language-reference/builtin-types/ref-struct) inform the library boundaries.
- [Rust monomorphization](https://rustc-dev-guide.rust-lang.org/backend/monomorph.html), [Go's generics implementation](https://go.googlesource.com/proposal/+/master/design/generics-implementation-dictionaries-go1.18.md) and [Rust's code sharing experiment](https://goals.rust-lang.org/2026/polymorphization.html) describe trade-offs behind the generic code generation proposal.
- [Rust's compiler performance survey](https://blog.rust-lang.org/2025/09/10/rust-compiler-performance-survey-2025-results/) motivates separating interactive checking, rebuilding and linking in the Nex benchmark suite.
