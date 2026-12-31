# Generics and interfaces: evaluation

**Feature and commit.** Generic functions and types, constraints, interfaces and conformance, `Ordered`, `Copy`, `@derive`, instances, cross-module behaviour. 28 December 2026, commit a0de373 plus the uncommitted rubric. Nothing in the repository was edited, built or tested.

**Binary.** I used the existing `build/clang-cl-release/tools/nex/nex.exe` (28 Dec, 22:54). It is a few minutes older than HEAD. The compiler sources changed only in small, comment-sized edits since the slice 10 merge (10 lines in 8 files), so I treat it as current. It has no native backend, so `nex build` was not available.

**Evidence labels:** S = specified, C = checked with `nex check`, J = judgment. Nothing here is Built or Measured: generics have no code generation yet (`--emit=ir` gives NX1001).

## Verdict: Revise (3.0 of 5, cost not scored)

The core design holds: bodies checked once against declared constraints, explicit conformance, static dispatch only. No probe broke ownership or view rules through a generic. As it stands, though, generics cannot carry a collections library, and one accepted ruling would make enums worse.

### Most important findings

1. **A generic type can have at most one interface (C).**
   - `struct S: A + B` is a syntax error, and an `impl` on a generic type is rejected (NX0606). A plain struct can work around this with `impl B for S`; a generic one cannot.
   - Ruling 35 (ADR 0021:83) allows several interfaces, but is not implemented.
   - A method that mentions the type's own `T` can never satisfy an interface (reference.md:2905). There are no generic interfaces either, so a general `Iterator` or `Container` interface cannot be written.

2. **Enums are nearly shut out of interfaces, and ruling 37 would finish the job (C and S).**
   - Enum bodies cannot hold methods (reference.md:3474). The page's form `enum E: I { ... }` (generics.md:211) is therefore NX0603 for any interface with a method, unless an `impl` of another interface happens to supply it.
   - A generic enum cannot conform to an interface that has a method.
   - A plain enum works today only through `impl I for E`. Ruling 37 (ADR 0021:85) limits `impl` to types declared elsewhere, and I found no replacement for local enums.

3. **Editing a private body breaks callers in other modules (C).**
   - Whether `T` may be a `Result` is worked out from the body and everything it calls. It does not appear in `--emit=interface`. See probe P1.
   - This undercuts checking callers from the signature. Ruling 24 (`T: Discard`) fixes it, but is not implemented.

4. **A constraint used only through static methods gives an uncallable function (C).**
   - `fn get<T: Zero>() -> u32 { return T.zero() }` is accepted, but every call is NX0405 and there is no explicit type argument syntax.
   - The workaround is a dummy value or a phantom parameter. The page's own example passes an unused `x: T` (generics.md:358).

5. **A generic container of non-`Copy` values cannot give them back (C).**
   - `take fn into() -> T`, and unwrapping your own `enum Cell<T>` or an `Option<T>` with `match`, are all NX0210.
   - Rulings 12 and 13 should fix this. Returning a borrowed element stays uncovered (ruling 21).

6. **Generic code cannot use `==` or `+` on a `T` (C).**
   - `find` needs `T: Ordered` and two `<` tests. No interface can express "same type", because `Self` is not accepted.
   - Ruling 15 adds `Self`. I found no accepted ruling that gives user generics `==`; the map proposal describes `Key` as `==` plus hashing (map.md:142).

7. **`impl` works as a package-wide extension method (C).**
   - An `impl` of an empty interface can add any method to `u64`. Another module can call it without importing anything (P2).
   - Ruling 31 cut extension methods, so this looks unintended.
   - Two modules adding the same method name to one type collide (NX0303, P3). There is no qualified call to separate them.

## Where the documents and compiler disagree

