# Fixes for the friction in ADR 0041 and ADR 0038

Date: 30 December 2026. An independent review of two accepted rules that are not built. It covers the paragraph "Methods from `impl` need the interface" of [ADR 0041](../../decisions/0041-module-boundaries.md) and the receiver half of [ADR 0038](../../decisions/0038-static-origin-and-receiver-borrows.md). It follows the [friction evaluation](friction-modules-and-receivers.md) and disagrees with it in two places.

| Rule | Verdict |
|---|---|
| 1. Import for `impl` methods | **Change.** No import inside a package. Across packages the interface must be nameable, also when the `impl` is in the type's own package |
| 2. Receivers as origins | **Keep, and complete it.** No exception for `Copy` types. `from` may name any `read` or `edit` parameter, so the rejected wrapper can be written |

---

## Rule 1: methods from `impl`

### Why the rule as written is wrong inside a package

- It rejects a program that no import can fix. `shape.nex` calls `s.area()`, which `zextra.nex` adds. This is accepted today, and the import that the rule asks for is NX0304 (probed).
- It buys no safety. A second member of one name is NX0303 over the whole package, whatever is imported (probed). A bare name never finds a method. So adding an `impl` in a package cannot change which method an accepted call runs.
- It makes some `pub` methods uncallable. An `impl` header may name a private interface (a reading accepted for 0041), and no other file can import one. Such a method can be called from another file today (probed).
- The dependency edge that the cache needs is already recorded on `origin/main`, without the import.

### Attack on "or in the package that declares `T`"

The idea on the table also exempts an `impl` in the type's package. I would not take that half now.

- **It publishes internal helpers.** A method that sibling files call must be `pub`, since there is no package-level visibility (ruling 10). With the exemption, every `pub` method of an `impl` on an exported type can be called by every dependent package. That holds even if the interface is private or is not exported by `lib.nex`.
- **It removes the local fix for a clash.** Package C writes `impl I for T`, with a method `area`, for a type of package D. D later adds `impl J for T`, also with `area`. With the exemption both are visible in C, and no import line can be dropped. Without it, `J.area` is not visible until C names `J`. [ADR 0037](../../decisions/0037-conformance-coherence-and-dispatch.md) leaves such clashes open.
- **It saves little.** An author who wants a method to come with the type writes it in the type's body, which needs no import.

The cost of leaving it out: a package that has T but not I must get `I` from a re-export or a direct dependency.

Changing this later is not free in either direction. Adding the exemption breaks only code where two methods then clash. Removing it would break every caller that relied on it. So the strict form is the safer start.

### Other attacks

| Attack | Result |
|---|---|
| Coherence | Not touched. ADR 0037 decides where an `impl` may be written. This rule only decides where its methods can be called |
| Generics and constraints | A call through a constraint finds the method in the interface, so it needs no import. A call on a value whose type is a concrete `T`, such as `b.value.area()`, follows the `impl` rule. If constraints depended on imports, one generic call could be valid in one file and not in another, so they must not |
| Re-exports | "Binds it or its module" was unclear for a facade module. The text below uses one test: can the file write the interface's name? |
| A new `impl` breaks a distant file | Yes, loudly. NX0303 is reported at the member that sorts later by module path, which can be the old, untouched `impl`. If the new method is private, callers of the old one also get NX0302 (probed, `far`). Neither the old rule nor this one changes that |
| One package today | The cross-package sentence cannot be tested or broken yet. The first sentence is today's behaviour, so there is nothing to build now |
| `--emit=deps` | `origin/main` merges the `impl` edges into the line of the module, and its contract says they need not be imports and may form a ring. The friction evaluation asked to print them apart. That would contradict what is built, so I dropped it |

### Replacement for the record

Replace the paragraph "Methods from `impl` need the interface" with:

> **Methods from `impl`.** Inside the package that contains `impl I for T`, a method that it adds needs no import. In a file of any other package, the method can be called only where the file can name `I`: at file level, `I` or `module.I` resolves there to that interface, under any name, through a re-export or from the prelude. Otherwise NX0301, and the help names the interface if the file could import it. This holds wherever `T` is declared. It covers instance and static calls and every method in the `impl` body. A method without `pub` stays private to its file. Methods declared in a type's own body, or built into the type, need no import. A call through a constraint, and whether a type satisfies a constraint, never depend on imports. Inside a package, two members of one name on a type stay NX0303, so adding an `impl` there cannot change which method an accepted call runs.
>
> A module depends on every module whose `impl` it relies on, with or without an import. Such an edge is not an import: it may be part of a ring, and NX0304 ignores it.
>
> The part about other packages is built with package dependencies.

Other edits in ADR 0041:

