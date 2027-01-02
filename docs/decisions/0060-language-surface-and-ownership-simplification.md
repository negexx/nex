# 0060. Language surface, generalized view types and allocator simplification

- Status: proposed. Numbered 0060 because `main` uses up to 0058 and an in-flight branch uses 0059.
- Date: 2027-01-01
- Amends: [ADR 0003](0003-language-surface.md), [ADR 0006](0006-origin-clause.md), [ADR 0007](0007-grammar-judgment-calls.md), [ADR 0014](0014-generics.md), [ADR 0021](0021-feature-audit-rulings.md), [ADR 0022](0022-view-cuts.md), [ADR 0036](0036-replace-through-exclusive-access.md), [ADR 0042](0042-must-finish-types-and-the-drop-block.md), [ADR 0043](0043-first-version-of-closures.md), [ADR 0046](0046-several-origins-in-from.md), [ADR 0054](0054-call-site-edit.md), [ADR 0056](0056-match-payload-modes.md)
- Supersedes: [ADR 0034](0034-vec-and-stored-allocator.md), [ADR 0045](0045-returnable-view-structs.md), [ADR 0049](0049-scoped-allocators-tied-owners.md), [ADR 0050](0050-vec-and-allocator-lowering.md) (for the stored-provider `Vec` layout and `Allocator` type-argument rules)

## Context

After slice 12 steps 3 to 6, call-site `take` ([ADR 0058](0058-call-site-take.md)), and `nex check` export checks (`main` at `c1baacb`), the language design still carries several unbuilt overlapping special cases—stored-allocator `Vec` bloat plus tied-owner lifetime tracking ([ADR 0049](0049-scoped-allocators-tied-owners.md)), a restricted `view struct` universe banned from user enums and generics ([ADR 0045](0045-returnable-view-structs.md)), quasi-linear `@must_finish` types ([ADR 0042](0042-must-finish-types-and-the-drop-block.md)), and `edit` clashing with `ViewMut<T>` / `PtrMut<T>`. At the same time, `String`, `Map`, floats, and generic monomorphization are not yet built, making this the last low-cost window to unify the surface before those features lock the rules in place.

This record consolidates what is **removed**, **changed**, **added**, and **kept**—incorporating the audit of [feature-review.md](../proposals/feature-review.md)—so Nex stays small like C and Go, zero-cost like C++, memory safe like Rust without `'a` lifetime annotations, and pleasant to write like TypeScript.

## Decision

### 1. Removed and explicitly rejected