| Topic | Documents | Compiler |
|---|---|---|
| `impl` targets | `File`, `str`, `String`, plain struct or enum (generics.md:289, reference.md:2383, contracts.md:88). The same page paragraph also says "any type" | Also accepts `u32`, `u64`, `bool` and `f64`; unit tests use `impl ... for u8` |
| `impl I for str` | Listed as a target | Accepted, but a `str` can never be passed to a generic (NX0602), so the conformance only adds a method |
| `enum E: I { ... }` | Shown as a normal form | Works only for an interface with no methods, or with the trick in finding 2 |
| Argument order | generics.md:38 says only "in the order written"; reference.md:2382 records the gap | Confirmed: `boxes(Box { v: .some(x) }, Box { v: none_of() })` is NX0405, and the reverse order passes |
| ADR 0014:118 gap, `opts(Option.some([1]), mk([x]))` | NX0401 | Accepted with the signatures I guessed; the entry may be out of date |
| Code generation | contracts.md:42 says there is no code generator yet | Stale since slice 10; still true for generics |

**ADR status.** NX0606 is attributed to ADR 0022, which is only proposed. Accepted ruling 32 covers exact generic instances. ADR 0021:115 leaves arrays and built-in types with arguments open, so that part of the rule has no accepted record. ADR 0022:13 does mark it as answered by the owner.

**No disagreement.** All 23 checkable examples on the generics page and all 8 on the constraints page behaved as labelled. The three "decided, not implemented" examples fail, as expected.

## Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | Pass, checker level only | C: rejected double `take`, move while viewed, `edit` through `read`, aliased `edit` arguments, hidden view arguments and a conformance with a different origin |
| Cleanup | **Unknown** | No generic code is lowered, so cleanup of a `T` cannot be observed. Move checking works |
| Visible cost | Pass | C: an interface cannot be a value type, so there is no hidden dynamic dispatch. `--emit=instances` lists instances. Code size is not shown |
| No mandatory runtime | Pass | S: static specialization planned (Nex.md:354) |
| Frontend independence | Pass | C: this binary has no LLVM backend and checks everything |

The unknown cleanup gate alone rules out Keep.

## Core questions

1. **Need (S, J).** Reusable containers and algorithms. The first goal, a record decoder callable from C, barely needs user generics; built-in generic types alone would do.
2. **Reading (C, J).** Good. Modes, `throws` and constraints are in the signature. The hidden `Result` condition is the exception.
3. **Writing (C).** The common case is light, as in `min<T: Ordered + Copy>`. Awkward cases need phantom parameters, wrapper structs or argument reordering.
4. **Diagnostics (C).** Precise and well placed. NX0603 says exactly what differs. NX0601 does not suggest declaring `: Area` when the methods already match. NX0405 "nothing fixes `T`" offers no fix.
5. **Cost.** Unknown. There is no code size, runtime or compile-time figure for generic code. ADR 0014:134 records only checker stress tests.
6. **Interaction (C).** Ownership, `throws` and origins work well through constraints. Views, enums and multiple interfaces do not.
7. **Change (C).** A private body edit can break callers (P1). Adding a method to a type can collide with another module's `impl` (NX0303).
8. **Rejected programs (C).** Findings 1, 2, 4, 5 and 6, plus any generic over `str` or `View`.
9. **Rejection test.** See the end.

## Feature-specific questions

- **Is a body fully checked without being used?** Yes (C). An uncalled generic with a bad member is rejected.
- **Is conformance unique and predictable?** Within a package, yes (C): a second `impl` of the same interface is NX0303. Across packages it is undefined; ruling 37's "declared elsewhere" is an open point (ADR 0021:119).
- **How much code does a generic duplicate?** Unknown. The only control is the 10,000-instance limit, which works (C) but is reported only when nothing else fails.
- **Does the duty to handle a `Result` survive generics?** Partly (C). Direct drops are caught. Storing counts as handling, so `let s = Slot { v: a.close() }` loses the error silently. A non-generic struct does the same, so this belongs to the errors evaluation too.

## Scores

| Criterion | Weight | Score | Reason |
|---|---|---|---|
| Need | 3 | 3 | Needed for collections, not for the first goal |
| Clarity for the reader | 3 | 4 | Signature tells nearly everything |
| Cost | 2 | unknown | No generated code |
| Interaction | 2 | 2 | Findings 1, 2, 3 and 7 |
| Ease of use and diagnostics | 2 | 3 | Good messages, no explicit type arguments |
| Expressiveness | 1 | 2 | No `Self`, `==` or generic interfaces |

**Total: 33 / 11 = 3.0**, with 2 of 13 weight points unknown.

## Alternatives (all language claims unchecked)