- **Status line:** replace the sentence that starts with "Methods from `impl` need the interface" (as on `origin/main`) with: "The rule on `impl` methods was changed on 30 December 2026 after [a second review](../reviews/evaluations/adr-0038-0041-friction-fixes.md). Inside a package it is today's behaviour. Its part on other packages waits for package dependencies."
- **Amends line:** "decision 5 (when a method of an `impl` in another package can be called) and D1 (the edges of `--emit=deps`)".
- **Reasons, second bullet:** "Across packages, a reader finds where a method comes from through the imports. Inside a package, a search for `impl` or `--emit=interface` shows it."
- **Alternatives, second bullet:** replace with these three.
  - "**Require the import inside a package too:** the source of a method shows in every file, but a type's own module could not call a method that an importing module adds, since the import would be a cycle."
  - "**No import when the `impl` is in the type's package:** fewer imports, but internal `pub` helpers would reach every dependent package, and a name clash would have no local fix."
  - "**No import anywhere:** the same two problems, for every package."
- **Consequences, first bullet:** "Programs that compile today can stop compiling: those that expose a private type."
- **Consequences, second bullet** (a type's own module and cycles): delete.
- **Consequences, add:** "Moving an `impl` into another package can make its callers import the interface."
- **Revisit, add:** "and, when package dependencies are designed, whether an `impl` in the type's own package should need the import."

In ADR 0011, the amendment note and the end of decision 5 should say that the sentence on imports still holds inside a package, and that 0041 adds a condition for other packages.

### What it costs

- Inside a package, the import list does not show which file adds a method.
- Across packages, an import can still seem unused, because its name never appears. A later "unused import" check must count a method call as a use of the interface.

---

## Rule 2: every receiver is an origin

### The problem is real, but it is not in the receiver rule

`fn label(k: Kind) -> str { return k.name() }` is rejected under the rule, and `from k` is NX0206 (probed). So the author of `label` has no fix if `name` belongs to someone else.

The cause is an asymmetry. ADR 0038 lets `from self` name a receiver whatever its type holds, but a parameter must still hold storage. Once `from k` is allowed, every wrapper can be written. If `name` says `from static`, `label` needs no clause. I checked that on a struct that holds an array, with a build that has `from static`.

### Attack on the exception for `Copy` types

The idea is that a method on a small `Copy` value borrows nothing without a clause. I found no way for a view to outlive its source under it today. A scalar cannot be viewed, and no `Copy` type may hold an array or an owner. But it fails on other points.

| Attack | Result |
|---|---|
| An enum gains a payload | `enum DecodeError { short }` is `Copy`. Adding `bad_tag(u8)` ends that, so each of its methods without a clause starts to borrow its receiver. Callers that only print a name break far from the change. This is the silent change that 0038 exists to stop, and error enums often grow this way. With `from static` written, nothing changes |
| Undecided base | [ADR 0039](../../decisions/0039-enum-methods-and-leaving-arms.md) leaves open whether payload-free enums stay `Copy`. `@derive(Copy)` is not built. Until it is, only scalars and those enums would gain |
| `Allocator` ([ADR 0049](../../decisions/0049-scoped-allocators-tied-owners.md)) | It is `Copy` and can be tied to a provider. The drafted exception forbids `from` to name a plain `Copy` value, so `fn allocator() -> Allocator from self` on a `Copy` struct that holds a handle would be NX0206. Excluding types that hold an `Allocator` fixes that, but then a private field changes a signature again |
| Raw pointers | Ruling 18 plans `Ptr<T>`. If it is `Copy`, a `Copy` struct of a pointer and a length could give a view through `unsafe`. Its result would count as static for every caller, and the author could not write `from self`. The exception would then be unsound by default |
| View structs ([ADR 0045](../../decisions/0045-returnable-view-structs.md)) | They may be `Copy` and do lend. The exception needs another exclusion |
| Generic receivers | `T: Copy` includes `str` and `View`, so a type parameter must stay an origin. A call through an interface takes the origin of the interface. So the exception does not help the common `Named` or `Describe` case at all. `from static` on the interface does |
| Adding `@derive(Copy)` | A method that says `from self` would become NX0206 |

The exception makes a signature depend on a second fact, and it needs three exclusions. `from static` is two words, and it stays true when the type grows. Rust makes the same choice with `&'static str`.

I also considered making the clause mandatory when the receiver's type holds no storage. It moves the error to the definition. But then removing a private array field would break an `impl` in another module, so I rejected it.

### Replacement for the record

Replace the "Receivers" paragraph with these three:

> **Receivers.** With no `from` clause, a `read` or `edit` receiver counts as a possible origin whatever its type holds, `Copy` types included. This is ruling 9 as worded. A method that returns only static data says `from static`.
>
> **What `from` may name.** `self`, for a `read` or `edit` receiver, and any `read` or `edit` parameter, whatever its type holds. So a wrapper of a method that borrows can always be written. Inference from parameters does not change: only one that visibly holds data is inferred. A `ViewMut` result still needs an `edit` origin.
>
> **The caller's side.** The result borrows the argument at the origin whatever that argument's type holds. An argument that is a view, an `Option` or `Result` of one, or a view struct passes on what it views instead, as [ADR 0023](0023-call-loans.md) and [ADR 0045](0045-returnable-view-structs.md) say. For a result that holds an owner or an `Allocator`, [ADR 0049](0049-scoped-allocators-tied-owners.md) says what the origin passes on.
>
> ```nex
> fn label(k: Kind) -> str from k { return k.name() }     // `name` borrows, so `label` says so
> fn group(k: Kind) -> str { return k.family() }          // `family` is `from static`: no clause
> ```
>
> **Help.** Where a borrow error comes from a call whose origin has a type with neither borrowable storage nor a type parameter, the help suggests `from static` on the called function. If the error is NX0205, it also suggests `from` with the parameter's name on the enclosing function. This reads types only, never a body, and changes only the text.

Other edits in ADR 0038:

- **Status line:** replace "the receiver rule is not built, and the owner is reconsidering it" (as on `origin/main`) with: "the receiver rule is not built. It was confirmed and completed on 30 December 2026 after [a second review](../reviews/evaluations/adr-0038-0041-friction-fixes.md)".
- **Alternatives, add:** "**No origin for a receiver of a `Copy` type without views:** no clause on simple enum methods. But an enum that gains a payload would silently change its methods, and `Allocator`, raw pointers and view structs would each need an exclusion."
- **Consequences, first bullet, add:** "So can a caller that keeps the result of a function whose `from` names a parameter without storage, such as a `T` that is a `u32`."
- **Consequences, second bullet:** replace "a receiver need not contain borrowable storage" with "a receiver or a parameter that `from` names need not contain borrowable storage". Replace "its rules that a result borrows nothing from a receiver without storage, and that such a type cannot write `from self`" with "its rows "What `from` may name" and "The caller's side (3b)"". Replace the last sentence with: "Its statement about private fields then holds for the origin of a result, for receivers and parameters. It does not hold for a call that may store a view: there a private array field can still make an argument borrowed."
- **Revisit:** keep it as written.

ADR 0006 (row "Which parameter can be an origin?") and the notes in ADR 0023 need the same correction. The NX0206 row of the contracts and rule 3 of the reference change when it is built. The reference example `fn g(n: usize) -> View<u8> from n` is then accepted.

### What it costs

- Every method that returns only text says `from static`, or its callers keep the value borrowed. `let s = kind_of(x).name()` is NX0202 without it.
- `from n` on a `usize` is no longer caught at the header. A wrong name there makes callers borrow too much, never too little. If the body returns a view of another parameter, that is still NX0205.
- Some generic calls get stricter. `return gen(k)`, with `fn gen<T>(x: T) -> str from x` and a local `k: u32`, is accepted today and becomes NX0202. This is needed: otherwise a private array field would still break callers through `from p`.

### Soundness

The rule only adds loans to what the checker has today. The one place where a loan of the variable is replaced is an argument that is itself a view, which is today's behaviour, or a view struct, which ADR 0045 decides. So it adds no way for a view to outlive its source. Widening `from` cannot let a body return more: every return must still come from the origin or be static, and the caller holds the origin.

---

## Checked and reasoned

**Probed** with `build/clang-cl-release/tools/nex/nex.exe`, which is older than the recent merges, on files in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\fix3841` and `...\scratchpad\friction`:

- `cyc` is accepted, and `cyc_import` is NX0304.
- `far`: a new `impl` puts NX0303 in the old file, and NX0302 at the callers.
- `priv`: a `pub` method of an `impl` of a private interface is callable from another file.
- `fromplain`: `from k` on an enum and `from n` on a `u32` are NX0206.
- `structwrap`: with an array field, the wrapper is NX0205 without a clause and accepted with `from p`.
- `evolve`: a private array field turns an accepted caller into NX0201.
- `store`: a call that may store a view has the same private-field leak. `gen(k)` is accepted today.

**Probed** with the build in the worktree `adr-0038-from-static-ba3b30`, which has `from static` but not 0041:

- A wrapper of a `from static` method on a type with an array needs no clause (`w1`).
- A bound view of a temporary receiver is NX0202 (`w2`).
- A call through an interface borrows a `T`, even where the type is a payload-free enum (`w3`).

**Read** on `origin/main`: `view_headers.cpp`, `storage.cpp`, `copy_types.cpp`, `boundary.cpp`, and the contract for `--emit=deps`.

**Only reasoned:** everything about several packages, `@derive(Copy)`, `Allocator`, `Ptr<T>` and view structs, because none of it is built. The new text of rule 2 is not built either, and its soundness is an argument, not a proof. I ran no test suite.