| Item | Previous record | Reason for removal |
|---|---|---|
| `edit` keyword | [ADR 0003](0003-language-surface.md), [ADR 0021](0021-feature-audit-rulings.md) | Replaced by `mut` everywhere; aligns with `ViewMut<T>` and `PtrMut<T>` (`var` stays for owned mutable locals; `take` stays the single ownership-transfer keyword) |
| Mandatory 32-byte stored provider in `Vec<T>` | [ADR 0034](0034-vec-and-stored-allocator.md), [ADR 0050](0050-vec-and-allocator-lowering.md) | Taxes every `Vec` with +33% size and indirect calls even on the default heap, and forces tied-owner lifetime tracking |
| Tied-owner allocator lifetime checker and `Allocator` type-argument bans | [ADR 0049](0049-scoped-allocators-tied-owners.md), [ADR 0050](0050-vec-and-allocator-lowering.md) | Replaced by `Vec<T, view A = Heap>` using the single generalized `view` rule; deletes an unproven secondary lifetime system |
| Second-class `view struct` ban list | [ADR 0045](0045-returnable-view-structs.md) | Banning view types from user enums, generics, and `drop` while granting `Option`/`Result` hardcoded magic creates arbitrary cliffs; replaced by generalized `view` types |
| `@must_finish` quasi-linear types | [ADR 0042](0042-must-finish-types-and-the-drop-block.md) | Leaves container discharge unsolved, withdrew `File` protection anyway, and adds linear-type complexity to generics before v1 |
| `T: Discard` generic constraint | [ADR 0021](0021-feature-audit-rulings.md) ruling 24 | Avoids poisoning generic signatures with a drop-permission bound; unhandled `Result` checking stays focused on concrete/result sites rather than a viral trait bound |
| Optional named parameters with defaults | [ADR 0021](0021-feature-audit-rulings.md) ruling 46 | Adds call-resolution and grammar complexity for little systems-language payoff in v1 |
| Restricted capture-list closures (`[edit x] y => ...`) | [ADR 0043](0043-first-version-of-closures.md) | Parked until after Slice 13 monomorphization; avoids locking in the `return`-leaves-closure vs. `return`-leaves-function inconsistency with `match` arms ([ADR 0039](0039-enum-methods-and-leaving-arms.md)) |
| `defer` *(not added)* | — | Deterministic `drop {}` already guarantees cleanup without adding a new keyword or control-flow edge cases |
| Zig-style per-call allocator arguments *(not adopted)* | — | Adds everyday ergonomic friction (`v.push(alloc, x)`) and is unsound in a safe language if mismatched allocators are passed to `push`/`free` |
| Named Rust-style `'a` lifetimes *(not added)* | — | Preserves Nex's annotation-free everyday syntax; generalized `view` types cover the common cases with one rule |
| Tuples / anonymous pairs *(not added)* | [ADR 0007](0007-grammar-judgment-calls.md) | Adds a structural type kind (`()` vs. `void`, `(T,)`, `.0`/`.1` access) and weakens nominal clarity; generalized `view struct` + field shorthand + struct destructuring cover multi-value returns cleanly |
| `^n` from-end indexing (`#10`) | [ADR 0021](0021-feature-audit-rulings.md) ruling 11 | Visually clashes with bitwise XOR `^`, still traps on empty slices instead of returning `Option`, and adds grammar/lowering bloat over `data.len - 1` or `data.last()` |
| Internal effect inference (`#90`), inferred-effect reports (`#93`), and `nex explain` (`#4`) | [plans/safety-and-effects.md](../plans/safety-and-effects.md) | LLVM already infers backend attributes internally; frontend interprocedural effect/range inference breaks API modularity and adds heavy analysis complexity before core compilation is complete |
| Compile-time range checks / refinement types (`#67`) | [feature-review.md](../proposals/feature-review.md) | Adds heavy static interval-proving complexity; existing `comptime assert` and private checked constructors cover constants and runtime invariants cleanly |
| Context-restricted `f"..."` interpolation inside format calls (`#78`) | [feature-review.md](../proposals/feature-review.md) | Non-orthogonal grammar that only works inside formatting calls; support `{name}` directly in format strings when `std.fmt` lands post-v1 |
| Control-flow type narrowing (`if x == .none`) *(not added)* | — | Adds flow-sensitive type-state tracking across CFG branches, mutations, and aliases; `let ... else` and `if let` already cover the common cases with pure lexical scoping |
| Unified single `for` loop (`for cond {}` / `for {}`) | [ADR 0021](0021-feature-audit-rulings.md) ruling 3 | Replaced by separate `for`, `while`, and `loop` blocks so iteration, condition loops, and unconditional loops are visually distinct and avoid head-restriction parsing ambiguity |
| Borrowed views inside `throws(E)` error types *(reaffirmed no)* | [ADR 0006](0006-origin-clause.md), [ADR 0009](0009-ownership-rulings.md) | Would drag borrow origins through every error path and `?` chain; an offset (`usize`) plus reason enum stays small, `Copy`, and zero-lifetime |
| Structural error unions (`IoErr \| ParseErr`) *(not added)* | [ADR 0044](0044-error-conversion-from-cases.md) | Adds structural subtyping, union flattening, and tag-remapping codegen while leaking internal errors into public signatures; named enums with `from` cases stay |
| `?` on `Option` *(not added in v1)* | — | Never silently turns absence into an error in `throws(E)` functions; `let .some(x) = opt else { return .none }` already covers `Option` propagation cleanly |

### 2. Changed

#### A. Unified `mut` and `take` for borrows and transfers (keeping `var`)

`var` remains the keyword for owned mutable local bindings. One exclusive-access keyword (`mut`) and one ownership-transfer keyword (`take`) apply consistently across every borrow and transfer site:

| Site | Before | After |
|---|---|---|
| Owned mutable local | `var x = 0` | `var x = 0` *(unchanged)* |
| Mutable element borrow | `let edit p = items[i]` | `let p = mut items[i]` |
| Parameter mode | `edit x: T` / `take x: T` | `mut x: T` / `take x: T` |
| Call site | `f(edit x)` / `g(take x)` *(ADR 0054 / 0058)* | `f(mut x)` / `g(take x)` *(both explicit)* |
| Method receiver | `edit fn reset()` / `take fn close()` | `mut fn reset()` / `take fn close()` |
| Match mode | `match edit x` / `match take x` | `match mut x` / `match take x` |
| `replace` ([ADR 0036](0036-replace-through-exclusive-access.md)) | `replace(edit place, fresh)` | `replace(mut place, take fresh)` |

* **Why `var` stays alongside `let p = mut items[i]`:** With `let mut`, `let mut x = items[i]` (mutable local copy) and `let x = mut items[i]` (in-place mutable borrow of the container) differ only by the position of one word while changing whether writes reach the container. Keeping `var x = items[i]` for an owned mutable copy and `let x = mut items[i]` for an exclusive borrow makes the distinction visually unmistakable for both `Copy` and non-`Copy` types, and mirrors call-site `f(mut items[i])`.
* **Call-site `take` rule:** Required when transferring ownership of an existing named non-`Copy` variable or place (`save(take file)`). Omitted for `Copy` values and fresh temporaries/literals (`items.push(make_item())`) so everyday calls stay low-noise while ownership transfers of live variables are always visible at a glance.
* **Method receivers:** Stay unmarked at the call site (`counter.inc()`, `file.close()`), matching existing Nex rules.

#### B. Generalized `view` types *(prototype — requires adversarial soundness review before implementation; replaces [ADR 0045](0045-returnable-view-structs.md))*

Every type is either **owned** (the default) or a **`view` type** (holds a borrow and cannot outlive its source). There are no `'a` lifetime parameters. **This design is a hypothesis to prove:** before any checker code is written, it must survive a dedicated adversarial review and attack corpus covering `view T`, `view enum`, and `view` types with `drop {}` (specifically field drop order if a `view` type holds owned resources alongside views, drop order of `take` parameters where one borrows another, reassignment in loops, and container element restrictions).

```nex
pub view struct Header {
    pub name: View<u8>,
    pub value: View<u8>,
}

pub view enum ParseEvent {
    header(Header),
    body(View<u8>),
    end,
}

pub view struct Cursor<T> {
    data: View<T>,
    pos: usize,

    pub static fn new(data: View<T>) -> Cursor<T> {
        return Cursor { data, pos: 0 }
    }

    pub mut fn read(n: usize) -> Option<View<T>> { ... }
}

// Generic types opt in to holding views with `view T`:
enum Option<view T> {
    some(T),
    none,
}
```

* **`view struct` and `view enum`:** Any struct or enum declared `view` may hold `View<T>`, `str`, other `view` types, or generics instantiated with a `view` type.
* **Opt-in generic parameters (`view T`):** Ordinary generic parameters (`fn sort<T>`, `struct Box<T>`) accept owned types only, keeping normal generic code free of borrow complexity. Writing `view T` allows `T` to be either owned or a `view` type; an instantiation `G<X>` is itself a `view` type if and only if `X` is a `view` type. Built-in `Option<view T>` and `Result<view T, E>` follow this exact rule instead of hardcoded compiler exceptions.
* **Deterministic `drop {}` on `view` types:** Permitted. Because locals are destroyed in reverse initialization order and a `view` value cannot outlive or be stored past its source (`NX0202`), the `view` value always drops while its source is still alive.
* **Single merged origin per value:** All borrows stored inside one `view` value merge into one origin set. Signatures continue to use Nex's existing elision and `from` clauses ([ADR 0006](0006-origin-clause.md), [ADR 0046](0046-several-origins-in-from.md)) with no `'a` syntax.
* **What stays disallowed:** Putting a `view` value into a thread/channel or escaping past its source (`NX0202`), or storing a view from an unrelated source through a `mut` parameter of a `view` type (same anti-aliasing rule as [ADR 0045](0045-returnable-view-structs.md)).

#### C. Default-heap, 24-byte `Vec<T, view A = Heap>` (replaces [ADR 0034](0034-vec-and-stored-allocator.md), [ADR 0049](0049-scoped-allocators-tied-owners.md), [ADR 0050](0050-vec-and-allocator-lowering.md))

```nex
// Everyday code: A defaults to Heap -> 24 bytes (data, len, cap), direct heap calls, zero noise:
var items = Vec<u8>.new()
items.push(1)?

