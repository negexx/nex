# Lower-friction designs for ADR 0041 and ADR 0038

I edited nothing in the repository and built nothing. "Probed" means today's `nex check`, on packages in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\friction`. Neither record is implemented, so statements about the new rules come from their text.

| ADR | Recommendation | Better than the current rule? |
|---|---|---|
| 0041 | No import needed inside a package. Require the interface only for a method that another package adds to a type it does not own | **Yes, clearly** |
| 0038 | Keep `from static`, but do not count a receiver of a small `Copy` type as an origin. Also close a gap I found | **Yes**, a smaller gain. Build it after `@derive(Copy)` |

---

## ADR 0041: methods from `impl`

**Why the current rule is the wrong trade**
- **The friction is real.** Probed (`cyc`): `shape.nex` calls `s.area()`, which `zextra.nex` adds, and this is accepted. Adding the import the record requires gives NX0304 (`cyc_import`).
- **The import was not needed for safety.** Adding an `impl` elsewhere cannot silently change an accepted call:
  - A second method of the same name is NX0303 (`clash`).
  - A bare name never finds a method (`bare`; ADR 0011, decision 4).
  - So recorded edges plus the whole-package duplicate check protect the cache.
- **The import only helps where the reader cannot search the source.** That means across packages, where two dependencies could also add the same method name.

**Replace the paragraph "Methods from `impl` need the interface" with:**

> **Methods from `impl`.** A method added by `impl I for T` can be called without importing `I` when the `impl` is in the calling file's own package or in the package that declares `T`. When it is in any other package, `I` must be in scope: an import binds it or its module, under any name or through a re-export. Otherwise NX0301, naming the interface to import. This covers instance and static calls and every method in the `impl` body. Private methods stay private to their file. Whether a type satisfies a constraint never depends on imports. Within a package, two methods of one name on a type stay NX0303.
>
> **Recorded dependencies.** A module depends on every module whose `impl` it relies on, for a method call or for a constraint. `--emit=deps` prints these edges apart from the imports. They are not imports: they may form a cycle, and NX0304 ignores them.

**Other edits in 0041**
- **Header:** "Amends ADR 0011: decision 5 (`impl` methods from other packages) and D1 (the edges of `--emit=deps`)".
- **Reasons, second bullet:** "Within a package, the interface output and a search for `impl` show where a method comes from. Across packages, the imports do."
- **Alternatives:** replace the "visible everywhere" bullet with these two:
  - "**Require the import everywhere:** provenance in every file, but extra imports, and interfaces moved only to avoid cycles."
  - "**Visible everywhere, across packages too:** a dependency could add methods that no import shows, and a name clash would have no local fix."
- **Consequences:** drop "and those that call an `impl` method without its interface in scope". Delete the bullet on a type's own module and cycles.
- **ADR 0011:** correct its amendment note and the parenthesis in decision 5.

```nex
// src/shape.nex, no import of zextra
pub struct Shape { pub w: u32 }
pub fn twice(s: Shape) -> u32 { return s.area() + s.area() }   // accepted

// src/zextra.nex
import shape.{Shape}
pub interface Area { fn area() -> u32 }
impl Area for Shape { pub fn area() -> u32 { return self.w } }
```
`--emit=deps` today prints only `shape` here. It would also show that `shape` relies on `zextra`.

**What it gives up**
- Inside a package, the import list does not show which file adds a method. A reader needs search, an editor, or a new per-type method list in `--emit=interface`.
- Moving a file into another package can start to require an import.

**What still breaks today:** nothing from this rule, because packages cannot depend on each other yet. NX0307 (private types in public signatures) still rejects some programs. I would keep it.

**Other languages**

| Language | Rule |
|---|---|
| Swift | The closest match. [SE-0444](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0444-member-import-visibility.md) (Swift 6.1, opt-in) requires an import for members from another module and none inside your own. A Swift module is roughly a Nex package. Its motivation is the same cross-module ambiguity |
| Rust | The trait must be in scope even inside one crate. Modules of a crate may import each other in a cycle, so it never hits the Nex cycle problem |
| Go | Methods can only be declared in the type's own package |
| Zig | No extension methods |

**The owner's preference** (visible everywhere, only record the dependency) equals this design for every program that can be written today. The one addition is the cross-package clause. Adding it later would break programs; relaxing it later would not.

**Still open** (ADR 0037 already lists it): two packages adding one method name to a type. This rule keeps a local fix possible but does not decide the clash.

---

## ADR 0038: receivers

**The current rule has a gap as well as friction.** Take `fn label(k: Kind) -> str { return k.name() }` with a payload-free enum.
- Today it is accepted (`wrap_enum`).
- Under 0038 as written, `k.name()` borrows `k`. That should give NX0205, or NX0202 when `k` is a local. The same shape with a private array field gives exactly those codes today (`wrap_array`).
- The author of `label` could not fix it: `from k` is NX0206, because `Kind` holds no storage. Only `name` itself could, by writing `from static`.

