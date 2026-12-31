# Review of ADRs 0035 (error conversion), 0037, 0039, 0041, 0021

I read the ADRs, `docs/reference.md`, `Nex.md`, `docs/contracts.md`, the evaluations, and `origin/main` with `git show`. "Probed" means I ran the 28 December `nex.exe check`. Probes are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\review-other`. The repository was not edited and nothing was built. The accepted rules are not implemented, so claims about their future behaviour come from reading.

| ADR | Verdict |
|---|---|
| 0035 error conversion | **needs a change** (C paragraph, number, two rule holes). The design is sound |
| 0037 coherence | **needs a change** (small: settle "elsewhere", make the premise a rule) |
| 0039 enum methods, leaving arms | **needs a change** (small wording gaps) |
| 0041 module boundaries | **needs a change** (the most work: its lists are incomplete and its main promise is false as written) |
| 0021 rulings | **needs a change** (stale record; the rulings can stand) |

None needs to be reconsidered.

---

## A. Errors, most severe first

**A1. ADR 0041: the "checked interface" list is incomplete, so "A cache built on the checked interface cannot keep a stale acceptance" is false.**
At fault: "It holds the signatures and `from` clauses, the values of `pub const`, which fields have defaults, …".
- Probed (`elig`, `elig2`). Module `p` has `pub struct P { bytes: [u8; 2] = [1, 2]  pub fn name() -> str {…} }`. Module `main` has `fn g(q: P) -> str from q { return q.name() }`, which is accepted. Changing only the private field to `bytes: u8 = 1` gives NX0206 in `main`. No item in the list covers this. ADR 0038 fixes receivers only.
- Other facts missing from the list:
  - A private field of a `@must_finish` type gives the outer struct the duty (0042: "A value that contains such a value has the same duty"). That is not an attribute on the outer type.
  - Whether a type has a `drop` block. That blocks field moves and `Copy` (ruling 17).
  - The `view struct` mark (0045).
  - Names and defaults of optional parameters (ruling 46).
  - Generic bodies, until `Discard` exists. Probed (`gen`): a caller gets NX0501 because of the callee's body.
- Duplicate members are also missed by "depends on every module whose `impl` it relies on". Probed (`conflict`): two unrelated modules each adding `show` to `Shape` give NX0303 in `m1`, although neither depends on the other.
- **Fix:** "It holds every fact that a rule lets a caller depend on. Today these are: … (the present list), whether a type contains borrowable storage, has a `drop` block, must be finished or is a `view struct`, and the names and defaults of optional parameters. Until ruling 24 is built it also holds what a generic body requires of its type arguments. Duplicate members and conformances are checked over the whole package, not per dependency. A new rule that reads another module must add its fact here."

**A2. ADR 0035: the C boundary paragraph contradicts the accepted C exports ADR on `origin/main`.**
At fault: "Unchanged. `throws` does not cross it, and an exported function maps errors to status codes it chooses."
- `origin/main:docs/decisions/0035-c-exports.md` says: "With `throws` the function returns `int32_t`", with status "1 to n | The error case of index status - 1". `Nex.md` there exports `… -> usize throws(DecodeError)`. So `throws` does cross, and the compiler picks the codes.
- That ADR also requires "an enum without payloads" (otherwise NX1001). Every `from` case has a payload, so an exported function can never use this conversion. It still needs a `catch` for each error type.
- **Fix:** "An exported function's `throws` enum has no payloads ([C exports](…)), so it can have no `from` case. An exported wrapper catches a nested error and throws a payload-free case. The conversion works in the functions it calls."

**A3. Two accepted ADRs are numbered 0035.**
- `origin/main` has merged `0035-c-exports.md` and links to it from `Nex.md`, `docs/reference.md`, `docs/contracts.md`, the backlog and the roadmap. The local one is uncommitted.
- **Fix:** renumber the local one. 0040 is taken on `claude/refactor-slice-8-ownership-18ed7f`. 0044 and 0047 are free on every local and remote branch I can see. Outside the file itself, "0035" appears only in `docs/reviews/evaluations/*`.

**A4. ADR 0041: requiring the interface import breaks programs that no import can fix.**
At fault: "Programs that compile today can stop compiling: … those that call an `impl` method without importing its interface."
- Probed (`cyc`): `shape.nex` declares `Shape` and calls `s.area()`. `zextra.nex` imports `shape`, declares `Area` and has `impl Area for Shape`. This is accepted today. Adding the now required `import zextra.{Area}` to `shape.nex` gives NX0304 (`cyc2`).
- **Fix:** add to Consequences: "A type's own module cannot call a method that an `impl` in an importing module adds, since the import would be a cycle. Move the interface to a module that both can import."

**A5. ADR 0041: "declared `pub`" is not the same as "nameable by a caller".**
At fault: "must be nameable by a caller. It is declared `pub`, or its module exports a `pub type` alias".
- Across packages, a `pub` type in a module that `lib.nex` does not re-export cannot be named (`docs/reference.md`, Modules: "External packages cannot navigate directly to an unexposed implementation file"). It still passes this rule, so the reason "A caller can name everything it receives" fails for the callers that matter most.
- The alias escape does not work for interfaces. Probed (`aliasi.nex`): `pub type PubArea = Area` is NX0401, "is an interface, not a value type".
- For a private generic type, aliases take no parameters. Is `G<u16>` nameable when only `pub type T = G<u8>` exists? The ADR does not say.
- **Fix:** "Within a package, nameable means declared `pub`, or, for a struct or enum, that its module exports a `pub type` alias for exactly the type written. An interface must be `pub`. For a package with `lib.nex`, every type in a signature that `lib.nex` exports must also be reachable through `lib.nex`; this check arrives with package dependencies."

**A6. ADR 0041 contradicts ADR 0011 and does not say it amends it.** Both were accepted on 29 December 2026.
- ADR 0011, decision 5: "An import is not needed for a method of an `impl` to count." Decision 10: "In the interface, attributes are not printed."
- **Fix:** add "Amends [ADR 0011](0011-names-and-modules.md), decision 5 (visibility of `impl` methods). The checked interface is separate from the printed form of its decision 10."

**A7. ADR 0035: it names one sentence of `Nex.md` to change, but two others also forbid this.**
- `Nex.md:282`: "Defer … implicit user-defined conversions". `Nex.md:617` (Core): "Keep implicit conversions limited to safe built-in borrows and literal typing." The research report listed both as text that must change; the ADR dropped them.
- **Fix:** name both, plus `docs/reference.md` "Initially require identical error types", and state that a declared `from` case is the one exception.

**A8. ADR 0021: the record is wrong in four places.**
- **"Nothing here is implemented or measured."** False now. Ruling 9, and the cuts of rulings 32 and 36, are implemented (`docs/backlog.md:17`; NX0208 probed for `r32.nex` and `r36.nex`).
- **Ruling 45 is missing.** The table stops at 44 and the text resumes at 46. The audit has "45. The C function pointer type is spelled `CFn(A, B) -> R`". The ADR instead lists "the spelling of `CFn`" as an open point, and row 43 says "for the moment". `docs/proposals/language/closures.md:83` cites ruling 45.
- **Rulings 46 and 47 are misplaced.** They sit under "Readings taken here … The owner can veto these", so two decisions read as vetoable notes.
- **Superseded rows are not marked.** Row 34 is withdrawn by ADR 0042, yet row 34 and its open point stand. Row 30 still cuts named arguments (reversed by 46), and row 14 still says "Float to integer stays rejected" (reversed by 41). The open point on ruling 40 is answered by 0042.
- **Fix:** restore row 45 and drop its open point. Move 46 and 47 into a table. Replace the "Nothing" sentence with "Rulings 9, and the cuts of 32 and 36, are implemented (ADR 0022, 0023)." Add "Replaced by ADR 0042" to row 34, and pointers in rows 14, 30 and 40.

**A9. ADR 0035, minor: the grammar makes one declaration rule unreachable.**
- "A `from` case has exactly one payload" is listed as a rule whose breach is NX0505. The production allows only one type after `from`, so `io(from A, B)` is a syntax error, NX0102.
- **Fix:** delete the bullet and say "More than one payload is a syntax error". Or let the grammar accept a list so that NX0505 can explain it.

---

## B. Gaps

**B1. ADRs 0021 (ruling 37) and 0037: "declared elsewhere" must mean another module.** 0037 says it "does not settle" this, but only one answer works.
- Take type `S` in module `a`, and interface `I` in module `b`, which imports `a`. Writing `struct S: I` needs `a` to import `b`, which is NX0304 (probed, `r37`). If "elsewhere" meant another package, `impl I for S` in `b` would also be banned, leaving no way to conform.
- **Fix (0037):** "In ruling 37, elsewhere means another module. Within a package, `impl` may be written in any module other than the type's own."

**B2. ADR 0037: "Package dependencies have no cycles" is assumed, not decided.** I found no other document that says it; NX0304 covers modules only. The uniqueness argument depends on it.
- **Fix:** "Package dependencies must have no cycles. The dependency design enforces this, and the rule above relies on it."
- Related prerequisite: the C exports ADR says internal `nex$` names "hold no package name". Two packages that both have a module `version` would clash when linked into one program.

**B3. ADR 0041 does not deliver the clash fix it claims.** Its Alternatives reject global visibility because "two packages can clash with no local fix". But ADR 0011's single member namespace still applies, so an invisible method still collides (NX0303). A file that imports both interfaces also has no way to pick one, since ruling 31 cut uniform calls.
- **Fix:** either state that duplicate methods from different interfaces are allowed, and that a dot call seeing both is an error, or remove the claim and list it as undecided (0037 already does).

**B4. ADR 0041: "imports `I`" is ambiguous.**
- With `import shape` only, `shape.Area` can be named (probed, `modimp`, accepted today). Does the method become visible? A re-export, an `as` name, and static calls such as `u32.seven()` are not covered either.
- An `impl` may also hold methods that the interface lacks (probed: `extra.nex`, `ext.nex`). No diagnostic code is given for a missing import.
- **Fix:** "`I` is in scope when the file declares it, or an import binds it or its module, under any name or through a re-export. This covers instance and static calls and every method in the `impl` body. Otherwise NX0301, with help naming the interface to import."

**B5. ADR 0041: positions missing from the NX0307 list.** Probed (`leak.nex`), all accepted today: a `pub` method, a `pub const` of a private type (also inferred), `pub type Boxed = G<Hidden>`, `pub struct S: Priv`, and `pub struct Box<T: Priv>`. The rule also over-reaches: a `pub` field of a private struct would be rejected although no caller sees it.
- **Fix:** "The rule covers `pub` functions, and for a type that callers can name: its `pub` methods and fields, enum cases, conformances and generic constraints. It also covers the type of a `pub const` and the type arguments of a `pub type` alias."

**B6. ADR 0035: no rule for an operand error type that is not yet known.**
- Probed (`inf.nex`): `return fail(.none)?` in a function that `throws(E1)` compiles today, because `?` itself fixes `E` to `E1`. The ADR's three steps assume that `F` is known. If the lookup runs first, this program could break or depend on checking order, which ruling 36 forbids.
- **Fix:** "`F` is what the operand's own arguments fix. If they do not fix it, `F` is taken to be `E`, as today. No `from` case is searched for an unknown `F`."

**B7. ADR 0035 with 0043: closures are not covered.** `?` inside a closure leaves the closure, whose error type may itself be a type parameter being inferred, as in `op: fn() -> R throws(E)`. Two `?` of different types would then depend on order.
- **Fix, in either ADR:** "Inside a closure, `E` is the error type of the parameter that receives it. If that is still being inferred, `?` does not convert."

**B8. ADR 0039: leaving arms omit `break` and `continue`.** The rule says "because it returns or throws on every path". Ruling 3 adds `break` and `continue`, and `.none => { continue }` inside a loop is a very common shape.
- **Fix:** "… because every path returns, throws, or leaves an enclosing loop by `break` or `continue`". Say that the `catch` rule changes the same way.

**B9. ADR 0039: "a `match` in which every arm leaves" is listed as undecided, but it already works.** Probed (`leave1.nex`, `leave2.nex`): as a statement it is accepted, and `let n = match e { … }` with only leaving arms is accepted with type `void`. If such arms "add no type", the statement form has no type at all.
- **Fix:** "If every arm leaves, the `match` has type `void`, as today."

**B10. ADR 0039: enums and several interfaces.** Ruling 35 says "a *struct* may declare several interfaces". Under 0039 and ruling 37, the declaration is a local enum's only place in its own module to conform.
- **Fix:** "states its interfaces in the declaration (`enum E: A + B`), as ruling 35 allows for structs".

**B11. ADR 0039 gives no grammar production, and 0035 rewrites `enum_case` separately.**
- **Fix:** add one, for example `enum_body = "{" [ enum_case { list_sep enum_case } { list_sep { attribute [ NL ] } method_decl } [ list_sep ] ] "}"`. State that `.name` still means a case, never a `static fn`.

**B12. ADR 0039's example depends on an undecided point.** `describe() -> str from static` conforms to `Describe` only if the interface also says `from static`, or if the point 0038 leaves open is settled.
- **Fix:** show the interface in the example.

**B13. ADR 0021: smaller holes.**
- **Ruling 1.** The contextual-word rule makes `edit` a mode only when a *name* or `fn` follows. `self` is a keyword, so `f(edit self.items)` is not covered, and `f(edit (x))` could be a call of `edit`. Fix: "`edit` at the start of an argument is a mode when a name or `self` follows."
- **Ruling 4.** A binding may not be spelled like a case of the payload's enum, so adding a case `e` to a library enum breaks callers that write `.err(e)`, even with `_` arms. This is not stated.
- **Ruling 15.** "By a written `compare(other)`" does not say whether the type must also declare `: Ordered`. Conformance is otherwise only by declaration.
- **Ruling 2.** Any new prelude name breaks methods that use a field of that name bare. ADR 0036 adds `replace`.

---

## C. Taste
- 0035: `from` now means a result's origin and an error wrap. Position separates them, so there is no parse conflict.
- 0039: "This covers generic enums, which have no way to conform today" is slightly too strong. A generic enum can conform to an interface with no methods (probed, `marker.nex`).
- 0037: the dispatch rule is sound, but it is a separate decision from coherence.

## Claims checked and found true
- `from` in an enum case is a syntax error today, and NX0505 and NX0307 are unused here and on `origin/main`.
- An arm that returns in a value `match` is NX0401, and NX0402 names no case.
- The contextual words `take`, `edit` and `read` work as case names.
- The existing corpus has no private type in a `pub fn` signature, and the C export tests on `origin/main` use `pub enum`, so 0041 breaks neither.
- I found no conflict between the C exports ADR and 0037, 0039 or 0041, apart from the symbol-name prerequisite in B2.