// Scoped arena: ArenaRef is a normal `view` type borrowing `arena`:
var arena = Arena.new()                       // declared 1st -> drops 2nd
var scratch = Vec<u8, ArenaRef>.new_in(arena) // view of `arena`, declared 2nd -> drops 1st
var temp = Vec<u8, ArenaRef>.new_in(arena)    // multiple Vecs on one Arena allowed
scratch.push(1)?
// arena.reset()  -> NX0201: `scratch` and `temp` borrow `arena`
// return scratch -> NX0202: `scratch` outlives `arena`
```

* **`Heap` is zero-sized:** `Vec<T>` (`Vec<T, Heap>`) is 24 bytes (pointer, length, capacity), matching Rust and C++, with direct calls to the process heap and no indirect function-pointer overhead. `Vec`'s element parameter `T` remains owned-only (not `view T`), so `Vec` itself does not become a container of borrowed views.
* **Explicit trade-off reversing [ADR 0034](0034-vec-and-stored-allocator.md):** ADR 0034 stored the allocator handle inside every `Vec` specifically so that a non-generic function `fn fill(mut out: Vec<u8>)` could grow a vector from any allocator without mentioning `A` in its signature. Reversing ADR 0034 accepts the opposite trade: a non-generic `mut out: Vec<u8>` accepts **heap vectors only**; a function that needs to grow an arena-backed vector either takes a generic allocator parameter (`fn fill<view A: Allocator>(mut out: Vec<u8, A>)`) or writes through a slice/writer interface (`ViewMut<u8>` / `Writer`). We accept this trade deliberately because most APIs read `View<T>` or write into slices/writers anyway, whereas storing a provider inside every `Vec` taxes every heap vector permanently (+33% size and indirect calls) and forces ADR 0049's unproven tied-owner lifetime checker.
* **Scoped allocators reuse the `view` rule:** `ArenaRef` and `TestAllocatorRef` are ordinary `view` types that share-borrow their provider (`Arena` / `TestAllocator`). Internal bump/bookkeeping allocation takes a shared borrow (single-threaded, interior mutability inside the trusted runtime primitive), while `arena.reset()` takes `mut self`. Existing `NX0201`/`NX0202` checks prevent resetting, moving, or outliving the provider—eliminating [ADR 0049](0049-scoped-allocators-tied-owners.md)'s tied-owner checker entirely (contingent on the adversarial soundness review of section 2B).
* **Same pattern for `String` and `Map`:** Default heap-backed types stay minimal and zero-overhead, with an optional `view A = Heap` parameter once Slice 13 generics land.

#### D. Separate loop constructs (`for`, `while`, and `loop`)

Replaces [ADR 0021](0021-feature-audit-rulings.md) ruling 3's overloaded `for` loop with three explicit loop forms (reserving `while`, `loop`, `break`, and `continue`, amending [ADR 0007](0007-grammar-judgment-calls.md)):

* **`for`** — counted ranges and iteration only: `for i in 0..n { ... }`, `for _ in 0..n { ... }`, `for x in items { ... }`.
* **`while`** — condition loops: `while condition { ... }`.
* **`loop`** — unconditional loops: `loop { ... }` (exited via `break`, `return`, or `throw`).
* Labelled `break` and `break` with a value stay out for v1.

#### E. De-overloading `from`

* `from` is no longer overloaded onto `mut` parameters or owned allocator ties ([ADR 0049](0049-scoped-allocators-tied-owners.md) removed).

### 3. Added

| Addition | Purpose | Example |
|---|---|---|
| `let <pattern> = <expr> else { ... }` and `if let <pattern> = <expr> { ... }` | Eliminates nested `match` indentation for `Option`, `Result`, and enums with pure lexical scoping (no flow typing); `else` block must diverge (`return`, `throw`, `break`, `continue`) | `let .some(hdr) = parse(buf) else { return .none }` |
| Struct destructuring | Unpacks named struct fields cleanly without positional `.0`/`.1` ambiguity | `let { name, value } = header` |
| Struct literal field shorthand | Removes `name: name` noise when binding and field names match | `return Header { name, value }` |
| Inspectable `IoError` and `AllocError` variants | Replaces opaque tag-0 built-in errors so callers can actually handle failure causes | `IoError.not_found`, `IoError.permission_denied`, `AllocError.out_of_memory`, `AllocError.capacity_overflow` |
| Null-pointer niche for `Option<Ptr<T>>` and `Option<PtrMut<T>>` | Keeps nullable raw pointers 8 bytes with zero tag overhead for C interop and `drop {}` handles | `ptr: Option<PtrMut<CFile>>` |
| Equality operators (`==` / `!=`, `#36`) | Essential for tests, newtype IDs, and `Map`, via `@derive(Eq)` or `Eq` conformance | `@derive(Eq) struct UserId { value: u64 }` |
| `swap` (`#44`) and `items.swap(i, j)` (`#46`) | Companion safe primitives to `replace` that cannot be implemented in safe Nex without uninitialized `T` or aliased element borrows | `swap(mut a, mut b)` and `items.swap(i, j)` |
| Compile-time layout queries (`#97`) | Exposes target layout facts the compiler already computes for `@export(C)`, wire formats, and verifying 24-byte `Vec` / 8-byte `Option<Ptr<T>>` | `sizeof(Header)`, `alignof(Header)`, `offsetof(Header, value)` |
| Runtime `assert` source context (`#123`) | Failed `assert` traps report static file, line, and column via `RtSite` for debugging and `nex test` | `assert(count <= body.len)` |