**The idea.** A `Copy` type can never contain an array, `Buffer` or `String` (reference, "Copy types"). So a method on one has nothing of its own to lend. `Copy` is a visible fact: `@derive(Copy)` on the type, or an enum without payloads. Adding a private array field to such a struct is an error at the struct, not a silent change for callers. That keeps the protection 0038 was written for.

**Replace the "Receivers" paragraph with:**

> **Receivers.** A *plain value* type is a number, `bool`, or a `Copy` struct or enum that is not a view struct and holds neither a view nor a type parameter by value. Such a type cannot contain storage.
>
> With no `from` clause, a `read` or `edit` receiver counts as a possible origin unless its type is a plain value. The receiver of an interface method always counts. Whether a private field holds storage makes no difference. `from` may name `self`, or a `read` or `edit` parameter, unless its type is a plain value. The caller's result borrows the argument at the origin, unless that argument's type is a plain value.
>
> So a method on a plain value that returns a literal borrows nothing and needs no clause. On any other type it borrows the receiver unless it says `from static`.
>
> **Help.** When a borrow error comes from a call whose body returns only static data, the help suggests `from static` on that function. The body affects only this text, never what is accepted.

**Replace the last sentence of "Conformance" with:**

> Where the interface says `from static`, the implementation says it too or has no origin.

**Other edits**
- **Reasons, first bullet:** "What a method borrows follows from its signature and from whether its type is declared `Copy`, never from a private field."
- **Consequences, first bullet:** limit both breakages to receivers that are not plain values, and add "Built after `@derive(Copy)` (ruling 16)".
- **Consequences, amendments:** `from` may name a parameter without storage, unless it is a plain value. ADR 0023's row "The caller's side (3b)" is replaced for parameters too, not only receivers.
- **Interface output:** print `from static` on a view-returning signature with no origin.
- **ADR 0039:** its consequence that every enum method returning a literal needs `from static` then holds only for enums that are not `Copy`.

```nex
pub enum Kind {
    text, binary,
    pub fn name() -> str { return "kind" }                 // borrows nothing
}

@derive(Copy)
pub struct Version {
    major: u32,
    pub fn label() -> str { return "version" }             // borrows nothing
}

pub struct Packet {
    bytes: Buffer<u8>,
    pub fn body() -> View<u8> { return bytes[1..] }        // borrows self
    pub fn family() -> str from static { return "packet" } // must say so
}
```

**What it gives up**
- The signature alone is no longer enough. A reader must also see whether the type is `Copy`.
- Removing `@derive(Copy)`, or adding a payload to a payload-free enum, makes these methods borrow. Both are public changes that can already break callers.
- It depends on payload-free enums staying `Copy`, which ADR 0039 leaves open.

**What compiles today and still breaks**
- A method returning a literal on a type that is not `Copy` and has no storage, if the caller then edits, moves or outlives the value (`struct_static`). Fix: `@derive(Copy)` or `from static`.
- On such a type, a method with a view parameter and a view result, such as a parser's `edit fn rest(input: View<u8>) -> View<u8>` (`cursor`). It becomes NX0206 at the method. Fix: `from input`.
- Payload enums such as `DecodeError { short, bad_tag(u8) }`, until they get `@derive(Copy)`.

These no longer break: methods on payload-free enums, wrappers like `label`, and view-parameter methods on `Copy` types. `@derive` is still NX0301 today. If 0038 shipped first, only enums and scalars would benefit.

**Other languages**

| Language | Rule |
|---|---|
| Rust | Same as 0038 as written: `fn name(&self) -> &str` borrows `self` even for a literal, and the fix is `&'static str`. Clippy has an opt-in lint for this, [`unnecessary_literal_bound`](https://github.com/rust-lang/rust-clippy/blob/master/clippy_lints/src/unnecessary_literal_bound.rs) |
| Swift | A [lifetime-dependency pitch](https://forums.swift.org/t/pitch-2-lifetime-dependencies-for-non-escapable-values/78821) treats a scoped dependency on a trivially copyable type as an error, which is the same idea. I saw this only in search results, and it is a pitch, not a settled rule |
| Go, Zig | Go relies on its garbage collector. Zig does not check |

**Options I rejected**
- **Infer static from the body:** a body edit would change what callers may do.
- **Require `from self` when only private fields hold storage:** this hits the most common case, `Packet.body()`.
- **Return to today's rule:** a private array field breaks callers again (`struct_array`, NX0201).

**Is keeping 0038 better?** It is simpler and has Rust's precedent, so it is defensible. Even if the owner keeps it, two parts should still be adopted: letting `from` name a parameter without storage, since wrappers otherwise cannot be written, and the help text.

**Confidence:** I reasoned about soundness from the text and `compiler/analysis/copy_types.cpp`. It rests on no `Copy` type ever containing an array or an owner. If fixed arrays become `Copy` later, this rule must be revisited, and the ADR should say so under "Revisit".
