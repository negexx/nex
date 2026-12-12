# Nex design decisions and alternatives

Companion to [Nex.md, Draft 0.1](../Nex.md) · 12 December 2026

**My recommendation is to test the borrowing model before committing to the rest of the language.** Build a checker that accepts the record decoder, rejects a live view across `packet.clear()` and explains both results across module boundaries. Then compile the decoder into a native library and call it from C. If normal code frequently needs an extra copy or an unsafe workaround, revisit the borrowing rule before adding more syntax.

This guide compares 150 decisions across 13 topics. Each comparison gives the recommended option first, explains why it fits Nex, and gives a benefit and a cost for each of three approaches. Alternatives compete for the same decision or development priority. Some can coexist in a mature implementation.

The recommendations assume a small compiler team, a Windows development host, native integration with existing code, and equal concern for safe behavior and predictable costs. They are engineering judgments. No comparative compiler benchmarks have been run. A different first customer could change the order substantially.

## Where I would start

| Decision | Recommendation | When a different choice wins |
|---|---|---|
| [Memory model](#b1-resource-ownership) | One owner, temporary views and deterministic cleanup | If long-lived shared graphs dominate real programs, test explicit shared ownership or a managed library before expanding the borrow checker. |
| [Returned views](#b10-source-of-a-returned-view) | Infer one source and name it when ambiguous | If returning either of two buffers is common, compare a conservative two-source rule with named lifetimes. Count extra copies as well as annotations. |
| [Generic code](#f2-generic-machine-code) | Specialize reachable instances and measure | If repeated machine-code generation dominates build time or binary size, share selected bodies. A slow linker alone is weak evidence for changing generics. |
| [Compiler language](#i1-implementation-language) | C++23 | Rust becomes attractive if host lifetime defects outweigh binding costs. Go favors frontend iteration when native integration is secondary. |
| [Code generator](#i4-native-backend) | LLVM | Test Cranelift if object generation dominates edit-to-run latency. Test C output if distributing LLVM becomes the largest deployment obstacle. |
| [Initial platform](#h1-first-target) | Windows x86-64, then Linux x86-64 | Reverse the order if Linux becomes the primary development and deployment environment. |
| [Development sequence](#m1-first-implementation-order) | Checker first, a narrow native demo next | Probe the compiler and linker earlier if installation or host integration is uncertain. Keep the probe separate from the language feature list. |

## How to read the recommendations

- **Nex.md** is the baseline. Each entry links to the relevant heading and gives line numbers from the reviewed draft. Repeated decisions appear once. Examples and tests are grouped by the policy they illustrate.
- **The bold first row is my recommendation.** For concurrency and other deferred areas it means what to try when that stage arrives.
- **Additional proposal** labels a choice left open or described less precisely in the overview. The [draft master plan](specs/2026-12-12-nex-master-plan.md) describes the sequence of work. [ADR 0002](decisions/0002-cpp23-compiler.md) records the accepted compiler implementation choice.
- For a shorter review, read [B for the safety model](#b-ownership-and-views), [I for the technology stack](#i-compiler-stack), and [L for how to tell whether the choices work](#l-performance-and-correctness). Each chapter opens with direct links to individual comparisons.

## Decision index

| Chapter | Comparisons | What it covers |
|---|---:|---|
| [A. Product and priorities](#a-product-and-priorities) | 9 | Initial customers, native output, runtime and priorities |
| [B. Ownership and views](#b-ownership-and-views) | 21 | Argument modes, origins, aliasing, invalidation and cleanup |
| [C. Types and syntax](#c-types-and-syntax) | 20 | Identity, inference, declarations, math, data layout and text |
| [D. Errors and failure](#d-errors-and-failure) | 7 | Absence, propagation, recovery, diagnostics and traps |
| [E. Memory and libraries](#e-memory-and-libraries) | 12 | Allocation, buffers, graphs, I/O and standard library boundaries |
| [F. Generics and compile-time work](#f-generics-and-compile-time-work) | 8 | Constraints, specialization, sharing, evaluation and reproducibility |
| [G. Concurrency](#g-concurrency) | 7 | Transfer, workers, isolation, synchronization and suspension |
| [H. Targets and foreign interfaces](#h-targets-and-foreign-interfaces) | 10 | Windows, Linux, C contracts and unsafe operations |
| [I. Compiler stack](#i-compiler-stack) | 10 | C++23, CMake, LLVM, IR, bootstrap, linking and debugging |
| [J. Compiler passes and builds](#j-compiler-passes-and-builds) | 14 | Source mapping, dataflow, caching and optimization profiles |
| [K. Developer tools and packages](#k-developer-tools-and-packages) | 15 | CLI, editor, formatting, testing and distribution |
| [L. Performance and correctness](#l-performance-and-correctness) | 12 | Benchmarks, acceptance thresholds, fault injection and conformance |
| [M. Delivery and compatibility](#m-delivery-and-compatibility) | 5 | Sequencing, cost estimates, release gates and stability |

## A. Product and priorities

What should a small team prove before committing to a general-purpose language? The first adopter should be able to use one Nex component inside an existing application.

[A1 First users](#a1-first-users) · [A2 Execution model](#a2-execution-model) · [A3 First demonstration](#a3-first-demonstration) · [A4 Who controls the runtime](#a4-who-controls-the-runtime) · [A5 Safety versus speed](#a5-safety-versus-speed) · [A6 How to expose costs](#a6-how-to-expose-costs) · [A7 Default data organization](#a7-default-data-organization) · [A8 Which domains wait](#a8-which-domains-wait) · [A9 Feature admission](#a9-feature-admission)

### A1. First users

[Nex.md](../Nex.md#purpose-and-scope) · 45–56

A library has a measurable job and a small adoption cost. Follow with command-line tools and numerical loops to test usability and speed separately.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Native components and data processing** | An existing host supplies realistic data and comparison code | Foreign integration is required early |
| Standalone tools first | Users can install a complete product | Startup and file handling can dominate the language experiment |
| Services first | Exercises real concurrency and long-lived workloads | Requires networking, scheduling and operations tooling early |

### A2. Execution model

[Nex.md](../Nex.md#purpose-and-scope) · 18–21

The first caller needs a linkable artifact and predictable startup. Ahead-of-time (AOT) compilation lets the host call the decoder without loading a code generator or interpreter. A bytecode VM becomes more attractive if portable plugins replace native libraries as the first product.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Native AOT libraries and executables** | Direct native calls and no compilation at startup | Separate builds per target and longer links |
| Just-in-time compilation | Can specialize using live execution profiles | Adds warm-up, executable memory management and runtime dependencies |
| Portable bytecode interpreter | Compact distribution and a simple execution reference | Interpreter dispatch and a required host complicate the native goal |

### A3. First demonstration

[Nex.md](../Nex.md#a-first-program) · 81–120

A length-prefixed decoder exercises failure, bounds, returned borrows and C integration in a few lines. The one-byte length also makes every length testable.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Zero-copy record decoder** | Tests the riskiest interaction with a tiny input space | Says little about sustained numerical throughput |
| Vector addition kernel | Simple comparison of generated instructions | Avoids ownership transfer and malformed records |
| Small command-line application | Exercises packaging and usability | File I/O can hide copying and complicate attribution |

### A4. Who controls the runtime

[Nex.md](../Nex.md#purpose-and-scope) · 56, 262

A library entering a C process should not demand control of the process. Allow optional services and document any startup, trap or arithmetic helpers.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Small core with opt-in services** | Works in hosts with their own runtime policies | More setup for application authors |
| Always-linked managed runtime | Uniform allocation and scheduling facilities | Forces runtime obligations on every consumer |
| Separate hosted and bare-metal dialects | Each audience gets tailored defaults | Libraries, semantics and tests can diverge |

### A5. Safety versus speed

[Nex.md](../Nex.md#purpose-and-scope) · 58–66

Keep a single observable contract across builds so a passing debug test still has meaning in production. Optimize checks away when their success is proven.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Checked safe operations in all profiles** | Stable failure behavior and simpler debugging | Residual branches and code size |
| Debug-only checks | Fewer instructions on some optimized paths | Bad inputs can behave differently in production |
| Require static proof for every operation | Eliminates runtime checks for accepted programs | Ordinary input-dependent indexing may require proofs or major restructuring |

### A6. How to expose costs

[Nex.md](../Nex.md#purpose-and-scope) · 60–64, 484–488

A parser author needs to see where storage grows. Put the signal at expensive operations, then use reports for compiler-dependent moves and dispatch.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit APIs plus inspection tools** | Helps code review and performance diagnosis | Contracts and tools need maintenance |
| Fully implicit optimizations | Concise everyday code | Small edits can introduce invisible allocations |
| Mandatory cost annotations on every call | Supports precise auditing | Annotation churn and difficult summaries for generic calls |

### A7. Default data organization

[Nex.md](../Nex.md#purpose-and-scope) · 62, 511–531

The initial loops traverse consecutive bytes or numbers. Choose a default that makes this cheap and offer other structures as libraries.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Contiguous values and direct calls** | Good locality and visible targets for inlining | Growth may relocate data |
| Individually boxed objects | Stable addresses while allocations live | Extra allocation, indirection and fragmented traversal |
| Structure of arrays by default | Efficient passes over selected fields | Whole-record operations and foreign layouts become more complex |

### A8. Which domains wait

[Nex.md](../Nex.md#purpose-and-scope) · 56

GPU, web, application frameworks and hard real-time systems each change the acceptance tests. Establish one CPU implementation before taking on a second execution model.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **CPU libraries first, specialist targets later** | One debugging and performance baseline | Early users lack those domains |
| CPU and GPU from day one | Exposes memory-space and parallel layout needs early | Requires device execution, tooling and synchronization rules |
| Hosted and hard-real-time variants together | Reveals hidden allocation and latency early | Requires bounded execution and platform analysis before basic semantics settle |

### A9. Feature admission

[Nex.md](../Nex.md#purpose-and-scope) · 64, 574–588

Each major extension gets a failing real example, a cheaper workaround and a measurable criterion. This is especially important when several mechanisms solve overlapping problems.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Evidence before expansion** | Limits long-term compiler and compatibility costs | Unusual use cases may wait |
| Adopt popular features by default | Familiar surface for new users | Adoption statistics give little information about interaction costs |
| Freeze a minimal language immediately | Stable learning and implementation target | First users may be stuck with avoidable workarounds |

[Back to the decision index](#decision-index)

## B. Ownership and views

A view is a temporary way to access existing storage. Its origin is the owner whose storage must stay valid. The analysis below keeps three issues distinct — who releases the bytes, who may mutate them and how long a view may live.

[B1 Resource ownership](#b1-resource-ownership) · [B2 Access permissions](#b2-access-permissions) · [B3 Argument modes](#b3-argument-modes) · [B4 Call-site spelling](#b4-call-site-spelling) · [B5 Copy policy](#b5-copy-policy) · [B6 Cost of moving large values](#b6-cost-of-moving-large-values) · [B7 Slice representation](#b7-slice-representation) · [B8 Mutable views](#b8-mutable-views) · [B9 End of a borrow](#b9-end-of-a-borrow) · [B10 Source of a returned view](#b10-source-of-a-returned-view) · [B11 Results with several possible owners](#b11-results-with-several-possible-owners) · [B12 Origins across APIs](#b12-origins-across-apis) · [B13 Mutation precision](#b13-mutation-precision) · [B14 Disjoint edits](#b14-disjoint-edits) · [B15 Stored views](#b15-stored-views) · [B16 Self-referential objects](#b16-self-referential-objects) · [B17 Escaping captures](#b17-escaping-captures) · [B18 Mutable global state](#b18-mutable-global-state) · [B19 Cleanup order](#b19-cleanup-order) · [B20 Partial moves](#b20-partial-moves) · [B21 Fallible cleanup](#b21-fallible-cleanup)

### B1. Resource ownership

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 162–175

The buffer, file and lock cases all need a clear cleanup responsibility. Affine ownership allows transfer or ordinary scope exit without requiring explicit consumption on every path.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **One movable owner with automatic cleanup** | No general liveness scan or per-copy counts | Shared object relationships need a deliberate representation |
| Tracing garbage collection | Easy sharing and cycles | Heap tracing and uncertain resource release timing |
| Automatic reference counting | Local reclamation after the last strong reference | Retain and release traffic plus cycle policies |

### B2. Access permissions

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 166–173

With two input views and one output, inputs may overlap, but output writes must never change unread inputs. Enforce this independently of storage location.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Shared reads or exclusive edits** | Static conflict detection and useful optimization facts | Rejects some valid aliasing patterns |
| Dynamic borrow guards | Accepts aliases resolved at runtime | Checks, state storage and possible runtime failure |
| Immutable data with functional updates | Sharing requires little coordination | Efficient in-place edits require uniqueness analysis or rebuilding data |

### B3. Argument modes

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 166–175

Keep the caller's ownership visible in public contracts. A parameter that consumes a file must be distinguishable from a temporary reader without opening its body.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit `read`, `edit` and `take` parameters** | Reviewable permissions and stable interfaces | More words and concepts |
| Infer permissions from the function body | Short declarations | Private edits can unexpectedly break callers |
| Reference-wrapper types everywhere | Permissions can compose inside generic types | Routine signatures expose more type and lifetime detail |

### B4. Call-site spelling

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 175

Use `move` for ownership transfer and `edit` for mutable free-function arguments. Permit ordinary method syntax to borrow its receiver. This is a readability compromise worth testing.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Mark transfers and free-function edits** | Most losses of ownership stand out | Mutating methods may be less obvious |
| Require markers on receivers too | Uniform audit of mutation | Fluent sequences become noisy |
| Infer all modes at calls | Very compact code | A signature change can consume a value without a local cue |

### B5. Copy policy

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 171–177

Allow cheap scalar copies. Require explicit deep copies such as `try_clone(alloc)` so duplicating a buffer can fail visibly.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Small approved copies, explicit clones** | Simple arithmetic and visible allocation | Users need to learn which types copy |
| Move everything, including integers | One uniform rule | Ordinary expressions need repeated duplication |
| Implicit copy-on-write | Cheap sharing before the first edit | A later write may allocate and copy unexpectedly |

### B6. Cost of moving large values

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 177 · **Additional proposal**

Transfer responsibility semantically and let the implementation construct directly in the destination when possible. A move of a large inline array can still move many bytes.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Value moves with cost reports** | Preserves inline layout and optimization freedom | Requires inspection for large transfers |
| Box every large value | Cheap pointer moves | Allocation, indirection and a size threshold |
| Make large objects immovable | Stable addresses and no implicit relocation | Construction and container APIs need placement rules |

### B7. Slice representation

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 109–120, 172–173

A start address and element count work for stack arrays, external buffers and owned allocations. Bounds travel with the view while ownership stays separate.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Contiguous pointer and length** | Constant-time slicing without copying payloads | Descriptor takes space and requires a lifetime proof |
| Pointer and end pointer | Convenient iteration to a sentinel address | Length and empty-range rules need careful definition |
| Owner handle plus offsets | Can re-resolve after some storage changes | Needs an owner lookup and range validation |

### B8. Mutable views

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 172–173, 196

A second mutable view must be a temporary reborrow or a proven disjoint split. Duplicating the descriptor must not duplicate write permission.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Distinct noncopyable `ViewMut<T>`** | Makes exclusivity explicit in APIs | Two view types and conversion rules |
| One view type with permission parameters | Generic algorithms can abstract over permissions | Larger constraint and inference machinery |
| Immutable views and owner methods only | Simple sharing rules | Writing through a subrange requires repeated owner calls |

### B9. End of a borrow

[Nex.md](../Nex.md#a-first-program) · 122–158

Saving `bytes.len` should let the caller immediately clear the packet. Track the final reachable use, including implicit cleanup uses and branches.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Last-use analysis** | Accepts ordinary sequential code | Control-flow analysis and harder explanations |
| End at the enclosing block | Easy to implement and predict | Requires artificial blocks to release views |
| Explicit end operation | Programmer controls release points | Extra syntax and checks for every later use |

Compare the [Rust borrow checker’s dataflow approach](https://rustc-dev-guide.rust-lang.org/borrow-check.html).

### B10. Source of a returned view

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 179–188

Infer the only eligible input. With scratch space and input together, let the API say `from input` and check every return. This lets callers reuse scratch immediately.

Consider two signatures with similar inputs. The first promises that a result depends only on the input. The second can select either argument.

```text
fn field(read input: View<u8>, read scratch: View<u8>) -> View<u8> from input
fn longer(read a: View<u8>, read b: View<u8>) -> View<u8> from a or b
```

The second spelling illustrates an **alternative outside the draft**. Test it if real callers frequently copy data to work around this limitation. A simple implementation keeps both inputs borrowed while the returned view lives. That makes the function easier to write, at the price of blocking edits to the unselected input.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **One source with local elision** | Short common signatures and precise reuse | Cannot express every lifetime relationship |
| Named lifetime parameters | Encodes relationships among several arguments | More concepts, inference and diagnostic work |
| Call-only views | Very small escape analysis | Direct zero-copy returns need offsets or callbacks |

Useful baselines are [Rust lifetime elision](https://doc.rust-lang.org/reference/lifetime-elision.html) and its [vector mutation example](https://doc.rust-lang.org/book/ch08-01-vectors.html).

### B11. Results with several possible owners

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 192

For a function selecting either of two buffers, use an explicit source identifier and range initially. Tie it to the correct buffer, validate before use and count the workarounds.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit source and range, or owned fallback** | No general multi-origin solver | Manual identity handling or copying |
| Borrow both inputs until the result expires | Simple conservative rule for either source | Pins an unused input and may block edits |
| Path-sensitive union of origins | Can recover precision after matching | Complex reasoning across branches, generics and calls |

### B12. Origins across APIs

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 188–190

Preserve the origin through `Result`, `Option`, pattern matches and subviews. Export it with the interface so a caller can check a separately compiled decoder.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Checked interface summary** | Independent verification and useful diagnostics | Summary format and invalidation rules |
| Analyze all function bodies together | Precise whole-program knowledge | Poor fit for binary libraries and fast edits |
| Treat all arguments as borrowed by every result | Easy conservative checking | An unrelated scratch buffer can stay locked |

### B13. Mutation precision

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 196

Forbid an exclusive operation on a buffer with a live view, even when capacity is spare. Clearing contents invalidates a logical view without reallocating. Count false rejections separately.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Protect the whole owner initially** | Small, explainable conflict rule | Disjoint field edits can fail |
| Field-sensitive borrowing | Accepts independent field mutations | Needs projection tracking through moves and calls |
| Interior origins and operation-specific invalidation | Can distinguish metadata edits from element invalidation | Each container operation needs a verified invalidation contract |

See [Mojo’s description of experimental interior origins](https://mojolang.org/releases/v1.0.0/) for a more precise model.

### B14. Disjoint edits

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 196, 342

A checked split is a small trusted primitive. Validate the split point once and return two nonoverlapping views tied to the same owner.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Library `split_at_mut`** | Useful for chunked algorithms and parallel work | Caller must structure work around partitions |
| Compiler range proofs | Natural indexing when the proof succeeds | Solver complexity and brittle failures |
| Temporary copied partitions | Simple independent ownership | Extra memory, copying and merge logic |

### B15. Stored views

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 206

Support local and returned borrows first. Long-lived structures can retain owners or validated offsets while we collect use cases for lifetime-bearing fields.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Defer arbitrary borrowed fields** | Bounds the first escape analysis | Zero-copy trees need deliberate representation |
| Lifetime parameters on structs | Efficient persistent borrowed structures | Relationships spread through containing types |
| Shared backing buffer plus indices | Independent slices can live longer | Retention and ownership accounting |

### B16. Self-referential objects

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 206 · **Additional proposal**

Store offsets into owned data where possible. A move can invalidate an internal address even if the outer object's lifetime is correct.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Exclude safe self-references initially** | Ordinary moves remain simple | Some intrusive structures need special adapters |
| Pinned storage and staged initialization | Stable address for internal references | Restrictions on movement and destruction |
| Indirect storage through a stable owner | Move the handle freely | Extra allocation or indirection |

### B17. Escaping captures

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 206 · **Additional proposal**

Only permit captures whose lifetime the checker can prove. Require owned state for callbacks that survive the call until richer analysis exists.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Defer escaping borrowed captures** | No hidden extension of local lifetimes | Callback APIs may need an owned context |
| Scoped closure types | Permit efficient temporary borrowed captures | Need escape contracts checked through generic calls |
| Heap-lift captured variables | Convenient delayed execution | Shared lifetime and mutation machinery |

### B18. Mutable global state

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 206 · **Additional proposal**

Route shared dependencies through parameters or an application-owned context. This also makes test substitution possible without resetting a process.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **No mutable globals in the first safe subset** | Clear alias roots and isolation between tests | More plumbing |
| Synchronized global cells | Convenient process-wide services | Initialization order and contention |
| Thread-local state | No ordinary cross-thread sharing | Hidden dependencies and per-thread initialization |

### B19. Cleanup order

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 198

Release live resources in reverse initialization order on normal and error exits. Track initialized fields or elements and cancel cleanup after a move.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Compiler-inserted deterministic cleanup** | Handles early returns and partial construction | Control-flow edges, possible flags and destructor latency |
| Explicit deferred actions | Cleanup sites visible in source | Users can omit or misorder actions |
| Strict linear consumption | Every resource must be handled explicitly | Branch-heavy code needs more disposition logic |

Compare [Rust’s destructor and drop-scope rules](https://doc.rust-lang.org/reference/destructors.html).

### B20. Partial moves

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 198

A custom destructor can assume its object is intact. Initially prevent removal of individual fields unless a method restores a valid value.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Reject partial moves from custom-drop types** | Simpler destructor invariant | Extraction may require replacement or a special method |
| Track each live field at cleanup | More flexible decomposition | Destructors must handle partially moved states |
| Ban all partial moves | Simplest state tracking | Ordinary struct destructuring becomes restrictive |

### B21. Fallible cleanup

[Nex.md](../Nex.md#values-ownership-and-borrowing) · 200

A failed flush must reach the caller. Use explicit `finish` or `close` for reporting and a fallback destructor for remaining live resources. Define the post-failure ownership state per API.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Fallible finish plus fallback release** | Separates reporting from resource reclamation | Callers must remember finish for durable output |
| Implicitly propagate destructor errors | Reduces forgotten completion calls | Needs rules for multiple failures during returns |
| Mandatory explicit close on every path | Failure is always visible | Heavy control-flow burden for simple resources |

[Back to the decision index](#decision-index)

## C. Types and syntax

Syntax choices are easier to revise than ownership, layout or error propagation. Prefer the shortest spelling that still makes public contracts clear. The examples in Nex.md illustrate a proposed grammar.

[C1 Typing discipline](#c1-typing-discipline) · [C2 Type identity](#c2-type-identity) · [C3 Type inference boundary](#c3-type-inference-boundary) · [C4 Blocks and declarations](#c4-blocks-and-declarations) · [C5 Binding mutability](#c5-binding-mutability) · [C6 Visibility and modules](#c6-visibility-and-modules) · [C7 Data abstraction](#c7-data-abstraction) · [C8 Variants and narrowing](#c8-variants-and-narrowing) · [C9 Conversions](#c9-conversions) · [C10 Operators](#c10-operators) · [C11 Dispatch](#c11-dispatch) · [C12 Integer widths](#c12-integer-widths) · [C13 Integer overflow](#c13-integer-overflow) · [C14 Floating-point semantics](#c14-floating-point-semantics) · [C15 Ordering floating values](#c15-ordering-floating-values) · [C16 Arrays and ranges](#c16-arrays-and-ranges) · [C17 Indexing](#c17-indexing) · [C18 Text encoding](#c18-text-encoding) · [C19 Text ownership](#c19-text-ownership) · [C20 Native and wire layout](#c20-native-and-wire-layout)

### C1. Typing discipline

[Nex.md](../Nex.md#types-control-flow-and-errors) · 19, 79, 212

Validate operations before native lowering. For a systems library, unknown runtime types complicate layout and make it harder to predict which code runs.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Static typing** | Compile-time feedback and known value representations | More declarations and less open-ended data manipulation |
| Dynamic typing | Easy exploration and heterogeneous data | Runtime tags, dispatch or speculative optimization |
| Gradual typing | Incremental adoption at dynamic boundaries | Conversions and runtime checks where guarantees differ |

### C2. Type identity

[Nex.md](../Nex.md#types-control-flow-and-errors) · 212–235

A user identifier passed to an order lookup should fail despite identical fields. Use nominal structs and reserve structural matching for explicitly designed interfaces.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Nominal types** | Domain distinctions survive representation changes | Adapters for equivalent shapes |
| Structural records | Easy interoperability among independently defined records | Unrelated identifiers can match |
| Branded aliases over primitives | Compact domain distinctions | Extra rules for retaining brands through operations |

### C3. Type inference boundary

[Nex.md](../Nex.md#types-control-flow-and-errors) · 212

Infer locals while requiring public parameter and result types. This keeps private edits from silently changing contracts and gives the editor stable boundaries.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Local inference and explicit exports** | Readable callers and predictable module checking | More public declarations |
| Global inference | Minimal annotation in dense code | Nonlocal errors and dependency invalidation |
| Explicit types everywhere | Straightforward diagnostics and review | Repeated types obscure routine expressions |

### C4. Blocks and declarations

[Nex.md](../Nex.md#types-control-flow-and-errors) · 212

Braces plus `fn`, `let` and `var` give clear block boundaries and familiar search terms. The spelling is a provisional preference, not a speed optimization.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Braced blocks and keyword-led declarations** | Easy to locate declarations and recover after errors | Some punctuation and vertical space |
| Significant indentation | Compact visual structure | Whitespace changes can alter grouping |
| Explicit closing keywords | Clear named block endings | More tokens and repeated boilerplate |

### C5. Binding mutability

[Nex.md](../Nex.md#types-control-flow-and-errors) · 212

Make reassignment visible with `var`. Keep that separate from the authority to mutate through an `edit` parameter, which concerns the referent.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Immutable `let`, mutable `var`** | Readers can rule out rebinding quickly | Two declaration forms |
| Mutable by default with `const` | Short for state-heavy code | Accidental changes have fewer barriers |
| Single assignment everywhere | Simple reasoning about prior values | Loops and incremental construction need other forms |

### C6. Visibility and modules

[Nex.md](../Nex.md#types-control-flow-and-errors) · 212, 387, 464

Export deliberately with `pub` and import names explicitly. This bounds the public dependency graph used for separate checking.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Private by default and explicit exports** | Small public API and visible dependencies | Additional declarations for reexports |
| Public by default | Low friction for small programs | Accidental API commitments |
| Separate signature files | Strong boundary and easy API review | Risk of drift and repeated declarations |

### C7. Data abstraction

[Nex.md](../Nex.md#types-control-flow-and-errors) · 235

Small value records and functions fit buffers and descriptors. Compose records and introduce constrained interfaces only where several implementations need the same operation.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Structs and composition** | Predictable data organization and targeted reuse | Forwarding methods can be repetitive |
| Class inheritance | Reusable behavior and open hierarchies | Base initialization and layout rules complicate movement |
| Prototype delegation | Flexible runtime composition | Indirect lookup and mutable shape semantics |

### C8. Variants and narrowing

[Nex.md](../Nex.md#types-control-flow-and-errors) · 214–233

Only a matching branch can use a payload. Adding a variant should identify every match that now lacks a case. Require a deliberate wildcard for catch-all behavior.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Tagged unions and exhaustive matches** | Missing cases become actionable diagnostics | Tags, padding and source changes when variants grow |
| Tag and separate payload managed manually | Full representation control | Tag and value can disagree |
| Open interface per variant | Third parties can add cases | Harder to prove every case handled |

### C9. Conversions

[Nex.md](../Nex.md#types-control-flow-and-errors) · 235, 241

Make even the decoder's widening to `usize` clear. Distinguish lossless conversions from fallible narrowing in the reference before adding shortcuts.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit conversions** | Widths and possible loss are visible | Noise in mixed-width math |
| Implicit lossless widening | Cleaner arithmetic | Overload selection and signedness rules grow |
| User-defined implicit conversions | Smooth integration of numeric wrappers | Hidden calls and ambiguous conversions |

### C10. Operators

[Nex.md](../Nex.md#types-control-flow-and-errors) · 235, 307–318

Reserve operators for built-ins and tightly defined constraints such as ordering. Keep operations that may allocate or block as named calls.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Limited operator vocabulary** | Predictable meaning and limited resolution work | Less concise vector and matrix libraries |
| Open operator overloading | Domain-specific mathematics looks natural | Resolution and hidden work are harder to audit |
| Named functions for all operators | Uniform call and lookup rules | Common formulas are harder to read |

### C11. Dispatch

[Nex.md](../Nex.md#types-control-flow-and-errors) · 235, 307–326

Prefer concrete calls in ordinary code. Require an explicit boundary for runtime polymorphism when plugins or heterogeneous collections justify it.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Static default with optional explicit indirection later** | Visible dispatch and inlining opportunities | Specialized code can grow |
| Virtual dispatch by default | Extensible implementations behind uniform interfaces | Indirect calls can obstruct optimization |
| Closed enum dispatch only | Exhaustive cases and no vtable | Adding a third-party implementation requires changing the enum |

### C12. Integer widths

[Nex.md](../Nex.md#types-control-flow-and-errors) · 241

Use fixed widths for file formats and pointer-sized types for indexing. Require an explicit byte order at the data boundary.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Fixed widths plus `usize` and `isize`** | Clear storage and natural array indexing | Conversions and target-aware tests |
| One default machine integer | Simpler arithmetic signatures | Formats can change with target width |
| Arbitrary precision by default | Exact mathematical integers | Variable storage and allocation costs |

### C13. Integer overflow

[Nex.md](../Nex.md#types-control-flow-and-errors) · 242

Length and capacity mistakes must not silently wrap. Use recoverable checked operations for external input, explicit wrapping for modular math and saturation for clamps.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Trap by default across profiles** | Stable failure and easy detection | Checks can cost instructions or inhibit transforms |
| Wrap by default | Predictable modular arithmetic | Accidental underallocation or invalid counters |
| Return an optional on every arithmetic operation | All overflow is explicitly recoverable | Error propagation dominates common formulas |

### C14. Floating-point semantics

[Nex.md](../Nex.md#types-control-flow-and-errors) · 243, 318, 529–531

Start with `f32` and `f64`, document rounding and contraction, and require opt-in for reassociation. A reduction can change its answer when reordered.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Conservative default with explicit relaxation** | More predictable numerical tests | Some reductions lose vectorization opportunities |
| Fast math everywhere | More freedom to fuse and reorder | NaN, signed-zero and rounding assumptions can change results |
| Software-defined reproducible arithmetic | Tighter control across platforms | Extra cost and limited access to hardware acceleration |

### C15. Ordering floating values

[Nex.md](../Nex.md#types-control-flow-and-errors) · 318 · **Additional proposal**

Do not silently treat NaN as an ordinary ordered value in `min<T: Ordered>`. Ask the caller for a wrapper or explicit comparison policy.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Opt-in total ordering** | Domain decides how special values sort | Additional step for numeric generics |
| Universal total order for floats | Straightforward sorting and ordered maps | May surprise users expecting ordinary comparison behavior |
| Allow unordered outcomes in every comparison | Represents partial orders faithfully | Every generic ordering algorithm must handle incomparability |

### C16. Arrays and ranges

[Nex.md](../Nex.md#types-control-flow-and-errors) · 244, 529

Use inline `[T; N]` storage with half-open slices. The end may equal the length and adjacent ranges meet without overlap.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Inline fixed arrays and half-open views** | No required allocation and simple empty ranges | Large locals or transfers can be expensive |
| Heap-backed arrays by default | Small handles and easy resizing | Allocation even for small fixed data |
| Dynamic stack arrays | Runtime-sized temporary storage without a heap | Stack limits and unwinding become harder to predict |

### C17. Indexing

[Nex.md](../Nex.md#types-control-flow-and-errors) · 245

Use checked subscripts for proven-by-design indices and `get` for uncertain inputs. Removing a redundant check is an optimizer decision.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Checked indexing plus fallible lookup** | Ergonomic loops and recoverable external input | Two APIs and remaining comparisons |
| Optional result for all indexing | Failure always visible in types | Repeated handling inside validated loops |
| Dependent or refined index types | Proof can remove checks by construction | Proof burden and substantially harder inference |

### C18. Text encoding

[Nex.md](../Nex.md#types-control-flow-and-errors) · 246

Distinguish validated UTF-8 from arbitrary bytes so that a decoder can delay text validation. Require valid character boundaries for text slices.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **UTF-8 text and separate bytes** | Interoperable byte streams and a clear validation point | Indexing by user-perceived character requires traversal |
| UTF-16 text | Convenient integration with many Windows APIs | Surrogate pairs and conversion at UTF-8 boundaries |
| Unvalidated byte strings | Cheap arbitrary slicing | Every text consumer must establish validity |

### C19. Text ownership

[Nex.md](../Nex.md#types-control-flow-and-errors) · 246, 295

Pass borrowed `Str` for reading existing text and return `String` for independent ownership. Conversion that allocates should be visible.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Borrowed and owned text types** | Substrings can be zero-copy | Two related APIs and lifetime checks |
| Always-owned strings | Easy storage and independent lifetimes | Copying or sharing even for temporary substrings |
| Reference-counted slices | Convenient escaping substrings | Tiny slices may retain a large allocation |

### C20. Native and wire layout

[Nex.md](../Nex.md#types-control-flow-and-errors) · 236–247, 366

Keep native layout private, opt into external layouts and encode wire fields explicitly. A C-compatible struct can still contain padding and host-order integers.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Separate native, C and wire contracts** | Layout freedom internally and portable formats | Manual adapters and format tests |
| C layout for all types | Easier inspection from C | Limits optimization and still varies by ABI |
| Packed wire layout everywhere | Compact fixed offsets for simple records | Unaligned access, byte-order issues and restricted representation |

[Back to the decision index](#decision-index)

## D. Errors and failure

Failure behavior is part of the interface. An empty record is an ordinary input error. A broken internal indexing invariant is a program defect. A failed file flush is a resource error the caller may need to recover from.

[D1 Absence](#d1-absence) · [D2 Optional representation](#d2-optional-representation) · [D3 Recoverable failure](#d3-recoverable-failure) · [D4 Propagation and conversion](#d4-propagation-and-conversion) · [D5 Discarding failures](#d5-discarding-failures) · [D6 Error payloads](#d6-error-payloads) · [D7 Invariant failures](#d7-invariant-failures)

### D1. Absence

[Nex.md](../Nex.md#types-control-flow-and-errors) · 251

Keep safe references non-null and make absence visible in `Option<T>`. Apply the same mechanism to lookup failure for values that have no sentinel.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit option type** | Works for any payload and supports matching | Extra handling and sometimes a tag |
| Nullable references with flow narrowing | Short common null checks | Separate absence mechanism for non-reference values |
| Sentinel values | Compact representation on constrained domains | Consumes a valid value or requires external conventions |

### D2. Optional representation

[Nex.md](../Nex.md#types-control-flow-and-errors) · 251, 324

Reuse null only for eligible pointer types with a specified representation. A full-range integer needs another state. Test size and alignment on every supported target.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Selective spare-bit encodings** | Compact nullable pointers | Layout reasoning affects code sharing and ABI |
| Always use a separate tag | Simple uniform lowering | Can increase size and alignment |
| Separate presence bitmap for arrays | Compact dense optional collections | Extra indexing and mutation coordination |

### D3. Recoverable failure

[Nex.md](../Nex.md#types-control-flow-and-errors) · 252–256

The caller of `payload` needs either bytes or a reason decoding failed. Use one result type rather than adding a second control-flow mechanism to the first compiler.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Typed `Result<T, E>`** | Visible failure paths and typed payloads | Branching and potentially large return values |
| Typed exceptions | Clean successful path with separated handlers | Additional control flow, cleanup and ABI design |
| Status code and output parameter | Natural C integration | More initialization and validity obligations |

### D4. Propagation and conversion

[Nex.md](../Nex.md#types-control-flow-and-errors) · 252

Use `?` for immediate propagation and require explicit mapping across error domains. This makes information loss clear at the module boundary.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Short propagation with explicit conversion** | Concise common path and traceable mappings | More adapter code for mixed libraries |
| Match every call | Every return is visible | Repetitive success extraction |
| Automatic error conversion | Compact composition of many libraries | Ambiguity and hidden lossy conversions |

### D5. Discarding failures

[Nex.md](../Nex.md#types-control-flow-and-errors) · 253

Dropping a write error should be a conscious choice. Specify the acknowledgement spelling before stabilizing the language.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Require acknowledgement** | Catches accidental ignored failures | Noise for best-effort operations |
| Warning only | Easy migration and experimentation | Warnings can be overlooked |
| Require exhaustive handling without a discard | Strongest pressure to address failure | Dummy handlers can obscure user intent |

### D6. Error payloads

[Nex.md](../Nex.md#types-control-flow-and-errors) · 256

Keep the decoder's error as a reason and possibly an offset. Format it where the application knows the output medium and locale.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Small typed data with late formatting** | Cheap failure paths and easy programmatic handling | Requires formatter code and deliberate context capture |
| Allocate a message at failure | Immediate detailed explanation | Allocation may itself fail on an error path |
| Box a rich diagnostic chain | Preserves context with a small result handle | Allocation, indirection and ownership overhead |

### D7. Invariant failures

[Nex.md](../Nex.md#types-control-flow-and-errors) · 200, 254

A library should return expected errors to its host. For an internal trap, the first runtime aborts without relying on cleanup. This is a material trade-off for embedded library users.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Abort on violated invariant** | Small initial runtime and clear termination | Can terminate the host process and skip cleanup |
| Unwind to a catch boundary | Possible isolation of one failed task | Requires unwind-safe cleanup and foreign boundaries |
| Require recoverable results for all invariant failures | Host retains explicit control | Error paths propagate through otherwise infallible APIs |

[Back to the decision index](#decision-index)

## E. Memory and libraries

Cost visibility depends on both API design and evidence. A caller-provided allocator can count allocations made through that path. It cannot detect every copy or allocation made elsewhere.

[E1 Allocation policy](#e1-allocation-policy) · [E2 Temporary storage](#e2-temporary-storage) · [E3 Container allocator identity](#e3-container-allocator-identity) · [E4 Growth API](#e4-growth-api) · [E5 Allocation failure](#e5-allocation-failure) · [E6 Arenas](#e6-arenas) · [E7 Shared ownership](#e7-shared-ownership) · [E8 Graphs with deletion](#e8-graphs-with-deletion) · [E9 Library organization](#e9-library-organization) · [E10 I/O and clocks](#e10-io-and-clocks) · [E11 Allocation guarantees](#e11-allocation-guarantees) · [E12 Library cost reporting](#e12-library-cost-reporting)

### E1. Allocation policy

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 262–276

Let an application select storage policy. A small decoder should run without needing a heap even when a sibling library uses one.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit allocator capability** | Custom storage and controllable failure injection | Handle lifetimes and parameter plumbing |
| Implicit process-wide allocator | Simple collection APIs | Hidden dependency and limited isolation |
| Allocator selected once per build | Little per-call overhead | Libraries with different policies are awkward to combine |

### E2. Temporary storage

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 280–284

For variable-length output with a known upper bound, let the caller supply a slice. Prefer an inline array only when a small size is known locally.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Caller-owned temporary buffers** | Reusable capacity and predictable memory | Need insufficient-space reporting |
| Large local fixed arrays | Convenient ownership and no allocation | Wastes space and can overflow a small stack |
| Return a newly allocated buffer | Easy variable-size output | Repeated allocator calls and lifetime management |

### E3. Container allocator identity

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 276, 584

A growable container must release memory through a compatible allocator after being moved. Start with a stable handle constrained to outlive the container. Measure its size on small buffers.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Store allocator handle with owner** | Correct pairing travels with the value | Extra fields, possible indirect calls and lifetime constraints |
| Pass allocator on each operation | Small representation | Wrong allocator can be supplied and automatic cleanup needs a policy |
| Specialize on allocator type | May inline calls and erase stateless policy | More generic instances and type complexity |

### E4. Growth API

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 264–274

Use fallible reserve for additional capacity, a checked reserved push for known capacity and a fallible convenience push. Verify capacity and size arithmetic before modifying the old buffer.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Separate reservation and insertion** | Batch work and expose growth points | More API and a reservation precondition |
| Only automatic growing push | One easy method | Harder to bound work inside a hot loop |
| Fixed capacity only | Stable address and predictable storage | Caller must handle every capacity limit |

### E5. Allocation failure

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 274, 552–557

If reserve fails, the original elements must remain valid. Build replacement storage first when necessary, then commit the change. Check failure at every allocation point.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Recoverable error with preserved contents** | Caller can retry or choose a fallback | Can increase temporary peak memory |
| Abort on exhaustion | Simple fast paths | A library failure can end the whole process |
| Permit partial progress | Works for streaming operations under pressure | Callers must track how much changed |

### E6. Arenas

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 285

Introduce bulk allocation only after reset can invalidate all dependent views safely. A compiler phase is a good test case for grouped lifetimes.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Defer scoped arenas** | Avoids unsound resets in the first checker | Some batch workloads pay per-object costs |
| Built-in regions from day one | Clear bulk lifetimes and efficient reset | New inference and escape rules |
| Runtime-checked arena generations | Flexible long-lived handles | Lookup checks and wraparound policy |

### E7. Shared ownership

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 286, 587

Where several independent consumers genuinely retain data, add explicit library handles after measuring the need. Distinguish single-threaded and synchronized sharing.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Opt-in reference ownership later** | Counting cost stays local to users of the feature | Cycles and accidental retention remain |
| Pervasive atomic reference counts | Uniform sharing across threads | Traffic even for many single-owner uses |
| Exclusive ownership only forever | Small predictable runtime | Many shared graphs need external stores or copies |

### E8. Graphs with deletion

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 288 · **Additional proposal**

Use a table plus slot and generation. Identify the owning table and retire or otherwise handle exhausted generations before allowing reuse. A stale lookup must fail deterministically.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Checked versioned handles** | Safe reuse and compact table traversal | Extra validation, metadata and identity policy |
| Monotonic never-reused indices | No generation wraparound | Space grows with historical churn |
| Strong and weak references | Convenient traversal and retention | Reference traffic and cycle design |

### E9. Library organization

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 290–297

A parser should need only `core`. Growable containers add `alloc`, hosted I/O adds `std`, and domain packages remain independent. Check the dependency direction at build time.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Layered standard library** | Freestanding use and explicit requirements | More boundaries and reexport decisions |
| One standard library relying on dead-code elimination | Easier discovery | Platform dependencies can leak into seemingly small programs |
| Minimal builtins and all external packages | Small maintenance burden for the compiler team | Fragmented conventions and setup |

### E10. I/O and clocks

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 299

Supply the narrow service that a function uses. Tests can return short reads or advance time without modifying process state.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Injected I/O capabilities** | Repeatable failures and replaceable implementations | More parameters and possible indirect calls |
| Ambient system services | Very short application code | Hidden blocking and harder substitution |
| Whole-language effect system | Can track effects across APIs | More type-system work and interaction with generics |

[Zig’s I/O design](https://ziglang.org/download/0.16.0/release-notes.html) illustrates the service-parameter approach.

### E11. Allocation guarantees

[Nex.md](../Nex.md#memory-allocation-and-libraries) · 301, 502

Start with documented behavior, counting allocators and inspection. Reserve a checked `noalloc` claim for a verifier that covers destructors, indirect calls and foreign declarations.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Measure first, prove later** | Immediate evidence with limited compiler work | Tests cover only executed paths |
| Enforced allocation effects immediately | Compositional guarantees when complete | Complex external contracts and transitive analysis |
| Freestanding link test alone | Quickly catches mandatory heap dependencies | Misses allocations via callbacks or provided arenas |

### E12. Library cost reporting

[Nex.md](../Nex.md#feature-costs-and-trade-offs) · 486–488

Document growth, invalidation, retained capacity, blocking and failure for each important operation. Big-O notation alone cannot explain a destructor stall.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Operation-specific cost contracts** | Useful for engineering review | Documentation can drift without tests |
| Complexity classes alone | Compact and familiar | Hide constants, allocation and latency spikes |
| Measured timing tables alone | Concrete numbers for a given setup | Sensitive to hardware and workload changes |

[Back to the decision index](#decision-index)

## F. Generics and compile-time work

Separate the type rules from how machine code is generated. A generic function can be checked once against its constraints and still produce multiple machine-code instances.

[F1 Checking generic bodies](#f1-checking-generic-bodies) · [F2 Generic machine code](#f2-generic-machine-code) · [F3 Build-mode strategy](#f3-build-mode-strategy) · [F4 Eligibility for sharing](#f4-eligibility-for-sharing) · [F5 Inlining policy](#f5-inlining-policy) · [F6 Constant evaluation](#f6-constant-evaluation) · [F7 Evaluation limits](#f7-evaluation-limits) · [F8 Build inputs](#f8-build-inputs)

### F1. Checking generic bodies

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 305–318

A generic minimum should fail at definition if it needs an operation absent from its constraints. A bad type argument should fail at the call.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Declared constraints checked at definition** | Earlier errors and reusable interface facts | Designing composable constraints takes work |
| Check each instantiation by substitution | Very flexible type-specific code | Failures can surface deep inside libraries |
| Only runtime interfaces | Simple single implementation for many types | Indirect calls and limited static layout specialization |

### F2. Generic machine code

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 307, 320–326

Start with reachable concrete instances and cache them. This gives native loops a strong baseline. Track time and bytes per instance before investing in sharing.

For example, compare a generic buffer routine called with twenty element types. If most of the code merely moves bytes, first try extracting one shared byte-moving helper and keeping typed wrappers. If distinct element destructors dominate, a shared implementation may need extra indirect calls. Measure the executable and the build before adding a language-wide sharing mechanism.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Monomorphization** | Concrete layouts, direct calls and inlining | Code growth, repeated optimization and link cost |
| One implementation with dictionaries | Smaller bodies and fewer optimizations repeated | Extra parameters and possible indirect calls |
| Shape sharing with selective specialization | May balance binary size and throughput | Requires compatibility analysis and specialization policy |

Compare [Rust monomorphization](https://rustc-dev-guide.rust-lang.org/backend/monomorph.html) with [Go’s shapes and dictionaries](https://go.googlesource.com/proposal/+/master/design/generics-implementation-dictionaries-go1.18.md).

### F3. Build-mode strategy

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 307, 326

Keep one representation strategy while establishing correctness. A debug-only shared path doubles the number of cases in which cleanup and layouts must agree.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Same specialization policy in both modes** | Fewer differential bugs | Debug builds may spend too long in code generation |
| Shared debug and specialized release | Potentially faster iteration | Two lowerings and more cross-mode testing |
| Let each package choose | Local control of trade-offs | Cross-package compatibility and build reproducibility are harder |

### F4. Eligibility for sharing

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 322–326

If sharing becomes necessary, compare derived layouts, operations, destruction and calling conventions. Equal width alone fails for optional pointers versus optional integers.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Share only with demonstrated compatible behavior** | Preserves valid layouts and cleanup | Conservative grouping may save little |
| Uniform boxed representation | Simple common calling sequence | Allocation or indirection even for scalar paths |
| Generate distinct instances then fold identical bodies | Avoids source-level shape reasoning | Pays most compilation costs before deduplication |

[Rust’s experimental sharing design](https://goals.rust-lang.org/2026/polymorphization.html) discusses this exact optional-layout problem.

### F5. Inlining policy

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 326

Choose specialization for concrete type behavior. Choose inlining separately for a call site. A large specialized routine may rightly stay out of line.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Independent optimizer decisions** | Controls code growth without losing static layout | Harder to predict final instruction shape |
| Inline every specialization | Maximum immediate exposure for optimization | Large callers, cache pressure and slower compilation |
| Never inline across module boundaries | Fast independent builds | Tiny abstractions can retain call overhead |

### F6. Constant evaluation

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 328–332

Array lengths and checked arithmetic justify a small target-aware evaluator. Start with pure functions before taking on type generation or compile-time reflection.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Bounded pure evaluation** | Useful static computation and tractable invalidation | Limited generators and another evaluation path |
| Literals and fixed operators only | Very small evaluator | Repeated constants and external code generation |
| General compile-time language execution | Rich specialization and metaprogramming | Unpredictable compiler workload and more diagnostics |

### F7. Evaluation limits

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 330

Track steps, depth and memory and identify the responsible expression. Use deterministic accounting for repeatable builds.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit resource budgets** | Finite compiler work with actionable limits | Legitimate large computations may require adjustment |
| Wall-clock timeout | Easy to impose externally | Success depends on machine load |
| Only structurally terminating functions | Strong termination argument | Restrictive and still permits excessive finite work |

### F8. Build inputs

[Nex.md](../Nex.md#generics-and-compile-time-execution) · 330–332, 404

Use the target's widths, record target and compiler identity, and declare any future file dependencies. Keep ambient time and random input outside constant evaluation.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Declared inputs and target semantics** | Reliable caching and cross-build reasoning | Generated assets need explicit setup |
| Use host execution semantics | Quick bootstrap for one machine | Wrong layout or overflow behavior across targets |
| Permit ambient reads and disable reuse | Flexible local generators | Hard to reproduce builds or share cached results |

[Back to the decision index](#decision-index)

## G. Concurrency

These are proposals for later work. A unique owner can still contain a thread-affine platform resource. Lifetime validity alone does not make access from another thread legal.

[G1 First concurrency milestone](#g1-first-concurrency-milestone) · [G2 Transfer eligibility](#g2-transfer-eligibility) · [G3 Borrowed parallelism](#g3-borrowed-parallelism) · [G4 Shared mutation](#g4-shared-mutation) · [G5 Region isolation](#g5-region-isolation) · [G6 Task runtime](#g6-task-runtime) · [G7 Asynchronous functions](#g7-asynchronous-functions)

### G1. First concurrency milestone

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 338–343

Establish sequential moves and cleanup first. Then let a worker take ownership and return a result on join. This limits the number of new aliasing cases.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Sequential core then ownership transfer** | Simple first race-safety argument | Delays shared-memory applications |
| Threads and shared state immediately | Exercises realistic workloads early | Requires a memory model, synchronization and unsafe contracts up front |
| Process isolation first | Strong separation and failure containment | Serialization, IPC and process startup |

### G2. Transfer eligibility

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 340–341

Check transitive fields, live borrows and thread-affine handles. A value must remain valid to use and destroy on its destination.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Static transferable-type rule** | No recurring check for proven transfers | Must model external handles accurately |
| Runtime thread identity checks | Can handle dynamic ownership policies | Failures surface after execution starts |
| Only copy messages in a restricted wire format | Narrow, clearly defined boundary | Extra copying and limited resource handoff |

### G3. Borrowed parallelism

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 342

Split verified disjoint ranges and require completion before the parent leaves scope, including failures. This lets a numeric routine reuse its caller's buffer.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Scoped workers with join** | Parallel access without duplicating buffers | Scope exits can block |
| Detached tasks with owned buffers | Independent task lifetimes | Copying or restructuring ownership |
| Shared buffer under one lock | Straightforward coordination | Serializes conflicting work and risks contention |

### G4. Shared mutation

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 343 · **Additional proposal**

Introduce lock-protected cells after specifying visibility, ordering and cleanup. Add direct atomic primitives only with defined ordering rules and dedicated tests.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Guarded access before general atomics** | Synchronization is localized and reviewable | Contention, lock ordering and deadlocks |
| Atomic-first shared containers | Fine-grained progress for selected algorithms | Difficult memory-order and reclamation reasoning |
| Message passing exclusively | No shared writable data model | Queueing and copying can dominate fine-grained work |

### G5. Region isolation

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 345

Measure how often several related objects need to move together. Add region analysis only if explicit owner aggregates become an obstacle.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Aggregate owners now, inferred regions later** | Keeps the first checker small | May require reorganizing connected state |
| Full inferred isolation regions immediately | Can move related aliases without manual bundling | New flow-sensitive analysis and errors |
| Permanent actor confinement | Clear location for each mutable object | Cross-domain calls and scheduling costs |

[Swift’s region-based isolation proposal](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0414-region-based-isolation.md) gives concrete transfer examples.

### G6. Task runtime

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 262, 345

Keep the core scheduler-free. First try ordinary platform workers in a library. Use measured task density and blocking profiles to choose a later runtime.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Optional worker library** | Fits hosts with existing scheduling policies | Large populations of blocked workers can be costly |
| Built-in green threads | Convenient lightweight blocking style | Stack management and foreign-call coordination |
| Actor runtime by default | Message-based isolation and structured ownership | Mailboxes, scheduling and backpressure policy |

### G7. Asynchronous functions

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 345

Keep syntax synchronous while resource cleanup rules settle. Suspending with a borrowed buffer requires a sound cancellation and lifetime story.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Defer language-level suspension** | Simple call stacks and cleanup | Less convenient for high fan-out I/O |
| Stackless async and await | Explicit suspension with compact task state | State machines, cancellation and borrow restrictions |
| Callback-based asynchronous APIs | No new syntax and easy event-loop integration | Difficult lifetime and error propagation across callbacks |

[Back to the decision index](#decision-index)

## H. Targets and foreign interfaces

An ABI is the binary contract governing calls, data layout and symbol conventions. The first demo needs a narrow agreement with the C host. The helper returning a length alone cannot establish that the internal Nex view points into the input.

[H1 First target](#h1-first-target) · [H2 Second target](#h2-second-target) · [H3 Interoperability boundary](#h3-interoperability-boundary) · [H4 Call shape](#h4-call-shape) · [H5 Foreign input contract](#h5-foreign-input-contract) · [H6 Long-lived callbacks](#h6-long-lived-callbacks) · [H7 Variadic calls](#h7-variadic-calls) · [H8 Unwinding across languages](#h8-unwinding-across-languages) · [H9 Unsafe operations](#h9-unsafe-operations) · [H10 Foreign interface verification](#h10-foreign-interface-verification)

### H1. First target

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 349, 576

Windows x86-64 matches the working environment. Use the Microsoft ABI and COFF objects. This is the least portable recommendation in the guide. If most development moves to Linux, reverse the order.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Windows x86-64 first** | Local host tests and native debugging | Windows SDK, linker and deployment setup |
| Linux x86-64 first | Straightforward fit for many server build systems | The local Windows integration remains untested |
| WebAssembly first | Portable execution in suitable hosts | Does not test the native C calling boundary |

Use the [Microsoft x64 calling convention](https://learn.microsoft.com/en-us/cpp/build/x64-calling-convention?view=msvc-170) as the target contract.

### H2. Second target

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 349, 574

Keep x86-64 constant while changing OS, object format and calling convention. This isolates hidden platform assumptions before also changing instruction sets.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Linux x86-64 second** | Contrasts ELF and System V conventions with Windows | Does not exercise different word sizes or architectures |
| Windows ARM64 second | Changes instruction set with familiar OS services | Leaves many Windows assumptions intact |
| Small 32-bit embedded board second | Exercises pointer widths and runtime independence | Board setup and startup code obscure compiler issues |

### H3. Interoperability boundary

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 347–368

C-compatible functions let a C++ host use a small wrapper while the native Nex ABI evolves. Make conversion explicit for types that lack a shared layout.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Platform C ABI first** | Small, testable interface across native languages | Manual adaptation for richer data |
| Direct C++ class integration | Natural fit for some target hosts | Templates, object layout and exceptions multiply ABI work |
| Serialized messages | Versionable across processes and languages | Encoding and buffering overhead on tiny calls |

### H4. Call shape

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 352–366

For the example, use a status integer and write the size through caller storage only on success. A public mapping for 0–3 keeps the host independent of Nex enum layout.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Status plus out parameter** | Straightforward success and failure tests | Pointer validity, alias and initialization obligations |
| Return a C struct by value | Groups code and data with fewer caller pointers | Aggregate return conventions and padding need tests |
| Return a sentinel size | Minimal call surface | Conflates errors or reserves otherwise valid values |

### H5. Foreign input contract

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 364–366

Accept null only for an empty range and handle it before making a view. Require valid nonempty memory and separate aligned output. No pointer survives the call.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Borrow pointer and length for the call** | Avoids copying and ownership transfer | Cannot validate arbitrary addresses or concurrent mutation |
| Copy into Nex-owned storage | Private lifetime after a valid copy | Copy cost and still needs readable source memory |
| Opaque registered buffer handle | Centralizes identity and lifetime checks | Registration overhead and cleanup protocol |

### H6. Long-lived callbacks

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 368 · **Additional proposal**

Do not store host callbacks or borrowed state in the first adapter. Define cancellation and quiescence before extending it.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Synchronous use only** | Local lifetime proof | Cannot directly drive long-lived event callbacks |
| Registration handle with explicit unregister | Supports event-driven APIs | Must prevent calls after teardown and races |
| Owned callback context with release hook | Host can retain independent state | Requires cross-language ownership accounting |

### H7. Variadic calls

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 368 · **Additional proposal**

Generate fixed signatures for the initial C subset. Use a typed C shim for specific variadic functions if needed.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Fixed arity plus shims** | Small ABI surface and explicit conversions | Extra wrapper code |
| Native C variadic lowering | Direct access to legacy libraries | Target-specific promotions and argument passing |
| Tagged argument arrays | Checkable dynamic lists | Requires an adapter and builds extra descriptors |

### H8. Unwinding across languages

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 368 · **Additional proposal**

Keep recoverable failures in explicit results. Require foreign wrappers to catch foreign exceptions on their own side. Fatal Nex traps remain fatal.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **No cross-language unwinding** | Local cleanup rules stay meaningful | Host must wrap throwing interfaces |
| Support compatible native unwind conventions | Natural integration with exception-based hosts | Personality routines, cleanup and ABI tests per target |
| Process boundary for failure isolation | Host can survive component termination | IPC cost and a different integration model |

### H9. Unsafe operations

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 370–374

Mark only the operation needing an extra proof and continue normal type checking. If the wrapper cannot establish the precondition, require the caller to accept it explicitly.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Small unsafe regions and unsafe API contracts** | Reviewers can locate assumptions | Proof obligations remain human work |
| Privileged modules only | Clear trust perimeter | Large modules can hide the relevant operation |
| No user-visible unsafe facilities | Smallest language-level trust surface | Every new low-level primitive needs platform or compiler support |

### H10. Foreign interface verification

[Nex.md](../Nex.md#concurrency-and-foreign-code) · 368, 538–542

Compile a C host and a C callee independently. Check field offsets, sizes, alignment, register-sensitive signatures and failure behavior in both directions.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Native bidirectional tests** | Catches disagreement with a real toolchain | Per-platform test infrastructure |
| Only compare layout metadata | Fast and easy to automate | Misses call lowering and register conventions |
| Only Nex-to-Nex round trips | No extra compiler needed | Matching mistakes on both sides can cancel out |

[Back to the decision index](#decision-index)

## I. Compiler stack

The [implementation decision](decisions/0002-cpp23-compiler.md) selects C++23 and LLVM's C++ API. The [architecture](architecture.md) specifies how to isolate that dependency. The host language affects compiler development and build time. Generated program speed depends on Nex semantics, lowering, optimization and libraries.

[I1 Implementation language](#i1-implementation-language) · [I2 Compiler organization](#i2-compiler-organization) · [I3 Bootstrap](#i3-bootstrap) · [I4 Native backend](#i4-native-backend) · [I5 LLVM integration](#i5-llvm-integration) · [I6 Intermediate representation](#i6-intermediate-representation) · [I7 Backend boundary](#i7-backend-boundary) · [I8 Reference execution](#i8-reference-execution) · [I9 Linking](#i9-linking) · [I10 Debugger and profiler](#i10-debugger-and-profiler)

### I1. Implementation language

[Nex.md](../Nex.md#compiler-architecture) · 380

Choose C++23 for direct access to LLVM's optimization, debug information and target APIs in the same language as the frontend. Use RAII, typed IDs and phase-owned storage for lifetime management, explicit visitors over syntax variants and `std::expected` for fallible operations. The cost is greater responsibility for invalidation and memory correctness. Verify those rules in compiler tests.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **C++23** | Native LLVM API access with one implementation language and build graph | Lifetime discipline, header build costs and LLVM version compatibility |
| Rust | Strong checking for ordinary host references and exhaustive matching | Bindings or a second language for some LLVM operations |
| Go | Simple deployment for a pure frontend and quick development builds | Native integration needs a bridge or external tools |

### I2. Compiler organization

[Nex.md](../Nex.md#compiler-architecture) · 380–393

Build a few CMake libraries with Ninja and use CTest for unit and integration programs. Introduce a new target when it owns a clear interface or lets a build omit a heavy dependency. In particular, keep the LLVM adapter separate so the checker never requires an LLVM installation.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Grouped CMake targets with narrow interfaces** | Independent testing, explicit dependencies and an LLVM-free checker | Requires deliberate API boundaries |
| One executable with all sources | Easy initial refactoring | Heavy dependencies and flags can spread into every build |
| One library per pass immediately | Strict dependency enforcement | More build graph maintenance and interface churn |

See the [CMake target layout](architecture.md#cmake-targets-and-data-flow) for the dependency graph.

### I3. Bootstrap

[Nex.md](../Nex.md#compiler-architecture) · 382

Maintain the C++23 compiler as the bootstrap implementation. Revisit self-hosting once Nex can build substantial programs, produce useful diagnostics and rebuild the compiler reproducibly.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **C++23 bootstrap compiler** | Reliable recovery when language rules change | Contributors need a compatible host compiler and C++ standard library |
| Self-host as soon as possible | Forces improvements in Nex usability | Bootstrap artifacts and multiple compiler generations |
| Permanent tiny C bootstrap plus Nex compiler | Widely available starting toolchain | Two implementations can drift |

### I4. Native backend

[Nex.md](../Nex.md#compiler-architecture) · 380–382

Prefer LLVM for the first performance comparison. Nex aims to compete on optimized native loops, and its check-only workflow can already skip code generation. That makes release output the higher priority for the first backend. Inspect how it handles checked arithmetic, loops and ABI lowering.

If native emission dominates edits, compare Cranelift on the same typed input. Separate the time spent lowering Nex code, optimizing objects and linking the result. Run both outputs against identical decoder and vector tests first. A faster object emitter helps little when the linker accounts for most of the wait.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **LLVM** | Mature native optimization and target machinery | Distribution size, integration and optimization latency |
| Cranelift | Designed for fast code generation | Additional integration boundary for C++ and independent throughput and ABI validation |
| Generate portable C | Reuses an installed compiler and simplifies initial distribution | Must preserve Nex semantics through C rules and map diagnostics back to source |

Compare [LLVM’s frontend tutorial](https://llvm.org/docs/tutorial/MyFirstLanguageFrontend/index.html) and [Cranelift’s embedding model](https://cranelift.dev/). Neither provides Nex performance measurements.

### I5. LLVM integration

[Nex.md](../Nex.md#compiler-architecture) · 380–382, 390–393

Keep the direct C++ interface private to `nex_llvm`. Pin an LLVM development package after testing a checked addition on Windows. Verify the module, link the object to a C caller and run the success and overflow cases separately. A failure to configure the native backend must leave the standalone checker build usable.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Direct LLVM C++ API** | Structured IR construction, verification, pass pipelines and target access | Version-sensitive interfaces and C++ binary compatibility |
| Emit textual LLVM IR to an external tool | Easy inspection and independent tool invocation | Text escaping, parsing and process overhead |
| LLVM C API from C++ | Smaller interface and opaque handles | Narrower coverage and explicit handle management |

See [LLVM's CMake integration](https://llvm.org/docs/CMake.html) and [C++ frontend tutorial](https://llvm.org/docs/tutorial/MyFirstLanguageFrontend/index.html).

### I6. Intermediate representation

[Nex.md](../Nex.md#compiler-architecture) · 380, 389–391

Keep a small typed Nex intermediate representation (IR) with source spans, moves and failure edges. It should answer why a value is live before machine-level details obscure it.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Nex-owned typed IR** | Inspect ownership and cleanup independently | Design, verifier and translation work |
| Lower syntax directly to LLVM IR | Quick first executable | Must reconstruct source ownership and diagnostics later |
| MLIR dialects | Extensible representations and staged lowering | Substantial framework and dialect investment for a small CPU core |

Compare [LLVM IR](https://llvm.org/docs/LangRef.html) and [MLIR’s language reference](https://mlir.llvm.org/docs/LangRef/).

### I7. Backend boundary

[Nex.md](../Nex.md#compiler-architecture) · 382

Keep compiler checks independent of LLVM. Prove the separation with a check-only build that can run without loading the optimizer.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **One backend behind a narrow boundary** | Permits testing and future replacement | Some abstraction and duplicated type mapping |
| Expose LLVM objects throughout | Fast access to target facts | Frontend and editor become tied to backend setup |
| Implement two backends immediately | Early portability pressure and independent comparison | Every change needs two working lowerings |

### I8. Reference execution

[Nex.md](../Nex.md#compiler-architecture) · 382, 560

Use a small test-only interpreter before native generation to distinguish lowering bugs from native backend failures. Keep independent expected outputs because the interpreter and backend share the same lowered program.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Bounded reference interpreter** | Separates backend errors from many frontend issues | Shares lowering bugs and needs maintenance |
| Golden cases alone | Cheap independent expected values | Weak coverage of combined behaviors |
| Translate to a second executable language | Broader differential execution | A second semantics mapping can introduce new discrepancies |

### I9. Linking

[Nex.md](../Nex.md#compiler-architecture) · 382, 393, 492 · **Additional proposal**

Use the platform toolchain's normal link driver for SDK search and runtime setup. Prefer LLD after verifying it against a separately compiled C host. Keep the platform linker as the fallback.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **LLD through the platform driver where verified** | Consistent linker family and platform SDK integration | Requires a compatible LLD installation and target tests |
| Platform default linker | Uses existing OS and debugger conventions | Flags and discovery vary across systems |
| Write a Nex linker | Full control over incremental linking | Object formats, relocations and debug data become a separate project |

See [LLD on Windows](https://lld.llvm.org/windows_support.html) for Windows integration details.

### I10. Debugger and profiler

[Nex.md](../Nex.md#feature-costs-and-trade-offs) · 395, 492

Emit native symbols and line information, then validate breakpoints and a sampled hot loop with existing tools. Add Nex-specific visualization when variable inspection warrants it.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Reuse platform debugging and profiling** | Low initial tooling burden and host interoperation | Nex-specific values may display poorly |
| Custom debugger and profiler | Language-aware lifetimes and value display | Large long-term platform investment |
| Instrument only the Nex runtime | Simple per-operation counters | Changes timings and misses work outside instrumented code |

[Back to the decision index](#decision-index)

## J. Compiler passes and builds

The editor, checker and native compiler should agree about the same source. The build system needs to know which facts changed, including facts that do not appear in a function signature.

[J1 Source handling](#j1-source-handling) · [J2 Syntax errors](#j2-syntax-errors) · [J3 Names and type passes](#j3-names-and-type-passes) · [J4 Control flow and moves](#j4-control-flow-and-moves) · [J5 Cleanup lowering](#j5-cleanup-lowering) · [J6 Optimizer assumptions](#j6-optimizer-assumptions) · [J7 Source information after lowering](#j7-source-information-after-lowering) · [J8 Cache granularity](#j8-cache-granularity) · [J9 Invalidation rules](#j9-invalidation-rules) · [J10 Parallel compilation](#j10-parallel-compilation) · [J11 Check-only workflow](#j11-check-only-workflow) · [J12 Build profiles](#j12-build-profiles) · [J13 Link-time optimization](#j13-link-time-optimization) · [J14 Profile-guided optimization](#j14-profile-guided-optimization)

### J1. Source handling

[Nex.md](../Nex.md#compiler-architecture) · 386, 395 · **Additional proposal**

Keep UTF-8 byte ranges and a per-file line map. Convert to editor coordinates at the boundary. Test non-ASCII input, mixed line endings and stale revisions.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Byte spans plus source map** | Efficient slicing and precise related locations | Conversion needed for display columns |
| Store line and character pairs on nodes | Human-readable coordinates | Repeated conversion for slicing and edits |
| Token numbers alone | Stable references within one token stream | Need additional mappings for comments and generated nodes |

### J2. Syntax errors

[Nex.md](../Nex.md#compiler-architecture) · 386 · **Additional proposal**

Recover at declaration and block boundaries. Retain placeholder nodes and suppress consequences of a missing subtree so a bad declaration does not hide unrelated errors.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Recovering parser with ranges** | Multiple useful errors and partial editor services | Recovery logic and cascading-error tests |
| Stop at the first error | Clear control flow and no cascades | More edit cycles and poor partial-tree support |
| Aggressive automatic token repair | Produces a complete candidate tree | Can invent misleading interpretations of incomplete code |

### J3. Names and type passes

[Nex.md](../Nex.md#compiler-architecture) · 387–388 · **Additional proposal**

Collect declarations and imports before checking bodies. A public interface should be available even when a private body has an error.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit interfaces and dependency graph** | Forward references and separate checks | Additional passes and cycle diagnostics |
| Single source-order pass | Small memory footprint and simple local resolution | Declaration order matters and mutual references are awkward |
| Whole-program global solving | Can infer through many dependencies | Broad invalidation and less local errors |

### J4. Control flow and moves

[Nex.md](../Nex.md#compiler-architecture) · 389–390 · **Additional proposal**

Use a printable control-flow graph per function. At a join, allow reading an owner only if it is live on every reaching path. Include loops, early returns and cleanup edges.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Graph dataflow analysis** | Handles branch merges and last use uniformly | Requires convergence and source reconstruction |
| Syntax-tree walk with scope stacks | Simple for straight-line code | Breaks, loops and path-sensitive moves need special cases |
| Symbolically enumerate execution paths | Detailed counterexamples on small programs | Path explosion and difficult loop bounds |

### J5. Cleanup lowering

[Nex.md](../Nex.md#compiler-architecture) · 391 · **Additional proposal**

After checking ownership, insert explicit cleanup edges and test early-error paths. An initialized-element count can represent a partially built buffer.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Explicit cleanup in Nex IR** | Visible exactly-once obligations and inspectable failures | Additional blocks and state tracking |
| Encode cleanup during parsing | Fast initial implementation for small blocks | Moves and branch outcomes are still unknown |
| Delegate cleanup entirely to a runtime stack | Centralized cleanup registration | Runtime bookkeeping and less optimizer visibility |

### J6. Optimizer assumptions

[Nex.md](../Nex.md#compiler-architecture) · 395, 529–531

Attach only facts valid for the precise operation and backend scope. A source `edit` does not automatically justify every LLVM alias attribute, particularly across reborrows and foreign calls.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Prove and audit individual lowering rules** | Optimization with a defensible semantics trail | More validation per rule |
| Emit no alias facts initially | Simple conservative reference implementation | May leave vectorization or redundant loads on the table |
| Use runtime overlap checks and versioned loops | Selects a fast path when ranges are disjoint | Extra branches, code size and range arithmetic |

The [LLVM language reference](https://llvm.org/docs/LangRef.html) determines the meaning of emitted attributes and operations.

### J7. Source information after lowering

[Nex.md](../Nex.md#compiler-architecture) · 395 · **Additional proposal**

Carry original spans through desugaring and map generated cleanup to the responsible scope. A failure at `?` should lead to the source expression.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Preserve source mappings across passes** | Usable profiling, debugging and trap reports | Compiler memory and debug-info work |
| Add line numbers only in the backend | Smaller intermediate data | Lost provenance after transformations |
| Retain complete syntax trees with every artifact | Rich reconstruction of context | High cache and memory cost |

### J8. Cache granularity

[Nex.md](../Nex.md#compiler-architecture) · 397–404

Cache parse results, interfaces, checked bodies, generic instances and objects separately. First reuse module interfaces, then add per-function work where edits are costly.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Layered module and function caches** | Private edits can reuse unrelated checks | Persistent state and invalidation tests |
| Rebuild the whole package | Simple reliable baseline | Latency grows with project size |
| Query cache for every expression | Very precise reuse during typing | Tracking and memory costs can exceed saved work |

[Rust’s incremental compilation guide](https://rustc-dev-guide.rust-lang.org/queries/incremental-compilation-in-detail.html) explains a finer-grained alternative.

### J9. Invalidation rules

[Nex.md](../Nex.md#compiler-architecture) · 401–406 · **Additional proposal**

Record the facts consumed. A layout change affects users of that type. A generic or inline body edit affects generated callers even if the signature is unchanged. Target and compiler changes affect cache identity.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Fingerprints plus actual dependency edges** | Avoids stale native code while permitting local edits | Omitted dependencies cause difficult bugs |
| Invalidate every transitive importer | Simple conservative correctness | Small private edits trigger broad rebuilds |
| Cache only complete builds by input snapshot | Reliable reuse for identical inputs | Poor reuse after a one-line change |

### J10. Parallel compilation

[Nex.md](../Nex.md#compiler-architecture) · 406

Prove sequential cache behavior first. Add parallel work on independent modules and functions once timings expose expensive phases. Preserve deterministic diagnostic order.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Staged parallelism** | Separates dependency bugs from races | Leaves some cores idle initially |
| Parallel query engine immediately | Tests scaling assumptions early | Synchronization and reproducibility complexity |
| Single-threaded compiler permanently | Predictable execution and low overhead | Large independent workloads cannot exploit cores |

### J11. Check-only workflow

[Nex.md](../Nex.md#build-modes) · 408–415

A warm type and ownership check should avoid machine code generation and linking. Clearly identify errors that remain possible at build time.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Dedicated `nex check`** | Fast feedback and lightweight editor operation | Success does not guarantee a linkable program |
| Always compile an executable | Every edit validates native integration | Pays native costs on each correction |
| Syntax-only live feedback | Very low latency | Misses expensive semantic mistakes until build |

### J12. Build profiles

[Nex.md](../Nex.md#build-modes) · 410–417

Provide debug and release with shared checked behavior. Add a size profile after code-size attribution works. Preserve control over debug information independently.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Few named profiles** | Reproducible common commands and tests | Less tuning initially |
| One optimization level for everything | Minimal support matrix | Compromises either development time or throughput |
| Expose all backend switches as stable options | Expert tuning for unusual workloads | Configuration explosion and backend lock-in |

### J13. Link-time optimization

[Nex.md](../Nex.md#compiler-architecture) · 417

Measure ordinary builds first, then offer LTO when cross-module optimization improves a named workload enough to justify the extra link cost.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Optional LTO** | Possible cross-module inlining and elimination | More link work and peak memory |
| Enable on every release | Users benefit without tuning | Longer builds even with little improvement |
| Separate compilation only | Predictable links and object reuse | Missed optimization across modules |

### J14. Profile-guided optimization

[Nex.md](../Nex.md#compiler-architecture) · 417

Use recorded representative workloads and versioned profiles. Compare performance on different inputs to detect overfitting. Include training and rebuild costs.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Optional offline PGO** | Targets actual hot paths and branch distributions | Training, stale profiles and maintenance |
| Static heuristics only | Simple reproducible builds | No application-specific hotness data |
| Continuous runtime adaptation | Follows changing workloads | Requires profiling and recompilation facilities in production |

[Back to the decision index](#decision-index)

## K. Developer tools and packages

One command can coordinate several replaceable components. Keep the public workflow stable while leaving the implementation free to change.

[K1 Tool entry point](#k1-tool-entry-point) · [K2 Borrow diagnostics](#k2-borrow-diagnostics) · [K3 Machine-readable diagnostics](#k3-machine-readable-diagnostics) · [K4 Project creation and layout](#k4-project-creation-and-layout) · [K5 Formatting](#k5-formatting) · [K6 Test runner](#k6-test-runner) · [K7 Build and code inspection](#k7-build-and-code-inspection) · [K8 Benchmark command](#k8-benchmark-command) · [K9 API documentation](#k9-api-documentation) · [K10 Editor integration](#k10-editor-integration) · [K11 Manifest format](#k11-manifest-format) · [K12 Dependency selection](#k12-dependency-selection) · [K13 Package distribution](#k13-package-distribution) · [K14 Dependency build logic](#k14-dependency-build-logic) · [K15 C header direction](#k15-c-header-direction)

### K1. Tool entry point

[Nex.md](../Nex.md#developer-tools) · 421–444

Use `nex` to coordinate check, build, run and test against the same manifest and target selection. Keep the driver thin so backend setup stays out of editor checks.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **One driver with subcommands** | Consistent flags and discoverability | Command compatibility becomes a project obligation |
| Separate standalone executables | Independent releases and smaller individual tools | Configuration and versions can drift |
| Host build system as the primary UI | Fits existing CMake or other native projects | More setup for Nex-only projects |

### K2. Borrow diagnostics

[Nex.md](../Nex.md#a-first-program) · 122–158

For a rejected clear, show borrow creation, the invalidating call and the last use. Suggest saving the length only when doing so preserves intent.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Cause, conflict and later use** | Teaches the rule and supports local repair | Needs provenance across branches |
| Only point to the mutation | Cheap concise message | The reader has to discover the surviving alias |
| Print the entire analysis trace | Excellent for compiler debugging | Overwhelming for ordinary source changes |

### K3. Machine-readable diagnostics

[Nex.md](../Nex.md#developer-tools) · 436, 446 · **Additional proposal**

Give errors durable identifiers and versioned JSON with ranges and related locations. Associate fixes with a source revision to prevent applying stale edits.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Text and versioned JSON** | Works for people, editors, CI and coding tools | Schema migration and coordinate rules |
| Human text only | Very easy to implement | Automation relies on brittle text parsing |
| Protocol-only diagnostics via a server | Rich interactive updates | Difficult to use in simple shell scripts |

### K4. Project creation and layout

[Nex.md](../Nex.md#developer-tools) · 439, 448–462

Let `nex new` generate predictable `src`, `tests`, `benches` and disposable `build` locations, with separate library and executable roots. Avoid requiring unused directories.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Conventional defaults with explicit target roots** | Quick onboarding and predictable discovery | Overrides needed for some existing trees |
| No conventions, all paths in manifest | Flexible embedding | Boilerplate even in small projects |
| Single source file with embedded metadata | Excellent for tutorials and scripts | Awkward growth to multiple targets and shared tests |

### K5. Formatting

[Nex.md](../Nex.md#developer-tools) · 439, 446

Choose one deterministic formatter and require that formatting twice gives the same output. Preserve comments and test whether the same program still parses.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Canonical `nex fmt`** | Small review diffs and consistent generated edits | Style disagreements and syntax maintenance |
| Configurable style engine | Fits existing team preferences | More combinations and noisy configuration changes |
| No official formatter | No initial development cost | Inconsistent output among tools and contributors |

### K6. Test runner

[Nex.md](../Nex.md#developer-tools) · 438, 548–560

Expose unit tests, examples and compile-failure cases through `nex test`. Keep full C host and target-matrix testing as integration jobs.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Integrated runner with explicit expected failures** | One workflow for users and compiler examples | Runner needs isolation and meaningful failure reports |
| External scripts per project | Quick start and flexible integration | Different reporting and setup on each platform |
| Only executable unit tests | Simple test model | Cannot check that invalid programs stay invalid |

### K7. Build and code inspection

[Nex.md](../Nex.md#developer-tools) · 440–442

Correlate `--timings`, IR, assembly and `nex size` with functions and generic instances. Separate stripped code, debug information and shared-library dependencies.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Compiler attribution plus native inspection** | Answers which source choice caused work | Instrumentation, maps and unstable internal formats |
| Only external profilers and binary tools | Uses mature existing tools | Lost connection to generic origins and frontend time |
| Only total time and file size | Very cheap regression signal | No explanation for a regression |

### K8. Benchmark command

[Nex.md](../Nex.md#developer-tools) · 442, 533–544 · **Additional proposal**

Let `nex bench` record raw samples and configuration. Use an external common harness for comparisons with other languages so Nex controls neither side's accounting.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Integrated local runner plus common comparisons** | Convenient iteration and fairer cross-language measurement | Two harnesses to reconcile |
| Only language-specific runner | Uniform local reporting | Harness differences may distort comparisons |
| External benchmark scripts only | Flexible multi-language tests | Harder to reproduce ordinary package measurements |

### K9. API documentation

[Nex.md](../Nex.md#developer-tools) · 443, 488

Generate `nex doc` from exported types, origin contracts and comments. Keep operation costs as authored claims paired with tests where possible.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Interface-derived documentation** | Correct signatures and useful ownership information | Semantic descriptions and examples still need review |
| Handwritten reference only | Excellent narrative freedom | Signatures and costs drift easily |
| Generate a syntax listing with no prose | Minimal upkeep | Omits behavior, failure and invalidation |

### K10. Editor integration

[Nex.md](../Nex.md#developer-tools) · 423, 443 · **Additional proposal**

After check interfaces settle, provide an LSP server sharing analysis with the CLI. Keep unsaved revisions and cancellation distinct from persistent build artifacts.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Shared services behind LSP** | Consistent errors across compatible editors | Long-lived memory use and synchronization |
| Separate plugin per editor | Deep integration with a specific editor | Duplicated semantics and platform maintenance |
| Launch the CLI on save | Simple first integration | No continuous navigation or unsaved feedback |

The [Language Server Protocol](https://github.com/microsoft/language-server-protocol) defines the editor-facing interface.

### K11. Manifest format

[Nex.md](../Nex.md#developer-tools) · 448–464

A small declarative `nex.toml` can describe package identity, roots, targets and direct dependencies. Avoid evaluating arbitrary code merely to discover the build graph.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **TOML manifest** | Readable edits and constrained parsing | A schema and escaping rules to maintain |
| JSON manifest | Ubiquitous parser support | More punctuation and no standard comments |
| Executable build description | Expresses complicated generators and conditions | Dependency discovery can require executing code |

### K12. Dependency selection

[Nex.md](../Nex.md#developer-tools) · 444, 448–464

Record exact resolved versions and hashes in `nex.lock` for fetched dependencies. Keep direct requests in the manifest and make `add` and `update` explicit. Treat live local paths as mutable inputs.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Manifest and lockfile** | Repeatable resolutions with intentional upgrades | Merge conflicts and resolver maintenance |
| Resolve newest compatible versions each build | Fresh dependencies without a separate update step | Results can change without source edits |
| Vendor every dependency | Self-contained source tree and offline access | Larger repositories and manual updates |

### K13. Package distribution

[Nex.md](../Nex.md#developer-tools) · 464, 492

Resolve local packages before operating a public registry. Later require version selection, integrity checks and offline behavior. A hash checks content consistency, not author trust.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Local first, registry after package rules settle** | Tests the model without operating a service | Harder discovery and sharing initially |
| Central registry immediately | Searchable names and uniform publishing | Permanent service, moderation and availability costs |
| Pinned source repositories only | No central naming authority | Discovery, source availability and caching vary |

### K14. Dependency build logic

[Nex.md](../Nex.md#developer-tools) · 464 · **Additional proposal**

Avoid automatically executing package scripts. Give declared generators explicit inputs, outputs and tool identities if a real package needs generation.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Declarative first builds** | Predictable discovery and invalidation | Some native packages need manual preparation |
| Unrestricted automatic scripts | Handles almost any host setup | Untracked side effects and hard-to-reproduce builds |
| Isolated build actions immediately | Supports controlled custom generation | Requires isolation, dependency declarations and platform work |

### K15. C header direction

[Nex.md](../Nex.md#developer-tools) · 464

Generate declarations from a narrow validated export subset. Test with an independent C compiler before importing complex headers.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Export headers first** | One authoritative ABI description for the demo | Existing C libraries need small handwritten imports |
| Import headers using a C frontend immediately | Broad reach into existing libraries | Macros, target configuration and layout mapping expand scope |
| Handwritten headers both ways | Fastest tiny proof | Easy for declarations and implementation to diverge |

[Back to the decision index](#decision-index)

## L. Performance and correctness

The percentages and timings below are proposed investigation thresholds. They are not forecasts. A fast incorrect program fails the comparison before any throughput calculation.

[L1 Competitive baseline](#l1-competitive-baseline) · [L2 Zero-copy evidence](#l2-zero-copy-evidence) · [L3 Borrowing usability](#l3-borrowing-usability) · [L4 Interactive latency](#l4-interactive-latency) · [L5 Deployment footprint](#l5-deployment-footprint) · [L6 Loop benchmark](#l6-loop-benchmark) · [L7 Workload coverage](#l7-workload-coverage) · [L8 Sampling and reporting](#l8-sampling-and-reporting) · [L9 Rejection tests](#l9-rejection-tests) · [L10 Runtime conformance](#l10-runtime-conformance) · [L11 Resource failure testing](#l11-resource-failure-testing) · [L12 Cache validation](#l12-cache-validation)

### L1. Competitive baseline

[Nex.md](../Nex.md#performance-and-verification) · 498–509

Compare identical useful work with well-tuned C, C++ and Rust. A 5% throughput gap is a review trigger for selected steady-state loops, provided measurement uncertainty is much smaller.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Fastest equivalent baseline per loop** | Ambitious and easy to interpret | Sensitive to tuning, sampling noise and baseline selection |
| Median of the three implementations | Less sensitive to a single outlier | Can conceal a meaningful gap to the best implementation |
| Only compare to the prior Nex release | Useful for regression tracking | Cannot establish external competitiveness |

### L2. Zero-copy evidence

[Nex.md](../Nex.md#performance-and-verification) · 120, 502 · **Additional proposal**

Check returned address and length against the caller's storage, inspect lowering for temporary copies and instrument allocations. Exercise both successes and errors. The C size wrapper alone may optimize the view away.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Direct view tests and complementary measurements** | Separates copying from allocating | Several instruments and path checks are needed |
| Count allocations alone | Simple automated guard | Stack copies and other allocation paths can escape detection |
| Throughput alone | Measures the user-visible result | Cannot explain whether any copying occurred |

### L3. Borrowing usability

[Nex.md](../Nex.md#performance-and-verification) · 504, 582–583

Track simple programs accepted without unsafe workarounds, then count valid cases rejected and how users recover. A short signature still fails the goal if it forces a hidden copy.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Corpus with classified workarounds** | Relates checker precision to real programming effort | Requires maintaining representative examples |
| Count lifetime annotations alone | Quick comparison between designs | Misses allocations and awkward control flow |
| User preference survey alone | Captures subjective friction | Difficult to attribute differences to specific rules |

### L4. Interactive latency

[Nex.md](../Nex.md#performance-and-verification) · 505

Use p95 under one second for a warm private edit on a published 10,000-line multi-module fixture. Measure public edits, clean builds and runnable binaries separately. Repeat with real packages before treating this as representative.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Named warm check latency budget** | Makes slow iterations visible | One fixture can be unrepresentative |
| Mean clean-build time | Easy to automate for releases | Conceals common edit latency and tail cases |
| Editor response only | Measures perceived interactivity | May omit full ownership checking or delayed diagnostics |

[Rust’s compiler performance survey](https://blog.rust-lang.org/2025/09/10/rust-compiler-performance-survey-2025-results/) motivates separating rebuild latency from interactive feedback. The one-second target is Nex’s proposal.

### L5. Deployment footprint

[Nex.md](../Nex.md#performance-and-verification) · 507

Require an explainable link map and a freestanding core test with no mandatory heap, collector or scheduler. Record stripped code, debug data, shared dependencies and runtime memory separately.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Component accounting by target** | Identifies removable costs | More nuanced than one headline number |
| Fixed executable byte cap | Simple acceptance threshold | Can reward shifting work into external libraries |
| Peak resident memory only | Measures the running process | Misses shipment size and startup dependencies |

### L6. Loop benchmark

[Nex.md](../Nex.md#performance-and-verification) · 511–531

Add equal-length inputs to a disjoint destination and return an error on mismatch. Compare cache-resident and streaming sizes. Keep in-place updates as a different API with their own alias rules.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Checked disjoint loop** | Clear proof for optimization and defined mismatch behavior | Does not measure overlapping operations |
| Overlap-safe general loop | More useful for arbitrary caller buffers | Runtime overlap tests or temporary copies affect timing |
| Fixed-size SIMD intrinsic kernel | Exposes the hardware ceiling | Tests hand tuning more than ordinary Nex code generation |

### L7. Workload coverage

[Nex.md](../Nex.md#performance-and-verification) · 533–542

Keep six workloads separate. The decoder tests views, vector loops test code generation, buffers test cleanup, graphs test stale handles, C calls test transition costs and generic builds test the compiler.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Mechanism-specific suite plus real packages** | Shows which subsystem regressed | More fixtures and maintenance |
| One end-to-end application | Reflects a real user's priorities | Can hide individual regressions behind I/O |
| Microbenchmarks only | Excellent isolation and fast iteration | Misses integration, cache pressure and allocation patterns |

### L8. Sampling and reporting

[Nex.md](../Nex.md#performance-and-verification) · 509, 544

Vary run order, separate startup from warmed throughput and publish raw samples, flags, hardware, median and p95. Use enough runs for a meaningful tail estimate and flag noisy conclusions.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Per-workload distributions** | Exposes variability and reproducibility limits | More machine time and analysis |
| Best observed run | Shows a possible lower bound on time | Hides normal variance and ordering bias |
| Single aggregate score | Easy summary across releases | A fast kernel can mask a severe application regression |

### L9. Rejection tests

[Nex.md](../Nex.md#performance-and-verification) · 548–558

Expect a specific code and relevant location. A syntax failure must not count as a successful use-after-move test. Include a nearby accepted version for each important rejection.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Paired positive and targeted negative cases** | Catches both over-rejection and under-rejection | Locations may change when fixtures move |
| Any failure counts | Cheap initial coverage | Wrong failures pass unnoticed |
| Exact output snapshots only | Protects all wording and formatting | Harmless text edits cause brittle test failures |

### L10. Runtime conformance

[Nex.md](../Nex.md#performance-and-verification) · 507, 560 · **Additional proposal**

Compare debug, release and a small independent decoder model. Enumerate all one-byte lengths and selected boundaries, generate varied cases and minimize disagreements. Use memory diagnostics in trusted primitives.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Differential and generated tests with independent examples** | Finds optimization discrepancies and edge cases | Shared mistakes can still survive |
| Only hand-authored examples | Predictable and easy to review | Small input coverage |
| Formal verification as a release prerequisite | Strong guarantees for modeled properties | High initial proof and model maintenance cost |

### L11. Resource failure testing

[Nex.md](../Nex.md#performance-and-verification) · 539, 555–557

Force each allocation to fail in turn and count construction, release and ownership events. Include arithmetic capacity overflow before any request reaches the allocator.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Deterministic fault injection** | Reproducible coverage of rare cleanup paths | Requires controllable allocators and event tracking |
| Random low-memory stress | May expose unanticipated interactions | Difficult to reproduce or guarantee every path |
| Only leak detection after successful runs | Easy to add with existing tools | Misses failed initialization and corruption of preserved contents |

### L12. Cache validation

[Nex.md](../Nex.md#performance-and-verification) · 406, 558

Replay edits to private bodies, public layouts, generic bodies and flags. Compare cached results with clean diagnostics and observable behavior. Normalize irrelevant identifiers and timestamps.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Edit-sequence differential testing** | Direct evidence of correct reuse | Requires extra clean builds |
| Cache hit-rate target alone | Quick measure of reuse | A stale result can look like excellent reuse |
| Require byte-identical binaries alone | Catches many artifact differences | Incidental metadata can differ and diagnostics also matter |

[Back to the decision index](#decision-index)

## M. Delivery and compatibility

The suggested ordering follows the dependencies in the draft. The plan is still open to revision. Milestones describe what a working system must demonstrate.

[M1 First implementation order](#m1-first-implementation-order) · [M2 Growth after the demo](#m2-growth-after-the-demo) · [M3 Budget estimates](#m3-budget-estimates) · [M4 Release gates](#m4-release-gates) · [M5 Stability policy](#m5-stability-policy)

### M1. First implementation order

[Nex.md](../Nex.md#roadmap-and-open-decisions) · 568–570 · **Additional proposal**

Specify minimal examples, implement the checker, then link the decoder from C. Exercise the LLVM toolchain with a tiny independent probe early so Windows setup cannot surprise the team late.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Semantics and borrowing first** | Tests the distinctive risk before large backend investment | Runnable programs arrive later |
| Native hello world first | Early end-to-end motivation and toolchain feedback | Gives little evidence about lifetime safety |
| Prototype all semantics in an interpreter first | Rapid behavioral exploration | Can postpone ABI and layout realities too long |

### M2. Growth after the demo

[Nex.md](../Nex.md#roadmap-and-open-decisions) · 571–574

Prove cleanup with a resource-owning buffer, package it for ordinary users, add a second platform and then assess optional extensions. Collect basic timings all along.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Library, developer release, portability, then expansion** | Each milestone exercises an existing layer | Some audiences wait for tooling or concurrency |
| Tooling and package ecosystem first | Early usability for contributors | Tools may encode unstable language decisions |
| Multiple platforms and concurrency first | Uncovers portability and memory-model risks early | Multiplies failing combinations before a stable reference exists |

### M3. Budget estimates

[Nex.md](../Nex.md#feature-costs-and-trade-offs) · 468–492

Use relative implementation effort alongside runtime, build and maintenance costs. A feature spanning checking, lowering and diagnostic tools should never be priced from runtime instructions alone.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Separate dimensions and qualitative effort** | Honest comparison before team velocity is known | Cannot set a delivery date |
| Calendar estimates for every feature | Useful staffing detail once calibrated | False precision before implementation data |
| Single weighted score | Fast ordering for a fixed audience | Can hide a disqualifying cost in one dimension |

### M4. Release gates

[Nex.md](../Nex.md#roadmap-and-open-decisions) · 560, 566–576

Require observable exit conditions. Block the affected feature on crashes or specified behavior differences, and investigate missed timing targets separately.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Correctness gates with performance reviews** | Prevents speed claims from masking broken behavior | Requires judgment when a performance goal slips |
| Fixed-date release of all planned features | Predictable calendar | Pressures users to absorb unfinished semantics |
| All aspirational speed targets block every release | Strong optimization incentive | Noisy workloads can delay unrelated useful work |

### M5. Stability policy

[Nex.md](../Nex.md#roadmap-and-open-decisions) · 588–590

Publish source semantics, memory rules, supported platforms, package compatibility and explicit C layouts first. Keep native Nex layout and internal IR flexible until dynamic linking needs a stable contract.

| Option | Benefit | Cost or limitation |
|---|---|---|
| **Stable source core and C surface first** | Useful long-lived integrations with room to optimize | Nex libraries may require rebuilding |
| Freeze native Nex ABI immediately | Independent binary distribution | Locks in layout, generics and calling choices early |
| No compatibility guarantees until maturity | Maximum design freedom | High adoption risk for early users |

[Back to the decision index](#decision-index)
