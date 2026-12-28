# Proposals

One row for every proposal. **Nothing here is binding** unless an [accepted decision record](../decisions) says so; what the language does today is in the [reference](../reference.md).

> **In progress.** [Closures](language/closures.md), [ownership](language/ownership.md), [operators](language/operators.md), the [collection designs](api/collections/), [allocation](api/allocation/), [text](api/text/), [system](api/system/) and [numbers](api/numbers/) are in the new layout. The other links point to where each entry is now.

**Keep** means the review found the language already has it, **P1** foundation work and **P2** follow-on work. **Core**, **Prototype**, **Later**, **Defer** and **Cut** are the feature catalogue's labels.

[Language features](#language-features) (70) · [API proposals](#api-proposals) (48) · [Compiler and tools](#compiler-and-tools) (7)

A `#` number marks one of the 42 rated features.

## Language features

### Values, types and literals

| Proposal | Rating | State |
|---|---|---|
| [let, var, const and inference](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Field literals with constant defaults](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Declared init constructors](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Cut | cut |
| [Positional struct shorthand](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Cut | cut |
| [Default i64 and f64 literals](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Package-level visibility](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Defer | proposed |
| [Fixed array literal inference](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Array repeat [value; count]](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| #55 [Configuration structs](feature-review.md#55-configuration-structs-keep) | Keep | exists |
| #63 [Transparent ID aliases](feature-review.md#63-transparent-id-aliases-keep) | Keep | exists |
| #64 [Single-field ID structs](feature-review.md#64-single-field-id-structs-keep) | Keep | exists |
| #69 [Private wrappers with checked constructors](feature-review.md#69-private-wrappers-with-checked-constructors-keep) | Keep | exists |
| #108 [Phantom type parameters](feature-review.md#108-phantom-type-parameters-keep) | Keep | exists |
| [Literal patterns, const-only module values](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Destructuring, if let, list patterns](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |

### Functions and calls

| Proposal | Rating | State |
|---|---|---|
| [Implicit receiver and method modes](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Expression bodies and computed properties](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Cut | cut |
| [Left-to-right direct initialization](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Call-site edit marker](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| #54 [Named optional parameters](feature-review.md#54-named-optional-parameters-p2) | P2 | not built |
| [Variadic ...values parameters](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Cut | cut |
| #6 [Explicit closures](language/closures.md) | P2 | not built |
| [Closure call permissions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |

### Control flow and errors

| Proposal | Rating | State |
|---|---|---|
| #1 [Exhaustive match](feature-review.md#1-exhaustive-match-keep) | Keep | exists |
| [Typed errors with ? and catch](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [One loop keyword, for](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Strict match arms and binding modes](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Compile-time errors for constant faults](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Optional assignment and implicit conversions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Defer | proposed |

### Operators and conversions

| Proposal | Rating | State |
|---|---|---|
| #36 [Equality operators](feature-review.md#36-equality-operators-p2) | P2 | not built |
| [Named float-to-integer conversions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Trapping and named integer arithmetic](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Operators and conversions](language/operators.md) | not rated | proposed |

### Ownership and borrowing

| Proposal | Rating | State |
|---|---|---|
| [Read, edit, take access modes](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Single-field moves from owned structs](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [No take or structs on views](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | cut |
| [drop block cleanup hook](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Field-precise borrowing in functions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Unclosed written File is an error](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Inferred origins of borrowed results](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Borrow elements; ViewMut as View](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Resource management](language/ownership.md) | not rated | proposed |
| [Memory safety](../plans/memory-safety.md) | not rated | proposed |
| #46 [items.swap(i, j)](feature-review.md#46-itemsswapi-j-p2) | P2 | not built |

### Generics and interfaces

| Proposal | Rating | State |
|---|---|---|
| #33 [Built-in @derive](feature-review.md#33-built-in-derive-p1) | P1 | not built |
| [Self in interfaces and written ordering](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Declared conformance and static dispatch](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [Separate impl blocks](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | exists |
| [Several constraints, where, associated types](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [impl Printable and dyn Printable](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [Total Ordered compare returning Order](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | decided, not built |

### Compile-time checks and effects

| Proposal | Rating | State |
|---|---|---|
| #31 [Bounded compile-time calls](feature-review.md#31-bounded-compile-time-calls-p2) | P2 | not built |
| #67 [Compile-time range checks](feature-review.md#67-compile-time-range-checks-p2) | P2 | `comptime assert` exists; interval check not built |
| [const and compile-time assertions](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| [comptime evaluation and comptime if](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Reflection and controlled derivation](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [@requires and @ensures contracts](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [Built-in attributes with fixed places](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | decided, not built |
| #8 [@no_alloc](feature-review.md#8-no_alloc-p1) | P1 | not built |
| #90 [Internal effect inference](feature-review.md#90-internal-effect-inference-p1) | P1 | analysis not built |
| [Automatic safety proofs](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Checked guarantees](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Safety proofs and `nex explain`](../plans/safety-and-effects.md) | not rated | proposed |

### Modules and tests

| Proposal | Rating | State |
|---|---|---|
| #115 [Explicit public re-exports](feature-review.md#115-explicit-public-re-exports-keep) | Keep | exists |
| #119 [Built-in unit test blocks](feature-review.md#119-built-in-unit-test-blocks-keep) | Keep | exists |

### Low level and C

| Proposal | Rating | State |
|---|---|---|
| [Layout and representation controls](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Zero-sized policy and marker types](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [C callback function pointers](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [C boundary exports and externs](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | decided, not built |
| [Trap ends the process](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |

## API proposals

### Collections and views

| Proposal | Rating | State |
|---|---|---|
| [Vec](api/collections/vec.md) | P1 (decision in ADR 0034) | accepted name, not built |
| [Views](api/collections/views.md) | not rated | proposed |
| [FixedBuffer and growable Vec](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Map](api/collections/map.md) | not rated | proposed |
| [Set](api/collections/set.md) | not rated | proposed |
| [Sorted map and set](api/collections/sorted-map.md) | not rated | proposed |
| [Priority queue](api/collections/priority-queue.md) | not rated | proposed |
| [Deque](api/collections/deque.md) | not rated | proposed |
| [Pool](api/allocation/pool.md) | not rated | proposed |
| #29 [Generational handles](feature-review.md#29-generational-handles-p2) | P2 | not built |
| #132 [Zero-copy decoding of borrowed slices](feature-review.md#132-zero-copy-decoding-of-borrowed-slices-p1) | P1 | exists |
| #10 [From-end indexing](feature-review.md#10-from-end-indexing-keep) | Keep | exists |
| #11 [Array spreads](feature-review.md#11-array-spreads-keep) | Keep | exists |
| [Array and Vec to view borrows](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | exists |
| #44 [swap](feature-review.md#44-swap-p2) | P2 | not built |
| #72 [Eager map insertion](feature-review.md#72-eager-map-insertion-p1) | P1 | not built |
| [Lazy iterator pipelines](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [Multidimensional borrowed views](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [Lazy map insertion with factory](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |

### Text and formatting

| Proposal | Rating | State |
|---|---|---|
| [Strings](api/text/string.md) | not rated | proposed |
| [Formatting](api/text/formatting.md) | not rated | proposed |
| #75 [Checked formatting to a writer](feature-review.md#75-checked-formatting-to-a-writer-p2) | P2 | not built |
| #76 [Formatting into fixed storage](feature-review.md#76-formatting-into-fixed-storage-p2) | P2 | not built |
| #77 [Explicit owned formatting](feature-review.md#77-explicit-owned-formatting-p2) | P2 | not built |
| #78 [Named interpolation inside format calls](feature-review.md#78-named-interpolation-inside-format-calls-p2) | P2 | not built |
| [Text types and raw literals](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Core | decided, not built |
| [Parsing and formatting APIs](api/text/parsing.md) | Prototype | proposed |

### Numbers, bytes and time

| Proposal | Rating | State |
|---|---|---|
| #2 [Duration](api/numbers/duration.md) | P2 | not built |
| #3 [Instant](api/numbers/instant.md) | P2 | not built |
| [Numeric helpers and constants](api/numbers/helpers.md) | Later | proposed |
| [Bit and endian operations](api/numbers/helpers.md) | Prototype | proposed |
| #97 [Compile-time layout queries](feature-review.md#97-compile-time-layout-queries-p2) | P2 | not built |
| [Fixed-lane SIMD](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |

### Memory and allocators

| Proposal | Rating | State |
|---|---|---|
| #124 [Explicit allocator parameters](feature-review.md#124-explicit-allocator-parameters-p1) | P1 | not built |
| [Box unique heap ownership](api/allocation/box.md) | Prototype | proposed |
| [Pluggable allocators with stable handles](api/allocation/allocator.md) | Prototype | proposed |
| [Arenas and scoped allocators](api/allocation/arenas.md) | Later | proposed |
| [Rc, Arc and Weak sharing](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| #43 [replace](feature-review.md#43-replace-p1) | P1 | not built |

### Files and concurrency

| Proposal | Rating | State |
|---|---|---|
| [Files and byte streams](api/system/files.md) | not rated | proposed |
| [Threads](api/system/threads.md) | not rated | proposed |
| [Lock guards and shared state](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |
| [Workers, stop tokens, then async](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Later | proposed |

### Usage patterns

| Proposal | Rating | State |
|---|---|---|
| #56 [Named wrappers](feature-review.md#56-named-wrappers-keep) | Keep | exists |
| #58 [Ordinary builders](feature-review.md#58-ordinary-builders-keep) | Keep | exists |
| #59 [Typestate builders](feature-review.md#59-typestate-builders-p2) | P2 | exists |
| #80 [Explicit startup initialization](feature-review.md#80-explicit-startup-initialization-keep) | Keep | exists |
| #86 [Caller-owned memo table](feature-review.md#86-caller-owned-memo-table-keep) | Keep | exists |

## Compiler and tools

### Analysis, diagnostics and tooling

| Proposal | Rating | State |
|---|---|---|
| #4 [nex explain](feature-review.md#4-nex-explain-p2) | P2 | command not built |
| #40 [Import quick fixes](feature-review.md#40-import-quick-fixes-p2) | P2 | quick fix not built |
| #93 [Explain inferred effects](feature-review.md#93-explain-inferred-effects-p2) | P2 | report not built |
| #96 [Automatic loop vectorization](feature-review.md#96-automatic-loop-vectorization-p2) | P2 | not built |
| #123 [Runtime assertion source context](feature-review.md#123-runtime-assertion-source-context-p2) | P2 | `assert` exists; source site not built |
| [Source locations and test expectations](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
| [Library layers, single files and packages](https://github.com/negexx/nex/blob/765a180/docs/language/features.md) | Prototype | proposed |