### 4. Kept unchanged

The core foundation of Nex remains intact:
* `throws(E)` with value-based `Result` (no unwinding) and declared `from` error-wrapping enum cases ([ADR 0044](0044-error-conversion-from-cases.md)).
* Deterministic `drop {}` blocks running in reverse initialization order (no `defer`).
* Trapping integer arithmetic by default, `T(x)` lossless conversions, and explicit `checked_`/`wrapping_`/`saturating_` operations.
* Strict exhaustive `match` (only `_` is catch-all, unreachable arms rejected, enum case shadowing rejected).
* `let` and `var` for owned immutable and mutable local bindings (leaving `mut` unambiguous for exclusive borrows and mutation access).
* `take` as the single ownership-transfer keyword, including call-site `take` as already implemented in [ADR 0058](0058-call-site-take.md).
* Partial field moves, field-precise loans, `match mut`/`match take`, `replace`, and `drop {}` blocks ([ADRs 0055 to 0057](0055-field-moves-and-replace.md)).
* Package coherence and static dispatch by default ([ADR 0037](0037-conformance-coherence-and-dispatch.md)).
* `@export(C)` with generated `.h` headers, `nex check` `NX1004` export checks, and validated `View<u8>` boundaries ([ADR 0035](0035-c-exports.md)).
* Inline `test "name" {}` blocks and LLVM isolation in `nex_llvm`.

## Reasons

* **One mechanism per concept:** Generalized `view` types replace both ADR 0045's restricted `view struct` and ADR 0049's tied-owner checker while still avoiding `'a` lifetime annotations.
* **Honest call sites:** Requiring both `mut` and `take` (for named non-`Copy` values) makes ownership transfer and mutation equally visible without reading callee signatures.
* **Zero-cost defaults:** `Vec<T, view A = Heap>` gives everyday code zero allocator friction and a 24-byte direct-heap layout, while still supporting safe scoped arenas with zero runtime overhead.
* **Smaller spec, higher ergonomics:** Dropping `@must_finish`, `T: Discard`, optional named parameters, tuples, `^n` indexing, flow-sensitive narrowing, and premature closure/effect-inference rules cuts compiler surface area while `let ... else`, `if let`, struct destructuring, and field shorthand improve daily code clarity.

## Alternatives

* **Rust-style `'a` lifetimes:** More expressive for structs holding two views with independent lifetimes, at the cost of lifetime-parameter noise across structs, `impl`s, and signatures. Rejected to keep Nex approachable.
* **Zig-style per-call `Allocator` parameters:** Keeps `Vec` at 24 bytes without default generic arguments, but adds call-site boilerplate to simple programs and cannot prevent mismatched-allocator UB in safe code without extra static tracking.
* **Keeping 32-byte `Vec` + ADR 0049 tied owners:** Keeps `Vec<T>` non-generic across allocators, at the permanent cost of +33% container size, indirect calls on the default heap, and a second lifetime-tracking subsystem in the checker.
* **Adding `defer`:** Convenient for ad-hoc C cleanup, but redundant with `drop {}` and adds another keyword and control-flow interaction to specify and verify.

