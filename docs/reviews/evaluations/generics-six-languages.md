# Generics and interfaces: Nex, Rust, C++, Swift, Go, Zig

Evaluated 29 Dec 2026 at commit a0de373, as advice only. The repository was not edited and Nex was not built. I did not read `docs/reviews/`.

## Verdict

**Rust has the best design, for Nex's goals and for general systems programming.** It is the only one that combines all of these:
- bodies checked against their declared bounds
- ownership and borrows that flow through type parameters
- static dispatch by default, with visible `dyn`
- a cross-package coherence rule

Its lead over Swift is real but not large: 0.46 points for Nex's goals and 0.30 in general.

| Rank | Nex's goals | General systems programming |
|---|---|---|
| 1 | Rust 3.92 | Rust 3.92 |
| 2 | Swift 3.46 | Swift 3.62 |
| 3 | Zig 3.15 | Go 3.31 |
| 4 | Nex design 3.09 (cost unknown) | Zig 3.15 |
| 5 | C++ 2.85 | C++ 3.08 |
| 6 | Go 2.69 | Nex design 2.64 (cost unknown) |
| not ranked | Nex as implemented 2.45 | Nex as implemented 2.18 |

- **Nex: Revise.** The core is sound: declared conformance, bodies checked once, modes in signatures. It is close to a smaller Rust. It has no working code generation for generics and refuses many ordinary generic programs.
- **When another choice wins:**
  - Swift, if you need a stable binary interface or shared generic code.
  - Zig, if compile-time computation matters more than checked signatures.
  - C++, if you need specialization and variadics.
  - Go, if a garbage collector is acceptable and simplicity matters most.
- **Positions 3 to 5 for Nex's goals are effectively tied.**

## Gates

"Run" means I ran a program. Swift, Go and Zig are not installed here, so nothing in those three was run.

| Gate | Nex | Rust | C++ | Swift | Go | Zig |
|---|---|---|---|---|---|---|
| Safety | Unknown; checker rules only | Pass by design; compiler hole (below) | **Fail** (run) | Unknown; not checked | **Fail** for racing interface values (docs) | **Fail** (docs) |
| Cleanup | **Unknown** | Pass on tested paths (run) | **Fail** (run) | **Unknown** | **Unknown** | **Unknown** |
| Visible cost | Pass as specified | Pass | Fail: implicit copies | Fail: specialization depends on the optimizer and visibility | Fail: hidden dictionaries and interface conversion | Pass |
| No mandatory runtime | Pass as specified | Pass | Pass | Fail in normal mode; Embedded Swift differs | Fail: garbage collector | Pass |
| Checking without the code generator | Pass | Pass, with one exception (below) | Pass (`-fsyntax-only`) | Unknown | Unknown | Unknown |

**Evidence behind the gates**
- **Rust cleanup:** 5 of 5 values were dropped on normal, early-return and panic paths.
- **Rust safety:** a known-style lifetime trick, with `forbid(unsafe_code)`, compiled on stable 1.97.1 and returned a `'static` reference to a dead local. I count it as a compiler bug, not the design. Read strictly, the shipped compiler fails this gate too.
- **Rust checking exception:** a const assertion inside a generic passed `--emit=metadata` and failed only in a full build.
- **C++ cleanup:** RAII (cleanup in destructors) destroyed 5 of 5 values on the same three paths. A generic `Box<T>` with a raw pointer was then silently copied and ran its freeing destructor twice, with no `-Wall -Wextra` warning.
- **C++ safety:** `std::max` on temporaries gave an AddressSanitizer stack-use-after-scope error. Clang did warn.
- **Go safety:** its memory model says races on interface values can cause "arbitrary memory corruption".

**How I treated the Nex-specific gates**
- Applied literally, only Rust clears all five, with the caveats above. Nex cannot be "Keep" while gates are unknown.
- "No mandatory runtime" and "frontend independence" are Nex requirements. For the others I read the second as "checkable without generating code".
- In the general ranking those two are information, not disqualification.
- Scores do not hide failed gates. A gate failure still counts against adopting that design in Nex.

## Scores (my judgment)

Cells are Nex's goals / general, with one number where they agree.