| Alternative | Compared with Nex |
|---|---|
| Built-in generics only | Simplest, and enough for the decoder. No user containers or algorithms |
| Rust traits | Closest model. Adds generic traits, associated types, blanket impls, explicit type arguments and qualified calls, at the cost of more rules |
| C++ templates and concepts | More expressive; template bodies are not fully checked against their concepts |
| Swift protocols | Declared conformance with `Self` and associated types; may share code between types |
| Go interfaces | Structural conformance, so less ceremony but accidental matches |
| Zig `comptime` | Very flexible; errors appear when a function is instantiated |

## Top risks and the rejection test

**Risks:**
- Libraries get built on body-dependent `Result` rules before `Discard` lands.
- Ruling 37 lands without an answer for enums.
- Collections become compiler built-ins because user code cannot express them.

**What would change the verdict:**
- **To Keep:** rulings 15, 24, 35 and 36 implemented, enums and static-only generics settled, and cleanup of generic instances shown in built code.
- **To Reject or redesign:** a user-written `Vec`-like type and a sorted map still need compiler special cases after those rulings, or slice 13 measurements show code growth that specialization cannot justify.

**Suggested order:** ruling 24, then 35 (including enums), then `Self` and equality, then type arguments for static-only generics.

## Questions for the owner

1. How does a local enum get methods or conform to an interface after ruling 37?
2. Does ruling 35 cover enums as well as structs?
3. Should an `impl` be allowed to add methods the interface does not name?
4. Are scalars meant to be `impl` targets?
5. Should a type parameter that appears in neither the parameters nor the result be an error at the declaration, or should calls accept type arguments?
6. Will `Key` be usable as a constraint in user code, and does it give `==`?
7. Will ADR 0022 be accepted, so that NX0606 for arrays and built-in types has a binding record?

## Probe programs

All are under `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\generics` (single files in `p`, packages in `x`).

**P1, a private body edit breaks a caller** (`x\x1r1` passes, `x\x1r2` is NX0501 in `app.nex`)
```nex
// app.nex, identical in both
import std.fs.{File}
import util
fn f(take a: File) { util.log(a.close()) }

// util.nex, revision 1
pub fn log<T>(take value: T) { _ = value }

// util.nex, revision 2: same public signature
pub fn log<T>(take value: T) { helper(value) }
fn helper<T>(take value: T) { }
```

**P2, an extension method through an empty interface** (`x\x8`, accepted)
```nex
// a.nex
interface Marker { }
impl Marker for u64 { pub fn double() -> u64 { return self + self } }
// b.nex, no import
pub fn f(y: u64) -> u64 { return y.double() }
```

**P3, unrelated interfaces collide** (`x\x2`, NX0303 in `b.nex`; `Rect` is declared in `shape.nex`)
```nex
// a.nex
import shape.{Rect}
pub interface Area { fn size() -> u32 }
impl Area for Rect { pub fn size() -> u32 { return w } }
// b.nex
import shape.{Rect}
pub interface Bytes { fn size() -> u64 }
impl Bytes for Rect { pub fn size() -> u64 { return 4 } }
```

**P4, a generic enum cannot conform** (`p\e05`, NX0603; `p\e03`, `impl A for E`, is NX0401)
```nex
interface A { fn m() -> u32 }
enum E<T>: A { a, b(T) }
```

**P5, a generic struct cannot add a second interface** (`p\a07`, NX0102; `impl B for S` in `p\a06` is NX0401)
```nex
interface A { fn a() -> u32 }
interface B { fn b() -> u32 }
struct S<T>: A { x: T, n: u32,
  fn a() -> u32 { return n }
  fn b() -> u32 { return n }
}
impl<T> B for S<T> { }
```

**P6, a lost error** (`p\g01`, accepted)
```nex
import std.fs.{File, IoError}
struct Slot<T> { v: T }
fn save(take a: File) { let s = Slot { v: a.close() } }
```

Other files: static-only generic `p\b27` and `p\h01`; values that cannot be moved out `p\b04`, `p\b05`, `p\b07`; missing `==` `p\a12`; scalar `impl` `p\c03`; `str` conformance `p\c04`; argument order `p\c01` and `p\c02`.
