# Evaluation: modules

## 1. Feature, date, commit

- **Feature:** modules, meaning packages, module paths, imports, `pub`, cycles, interfaces and the effect of a change in one module on others.
- **Date and commit:** 29 December 2026, `a0de373`. ADRs 0035 to 0039 were read from the uncommitted working tree.
- **Method:** documents read as listed in the task, plus about 60 small packages run through `build/clang-cl-release/tools/nex/nex.exe check`. Nothing was built with `nex build` and no time was measured. Reports in `docs/reviews/evaluations` were not read.
- **Status of the rules:** the main record, ADR 0011, is still **Proposed** (line 3), and most of the reference's module text is **Draft**. ADR 0021 (rulings 2, 10, 27, 29, 35, 37, 39) and ADR 0037 are accepted.

**What would change the verdict (set out for this report):**
- To *Keep*: a caller's result follows from what it imports and the printed interface.
- To *Reject*: privacy can be bypassed, or an import runs code.

## 2. Verdict

**Revise.** The core (file = module, explicit imports, private by default, no initialization) is sound and works. The module boundary leaks in three ways that should be closed before package dependencies and caching:
1. public signatures may expose private types;
2. `impl` methods arrive from modules the caller never imported;
3. the printed interface omits facts that decide whether callers compile.

## 3. Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | Pass | Checked: private fields, methods and functions of another file are NX0302, including in struct literals. Caveat: a future cache keyed on today's interface or import graph could keep a stale "accepted" (section 4, question 7). No cache exists today (`architecture.md:237`) |
| Cleanup | Pass | Specified: modules hold only items, importing runs no initialization, and module-level values are `const` only (ruling 35). There is no module-level resource to release |
| Visible cost | Pass | Specified: an import does no work |
| No mandatory runtime | Pass | Specified: nothing is registered or run at load |
| Frontend independence | Pass | Checked: every probe ran on the `clang-cl-release` checker. The LLVM backend has its own preset, `clang-cl-native` |

## 4. Answers

### Core questions

**1. Need.** (Specified) The first use case is a decoder that works across module boundaries (`Nex.md:23`). Doing without modules means one file per program or textual inclusion. The simplest alternative is "file = module, everything visible", which loses the private fields that safe wrappers need.

**2. Reading.** Mostly good.
- (Checked) Imports are explicit, wildcards are NX0102, and two imports binding one name are NX0303. A reader can find where every *bare name* comes from.
- (Checked) That fails for *methods*. This is accepted although `main` never imports `zextra`:

```nex
// src/shape.nex
pub struct Shape { pub w: u32 }
pub fn make() -> Shape { return Shape { w: 3 } }
// src/zextra.nex
import shape.{Shape}
pub interface Area { fn area() -> u32 }
impl Area for Shape { pub fn area() -> u32 { return self.w } }
// src/main.nex
import shape
fn main() {
    let s = shape.make()
    print(s.area())          // accepted
}
```

Without `zextra.nex`, `main.nex` fails: NX0301 "`Shape` has no member `area`". It also works on built-in types: `impl Twice for u32` in `ext.nex` makes `n.twice()` valid in a `main.nex` with no imports at all. This is specified (ADR 0011, decision 5), but it sits badly with ruling 31, which cut extension methods.

**3. Writing.**
- (Checked) The common case is light: `import a.{f}`, `import a.util as ua`, `pub import version.{version}`.
- (Checked) Awkward cases:
  - A sibling needs its full path. In `src/net/b.nex`, `import a` is NX0301; write `import net.a`.
  - `import network` does not reach `network.http` (NX0301). Import `network.http` itself.
  - A module re-exported by `api` is reached as `api.http.get()` or `import api.{http}`, but not `import api.http`.
- (Specified) A type's fields and methods are private to one file or fully `pub` (ruling 10). A type whose implementation spans two files must therefore publish the shared fields. Once `lib.nex` exports the type, those fields are public to other packages too.