| Criterion (weight) | Nex design | Nex today | Rust | Swift | Go | Zig | C++ |
|---|---|---|---|---|---|---|---|
| Need (3) | 3/2 | 2/1 | 5 | 4 | 3/4 | 4 | 4/5 |
| Clarity (3) | 4 | 4 | 4 | 3 | 2/3 | 3 | 2 |
| Cost (2) | unknown | unknown | 3 | 3 | 2/3 | 3 | 3 |
| Interaction (2) | 3/2 | 2 | 4 | 3/4 | 3 | 2 | 2 |
| Ease (2) | 3 | 2 | 3 | 4 | 4 | 3 | 2 |
| Expressiveness (1) | 1 | 1 | 4 | 4 | 2 | 4 | 5 |

**Sensitivity**
- **Weights:** Rust stays first with equal weights, with any of the first five criteria doubled, with expressiveness tripled, and with Need removed.
- **One point:** no single one-point score change removes Rust from first place.
- **Combined noise:** I ran 100,000 trials with every score moved by -1, 0 or +1 and every weight scaled 0.5 to 2 times. Nex's cost was drawn from 1 to 5.

| First place in | Rust | Swift | Nex design | Zig | Go | C++ |
|---|---|---|---|---|---|---|
| Nex's goals | 69% | 20% | 6% | 5% | under 1% | under 1% |
| General | 58% | 29% | under 1% | 4% | 8% | under 1% |

- **Lower ranks are fragile.** Many one-point changes reorder them. Nex moves between 2.77 and 3.38 depending only on its unknown cost.

## Feature-specific answers

| Question | Nex | Rust | C++ | Swift | Go | Zig |
|---|---|---|---|---|---|---|
| Body checked against constraints? | Yes (checked) | Yes (run) | No (run) | Yes (docs) | Yes (not probed) | No, "compile-time duck typing" (docs) |
| Conformance | Declared | Declared | Structural | Declared | Implicit | None |
| Dynamic dispatch | None; `dyn` listed as later | `dyn` | `virtual` | `any` | Interface values | Hand-written tables |
| Code generation | One copy per type, planned | One copy per type | One copy per type | Shared or specialized | Shared by memory shape, plus dictionary | One copy per type |
| Two packages give the same conformance | Not designed | Rejected (orphan rule) | No rule | Warning; undefined behaviour at run time | Cannot arise | Not applicable |

One small algorithm used at 8 integer types produced 8 copies in both Rust and C++. Nothing about speed, build time or memory was measured.

## Best and worst of each

- **Nex.**
  - *Best:* the signature carries modes, `throws`, view origin and the duty to handle a `Result`. Errors for body misuse and dropped results were clear.
  - *Worst:* the list of refused programs, below.
- **Rust.**
  - *Best:* a caller needs only the signature, and borrows work inside generics.
  - *Worst:* lifetime and bound complexity, the orphan rule, and code duplication.
- **C++.**
  - *Best:* unmatched expressive power.
  - *Worst:* a concept does not limit the body. My template used an undeclared method and failed only for the type that lacked it.
- **Swift.**
  - *Best:* associated types, readable `some` and `any`, and separate compilation.
  - *Worst:* performance depends on whether the optimizer can see the body. Parameters are implicitly `Copyable`, with move-only support added later through `~Copyable`.
- **Go.**
  - *Best:* small and easy; implicit satisfaction suits separate packages. Go 1.27 adds generic methods, but not in interfaces.
  - *Worst:* hidden indirection and the runtime dependence.
- **Zig.**
  - *Best:* one mechanism covers generics and compile-time work, and costs stay explicit.
  - *Worst:* the signature does not state what a type must provide, so a body edit can break callers.

## Nex: designed versus implemented

**Works in `nex check`**
- Bodies are checked once, even if never called.
- Moving a `T` twice is rejected.
- `struct Box<T>: I` works when the method does not mention `T`.
- An interface method may return `Option<View<u8>>`, which suits a record reader.

**Rejected today, with an accepted fix (ADR 0021)**
- `Self` in interfaces
- user types as `Ordered`
- several interfaces on one struct
- argument-order-independent inference (I reproduced the order bug, NX0405)

**Rejected, with no accepted fix that I found**
- Generic interfaces and associated types.
- `struct Box<T>: Get` whose method returns `T`.
- Conformance for `Buffer<u8>` or an array.
- Views as type arguments for user generics.
- Explicit type arguments in calls.
- Returning the larger of two borrowed, non-`Copy` values.

**Not implemented at all:** lowering of generics. `--emit=ir` gives NX1001.

## What Nex should do