## Open points

1. **Disambiguating `from`:** Decide whether `from` stays in both error cases (`io(from IoError)`, [ADR 0044](0044-error-conversion-from-cases.md)) and view origins (`-> View<u8> from input`), or whether error cases use a distinct word such as `wrap`.
2. **Transitional `Vec` before Slice 13:** Default generic arguments (`Vec<T, view A = Heap>`) require Slice 13 monomorphization. Decide whether to keep a 24-byte heap-only `Vec<T>` until Slice 13 lands (and re-add `ArenaRef` / `TestAllocatorRef` as the `A` parameter in Slice 13) or keep a temporary internal test hook in the harness meanwhile.
3. **`Arena` interior mutability & thread safety:** Specify that `ArenaRef` is non-`Send` / single-threaded so shared-borrow bump allocation is statically race-free when concurrency arrives.
4. **Adversarial soundness proof for generalized `view` types (section 2B):** Write attack programs and settle exact rules before building—in particular: whether a `view` type may hold owned fields with `drop` alongside views (to prevent reverse-field-order use-after-free), `take` parameter drop order when one parameter borrows another, reassignment of `view` values with `drop` in loops, and interactions with `replace` and `swap`.
5. **Closures and `@no_alloc` (`#8`) deferred:** Re-open closures and `@no_alloc` only after Slice 13 monomorphization and real compiled Nex programs exist. Ensure closure `return` behavior does not clash with `match` arms. Note explicitly that **a signature without `throws(AllocError)` does not guarantee a function is allocation-free** (a function can allocate and catch `AllocError` internally); until `@no_alloc` is evaluated post-v1, allocation-free contracts rely on documentation and testing with a counting or failing allocator.
6. **Value-producing `catch |err| { ... }` blocks and debug error return traces deferred:** Evaluate post-v1: letting `catch` blocks yield a fallback value after statements (e.g., logging then returning a default) without overhauling Nex's statement-block model now, and Zig-style debug-only error return traces (zero syntax, zero `Result` layout change, zero `--release` cost) so unhandled `throw` / `?` chains show where an error originated.

## Consequences

* **Front end and corpus:** Mechanical rename of `edit` → `mut` across grammar, parser, diagnostics, and conformance fixtures (`var` stays untouched), removal of `^n` from-end indexing, plus `let p = mut place`, call-site `take` for named non-`Copy` transfers, separate `for` / `while` / `loop` blocks with `break` and `continue`, and grammar for `let ... else`, `if let`, struct destructuring, struct field shorthand, `==`/`!=` derivation, `sizeof`/`alignof`/`offsetof`, and (once proven) `view enum` and `view T`.
* **Ownership checker:** Removes the planned ADR 0049 tied-owner subsystem and ADR 0042 `@must_finish` tracking. Generalizes the existing origin/holder rules to any `view` type (structs, enums, `view T` generics, and `view` types with `drop {}`).
* **IR, LLVM backend, and runtime:** Shrinks default `Vec<T>` from 32 bytes to 24 bytes and removes the stored provider pointer from heap `Vec`s; adds real error enum tags for `IoError`/`AllocError` and null-pointer niche layout for `Option<Ptr<T>>`/`Option<PtrMut<T>>`.
* **Merged Slice 12 work:** Keeps all core ownership mechanics merged in PRs #47–#50 ([ADRs 0055 to 0058](0055-field-moves-and-replace.md): partial field moves, `replace`, `match` payload modes, `drop {}` blocks, call-site `take`, and `nex check` export validation); renames `edit` → `mut` across ADRs 0054 and 0056 and supersedes any remaining `edit` naming in in-flight ADR 0059 once accepted.
* **Delivery order:** Freeze further paper ADRs until the core compiled vertical slice—keyword unification, `String`, floats, Slice 13 monomorphization, and `nex test`/`nex run`—runs on real multi-hundred-line Nex programs.
* **Revisit** if real compiled Nex programs frequently need two independently-lived borrowed fields in one struct (the 1% limitation of merged-origin `view` types), or if non-generic library functions frequently need to accept growable `Vec`s from mixed runtime allocators.