**4. Diagnostics.** (Checked) Mostly clear. Cycles name the whole ring (`lib -> decode -> lib`) and NX0302 usually points at the private declaration. Weak spots:
- A private enum's case gives only "`x` is private", with no declaration and no mention that the *enum* is private (`compiler/analysis/aggregates.cpp:195`).
- `import record` for `records`, and `records.{paylod}`, get no spelling suggestion. An undeclared `File` gets no import hint (proposal #40, not built).
- An unused import is silent.
- One file added elsewhere can put the error in an untouched file. With `impl Area for Shape` in `m1.nex`, adding `a0.nex` with another `impl` that defines `area` reports NX0303 in `m1.nex`, because the later module path is blamed.

**5. Cost.**
- Runtime and value size: none expected (Specified).
- Check time, warm rebuild time and binary size: **unknown**. The goal of a warm check under one second on 10,000 lines (`Nex.md:557`) is unmeasured, and every run rechecks the whole package.

**6. Interaction.**
- *Errors.* (Checked) An error type is the same type however it is spelled, but it must be nameable. If `dec` imports `Bad` without `pub`, `throws(dec.Bad)` is NX0302. The caller must import `errors` or `dec` must re-export it.
- *Conformance.* (Specified) ADR 0037 settles which package may write an `impl`. It leaves open two packages adding methods of the same name to a type. With methods visible without an import, that clash would have no local fix.
- *Field names.* Ruling 2 is not built. (Checked) A field `version` beside `import version` is accepted today. (Judgment) Once built, adding an import to a file can break methods in that file. Adding a prelude name can break a bare field of that name in any package; ADR 0036 adds `replace`.
- *C.* (Checked) Two modules that each declare `@export(C) pub fn size` pass `nex check`. The reference (line 249) asks for a separate diagnostic before linking.

**7. Change.** This is the weakest area. In each pair below the public line printed by `--emit=interface` is identical, yet callers differ.

| Edit in the supplier | Printed interface | Caller | Already decided? |
|---|---|---|---|
| `pub const size: usize` from 4 to 8 | `pub const size: usize` | `let a: [u8; c.size] = [1, 2, 3, 4]` becomes NX0401 | No |
| Private field `b: u32 = 3` loses its default | `pub struct S` / `pub a: u32` | `c.S { a: 1 }` becomes NX0407 for a field the caller cannot name | No |
| Body of generic `choose` drops its arguments | `pub fn choose<T>(take a: T, take b: T) -> u32` | `g.choose(File.open("a"), File.open("b"))` becomes NX0501 | Yes: `Discard`, ruling 24 |
| `impl` removed from a module nobody imports | Changes only in that module | `s.area()` becomes NX0301 | No |

Notes on the table:
- (Checked) `--emit=deps` for the `Shape` program prints `main -> shape` and no edge to `zextra`. The same gap appears when a constraint is satisfied by an `impl` in an unimported module. An invalidation scheme built on these edges would miss the change.
- (Checked) Adding the private field `pad: [u8; 2] = [0, 0]` to a struct makes `pub fn name() -> str { return "kind" }` borrow the receiver, and a caller that then edits the value gets NX0201. The interface does show this one (`from self`). ADR 0038 fixes it.
- (Specified) `--emit=interface` omits attributes (ADR 0011, decision 10). Once `@derive(Copy)`, `Ordered` and `Key` exist, they decide whether callers compile, so they must be included.
- (Specified) The planned edit tests (`backlog.md:132-141`) cover constant changes, but have no row for adding or removing an `impl` in an unimported module.
- Good news (Checked): adding a `pub` function to a module cannot capture a name in its importers, since there are no wildcards.

**8. Rejected programs.** (Checked)
- *Mutually dependent types in two files* are NX0304, even when only a function signature closes the ring. Workaround: one file, or a third module.
- *Test fixtures.* `parse.nex` imports `fixtures` only for its `test` block, and `fixtures` imports `parse.{Doc}`: NX0304. A test-only import counts as a real edge. Workaround: build the fixture in the same file. `tests/` files will help but see only the public API (ruling 39).
- *The same item by two routes* (`import a.{f}` and `import b.{f}`, where `b` re-exports it) is NX0303, although both name one declaration. Workaround: drop one.

**9. Rejection test.** See section 7.

### Feature-specific questions

**A. Can a public signature expose something its caller cannot name?** Yes. (Checked) This module is accepted with no diagnostic:

```nex
// src/a.nex
struct Hidden { pub n: u32 }
enum Bad { x }
pub fn make() -> Hidden { return Hidden { n: 1 } }
pub fn fail() -> u32 throws(Bad) { throw .x }
```

- From `main`, `let h = a.make()`, `h.n` and `a.use_it(h)` work.
- `fn show(h: a.Hidden)` is NX0302, so the caller cannot move that code into a helper.
- A function declaring `throws(a.Bad)` is NX0302, and matching the error's cases is NX0302. The caller can only discard it, as in `a.load() catch 0`.
- The interface prints `-> a.Hidden` and `throws(a.Bad)` but never describes either type.
- Private types in public fields, enum payloads and interface signatures are accepted too.
- The reference covers *privately imported* types (line 559). I found no rule for *privately declared* ones.
- `pub type Shown = Hidden` makes the type nameable, so a deliberate opaque type stays possible.

**B. Is the library-plus-program layout supported?** The documents disagree. `Nex.md:507-508` shows `lib.nex` and an optional `main.nex` in one `src/`. `contracts.md:94` makes a `main` in a package with `lib.nex` NX1003, reported only by `nex build` (`compiler/lower/entry.cpp`). (Checked) `nex check` accepts that layout and also a package with two `main` functions, so both problems surface only at build.

**C. Can packages be used yet?** No. (Checked) `[dependencies]` in `nex.toml` is NX0003, and a package cannot import itself by its manifest name. So `lib.nex` as the only door, dependency NX0305 and ADR 0037 are Specified only.

**D. Does behaviour depend on the file system?** Little seen. (Checked) `import Http` with `http.nex` is NX0301 on Windows, so case is respected. `my-mod.nex` and `type.nex` are NX0306 rather than silently skipped. Not tested on Linux. Linked directories are still skipped silently (ruling 39 will warn).

## 5. Scores

| Criterion | Weight | Score | Reason |
|---|---|---|---|
| Need | 3 | 4 | Required by the first use case |
| Clarity for the reader | 3 | 4 | Names are traceable; `impl` methods are not |
| Cost | 2 | unknown | Nothing measured, no cache exists |
| Interaction with the language | 2 | 2 | Leaky signatures, incomplete interface, missing dependency edges |
| Ease of use and diagnostics | 2 | 4 | Light syntax, good messages, few hints |
| Expressiveness | 1 | 3 | Cycles and two-level visibility have workable but real costs |

**Total: 3.5 of 5** (39 / 11), with Cost (2 points) unknown.

## 6. Alternatives compared

| Alternative | Better than Nex | Worse than Nex |
|---|---|---|
| One file, no modules | Nothing to learn | No privacy, no reuse |
| **Rust**: module tree, `pub(crate)`, `pub(in path)` | Intermediate visibility; child modules see private items of their ancestors; the `private_interfaces` lint reports question A | More visibility forms; modules are declared separately from files (not checked) |
| **Go**: a package is a set of files sharing declarations | A type can span files without publishing its fields | No privacy between files of one package. Import cycles are illegal, as in Nex; an unused import is an error |
| **C++23** modules with partitions | Partitions share unexported declarations inside one module | More kinds of unit; re-export works on whole modules or partitions |

Checked against documentation: Rust visibility and the lint, Go's file and package scope, cycles and unused imports, C++ partitions and re-export (cppreference). "Not checked" is marked above.

**Recommended changes, smallest first** (Judgment)
1. Reject a private type in a `pub` signature, field, payload or interface, with a new code. The fix is `pub`, or a `pub type` alias for an opaque type. No cost to correct callers, and easier now than after packages exist.
2. Decide how `impl` methods become visible. Either require the interface to be imported for a dot call, or keep today's rule and record the providing module as a dependency edge. The first also limits the open same-name clash of ADR 0037.
3. Define the *checked interface* separately from the printed text: constant values, which fields have defaults, whether hidden required fields exist, derives, `from` clauses and `impl`s. Hash that.
4. Resolve `lib.nex` plus `main`, and report NX1003 in `nex check` where possible.
5. Leave package-level visibility deferred, but collect cases where a field became `pub` only for a sibling file.

## 7. Top risks and rejection test

**Risks**
1. **Stale results once caching lands.** Import edges and the printed interface both miss facts that change a caller's verdict.
2. **Lock-in of leaked private types.** Forbidding them after libraries exist would break programs.
3. **Method clashes between packages** that neither user can fix.
4. **Over-publishing.** With only file-private and `pub`, internals become API, or files grow large.

**Rejection test.** Redesign the boundary if any of these holds:
- on a real package of 20 or more modules, over 10% of `pub` fields and methods are used only by sibling files;
- the INC2 edit replay finds a stale result that cannot be fixed by adding facts to the interface;
- import cycles force unrelated types into one file more than occasionally.

The file = module rule itself should be reconsidered only on the first or third.

## 8. Open questions for the owner

1. Should ADR 0011 be accepted? It holds most module rules and is still Proposed.
2. Is a private type in a public signature an error, a warning or allowed?
3. Must an interface be imported before its methods can be called with a dot?
4. May one package hold both `lib.nex` and `main.nex`, as `Nex.md` shows?
5. Should imports used only by `test` blocks count towards cycles?
6. Should two imports of the *same* declaration be accepted?
7. Should an unused import be reported, given that the contract may not have warnings (ADR 0021, open points)?

**Documentation to correct:** `docs/site/modules.html` says building an executable "does not exist yet", but `nex build` exists. The reference still offers a manifest alias as the fix under "Modules", although ruling 29 says it is not available.

**Probes:** `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\modules`, one folder per package. The repository was not edited.