**Copy**
1. From Rust: a coherence rule for conformances between packages, before packages can depend on each other. This is the hardest item to add later.
2. From Rust and Swift: associated types, or a minimal generic interface. Without one, a container cannot offer a generic "get my element" interface.
3. From Rust: views through type parameters, using the origins Nex already tracks. A zero-copy decoder will want this early.
4. From Rust: conformance for generic types under a condition, so `Buffer<T>` can satisfy an interface.
5. From Rust and Swift: explicit syntax for dynamic dispatch, if it is ever added.

**Keep:** declared conformance, bodies checked once, `T: Discard`, one code generation strategy, and the instance listing.

**Avoid**
- C++ and Zig: bodies checked only when used.
- Go: value and interface calls that look the same.
- Swift: performance that depends silently on visibility, implicit `Copyable`, and duplicate conformances left to run time.

**What would change this verdict**
- Nex would move up if the decoder and a growable collection compile, survive injected failures with exact cleanup, and need no associated types or views in generics.
- If those programs need many workarounds, the current limits should be redesigned.

## The same program in each

A stack plus "find the largest". Nex passed `nex check` only. Fuller Rust and C++ versions were built and run. The Swift, Go and Zig sketches are **uncompiled**.

```text
// Nex (integers only today)
struct Stack<T> {
    items: Buffer<T>,

    edit fn push(take value: T) throws(AllocError) {
        items.try_push(value)?
    }
}
fn largest<T: Ordered + Copy>(s: Stack<T>, start: T) -> T {
    var best = start
    for i in 0..s.items.len {
        let v = s.items[i]
        if best < v {
            best = v
        }
    }
    return best
}
```
```rust
struct Stack<T> { items: Vec<T> }
impl<T> Stack<T> { fn push(&mut self, v: T) { self.items.push(v) } }
fn largest<T: PartialOrd>(s: &[T]) -> Option<&T> {
    let mut best = s.first()?;
    for x in s { if best < x { best = x } }
    Some(best)
}
```
```cpp
template<class T> struct Stack { std::vector<T> items; void push(T v) { items.push_back(std::move(v)); } };
template<std::totally_ordered T> const T* largest(const std::vector<T>& s) {
  if (s.empty()) return nullptr;
  const T* b = &s[0];
  for (auto& x : s) if (*b < x) b = &x;
  return b;
}
```
```swift
struct Stack<T> { var items: [T] = []; mutating func push(_ v: T) { items.append(v) } }
func largest<T: Comparable>(_ s: Stack<T>) -> T? {
    guard var best = s.items.first else { return nil }
    for x in s.items where best < x { best = x }
    return best
}
```
```go
type Stack[T any] struct{ items []T }
func (s *Stack[T]) Push(v T) { s.items = append(s.items, v) }
func Largest[T cmp.Ordered](s *Stack[T]) (best T, ok bool) {
	for i, x := range s.items { if i == 0 || best < x { best, ok = x, true } }
	return
}
```
```zig
fn Stack(comptime T: type) type {
    return struct {
        items: std.ArrayList(T) = .empty,
        fn push(self: *@This(), a: std.mem.Allocator, v: T) !void { try self.items.append(a, v); }
    };
}
fn largest(comptime T: type, s: []const T) ?T {
    if (s.len == 0) return null;
    var best = s[0];
    for (s[1..]) |x| if (best < x) { best = x; };
    return best;
}
```
The Nex version copies elements and needs a start value. Rust and C++ can return a reference to the element.

## Evidence limits

- **Tools used:** rustc 1.97.1, clang 22.1.8, and the existing `nex.exe`.
- **Documentation used:**
  - Rust: Reference and rustc dev guide
  - C++: cppreference
  - Swift: language book, SE-0364, SE-0427, optimization and library evolution documents
  - Go: 1.27 specification, memory model, dictionary design from 1.18 (may be outdated)
  - Zig: 0.16 reference
- **How it was read:** pages came through a summarizing fetch tool, and the Go and Zig references only in part.
- **Not checked against official documentation:**
  - Embedded Swift details (search summaries only)
  - Zig's hand-written interface tables (third-party pages)
  - Go's body checking
  - that C++ concepts never check bodies (from my probe and mailing-list posts)
- **Scores and weights are one evaluator's judgment.** Mature languages were compared with a design that has never run a generic program. That uncertainty cuts both ways for Nex.
- **Probes:** `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\cmp-generics` (`score.js` reproduces the sensitivity figures).
