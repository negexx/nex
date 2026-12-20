# 0011 · Names and modules

**Proposed** · 17 December 2026 · Slice 4, names and modules. Revised 18 December 2026 for the corrective changes that followed the owner's independent review of the branch at `4b70a14` (commits `d9d4f6c` to `278a97f`). The status has not changed: nothing here binds the project until the owner accepts it.

This record fixes the decisions that slice 4 took inside the approved [spec](../specs/2026-12-17-slice-4-names-modules.md) and [plan](../plans/2026-12-17-slice-4-names-modules.md), and the behaviour found while building it. It describes the code of the slice at this revision. `nex check` now checks syntax and names. There is no type checker, no ownership checker and no code generation, and nothing here is a benchmark. Where this record and the spec differ, the spec is the approved text, and the difference is listed below.

**Later.** The slice 5 spec proposes a ruling for each open question below ([proposed rulings for ADR 0011](../specs/2026-12-18-slice-5-types.md#proposed-rulings-for-adr-0011)), and slice 5 builds that behaviour ([ADR 0012](0012-type-checking.md)), so the code now differs from what this record says about E3, E4a, E4b, the name order and `FnInfo::self_generic`. The status of this record is unchanged.

## Departures from the spec

Each one is a place where the code does something other than what the approved spec says or implies. The four labelled E3 and E4a to E4c are open questions for the owner. Until the owner rules, the code keeps the behaviour described, and no ruling is assumed. The labels are those of the owner's review.

- **E3. The table of built-in names has no receiver modes, no parameter modes and no parameter types.** The spec says that the declared results and modes are those of the appendix. The table (`compiler/names/builtins.hpp`) stores the member names, whether a member is `static`, its result name and its error type, and nothing else. No code reads a mode or a parameter type, because none is stored. Question: complete this data in slice 4 (data only, with a table-driven test, and no checking), or defer it and amend the spec's sentence? Consequence of deferring: slice 5 must add parameter types and generic results, and slice 8 must add modes (`take` on `File.close`, `edit` on the `Buffer` mutators) and origins, so two later slices edit one table.
- **E4a. A member of a value of interface type is deferred (`unknown_receiver`)**, although the type is known, so a misspelled member of such a value is not reported in slice 4. An interface named as a type (`I.name`) has type member lookup since the corrective changes (decision 11, D7). Question: is an interface name a value type at all? The reference uses interfaces only as constraints and conformances, and never defines one as the type of a value. Consequence of keeping the deferral: slice 5 must report each such member or the wrong-kind annotation.
- **E4b. A generic parameter used as an expression is deferred (`generic_type`)**, which the spec's order of lookup would leave unresolved (decision 4, D3). Question: is this a departure from the lookup list, or a use of the wrong-kind rule (a type used as a value is deferred)? Consequence: no diagnostic until slice 5 reports a type used as a value.
- **E4c. An `impl` for an array type stays outside the member namespace**, as one with type arguments does (decision 5). The spec exempts only targets with type arguments, and the reference ([duplicate declarations](../language/reference.md#duplicate-declarations)) already says "or is an array type". Question: amend the spec to match the reference, or put a concrete array such as `[u8; 4]` into the namespace, which makes two `show` methods for it NX0303? Consequence of keeping it: a duplicate method, or a clash with a built-in member such as `len`, on a literal-length array goes unreported.

These two departures stand as recorded, and accepting this record accepts them:

- Some inferred constants stay without a known type, although the spec's list gives them one (decision 8).
- The separators at the end of the path argument are not repeated in the path of a diagnostic (decision 10).

## Other open questions

- **Name order in expressions.** In an expression a bare name is searched in the module bindings and the prelude before the generic parameters (decision 4). In a type position the generic parameters come first (spec, Name lookup: "generic parameters, then module declarations and imports, then the prelude"). This is the behaviour from before the corrective changes. It is observable: with `struct T {}` in the module and `fn f<T>(x: T) { let y = T.nope }`, the `T` in the body is the struct, so `nope` is NX0301 "`T` has no static fn or case `nope`", where a generics-first order would defer it (`generic_type`). Without the struct the same body gives no diagnostic. So a generic parameter that shares its name with a type of the module is reported against the struct, and that may become a diagnostic on a valid program once constraints supply static members of a generic parameter. Question: should an expression search the generic parameters before the module namespace, as a type position does?
- **`FnInfo::self_generic`.** The field records that the target of an `impl` has type arguments. Since the corrective change to decision 8 no code reads it. Only a test prints it, in `names_signature_test`. Question: remove it, with the ` generic` suffix of that test's helper, or keep it for slice 6?
- **A private import binding inside a binding-chain cycle.** `a` has `import b.{x}` and `b` has `import a.{x}`. Such a binding is poisoned, as every binding that never reaches a declaration is, so a use of it is silent apart from the NX0304 of the cycle. The code once also gave NX0302 for a private one. This is the recorded consequence of the poisoning rule (decision 6), not a ruling of the spec, and is flagged for the owner's confirmation. A valid private binding in a plain module cycle is still NX0302.
- **E1. NX0306 in the corpus.** The corpus runner requires a line number for every expected diagnostic, and NX0306 has no range. See the [conformance corpus contract](../contracts/conformance-corpus.md#known-gaps). Question: add a path-only form `expect: NX0306 <path>`?
- **E2. Links as the source root.** A junction used as the source root, or as a folder of the manifest's `source` path, is followed (a symbolic link was not tried). See the [package manifest contract](../contracts/package-manifest.md#module-paths). Question: refuse it (NX0003)?

## Context

The [language reference](../language/reference.md) says what names mean, but it is silent on several points: module file names, what a bare name finds in a method, who owns a member name, where an import cycle with several rings is reported, and what a checker does when it cannot yet know a type. Slice 4 had to answer all of them without giving a diagnostic on a valid program.

## Decision

### 1. The resolver is a library of its own

**Context.** The architecture put names in `nex_frontend`. A frontend refactor could be in progress at the same time, and names need their own tests.

**Decision.** `nex_names` in `compiler/names/` (namespace `nex::names`) links `nex_frontend`, `nex_support` and `nex_options`, and nothing else. It never touches the file system: the driver (`tools/nex/`) finds and reads the files. `compiler/frontend/` did not change.

- `read_manifest` and `module_path_of` take text.
- `resolve(map, package, limit)` takes the parsed modules of a package and returns a `Resolution`: the symbols, the outcome of every name use (resolved, deferred or failed), the deferred lookups, the dependency edges and the diagnostics.
- `render_interface` and `render_dependencies` print it.

IDs are dense indices, never pointers into storage that grows, and the resolver keeps no `std::string_view` of a name that lives in a growing container: a view is kept only of source text, which the source map holds still, or of a node-based set. (A view of a symbol's name once dangled when the symbols grew, so a generic parameter was reported as undeclared, depending on the length of its name and on unrelated symbols.) The output does not depend on the order in which the file system lists files or a hash table lists entries: the driver sorts the source files and the modules itself, and tests feed those sorts input in other orders. Nothing in the library recurses, and tests run chains of 100,000 elements.

**Consequences.** Slice 5 starts from `Resolution`. Names and types stay in different libraries.

### 2. The manifest is a strict subset of TOML

**Context.** A package needs an identity and a source root. A full TOML reader would be a third-party dependency.

**Decision.** `nex.toml` accepts blank lines, comments, the `[package]` table and the keys `name` and `source` with a quoted string and no backslash. A comment may follow `[package]`. Everything else is NX0003. The grammar and every error are in the [package manifest contract](../contracts/package-manifest.md). A directory without `nex.toml` but with `src/` is an unnamed package, which is the shape of the corpus cases. A `nex.toml` that exists and is not a regular file (or a link to one), such as a directory with that name or a link whose target does not exist, is NX0003 at its path: the directory is meant as a package with a manifest, so it is not read as one without.

**Consequences.** `name` is required and checked, but nothing uses it yet. Dependencies and `nex.lock` belong to slice 14.

### 3. Module file names, NX0306, and a file on its own

**Context.** `src/network/http.nex` is module `network.http`. The reference did not say which file names are allowed.

**Decision.** Every `*.nex` file under the source root is a module. Each folder name and the file stem must be an identifier that is not a keyword or a reserved word, else NX0306 at the file. NX0306 is found before parsing and stops the check. It has a path and no range. A `*.nex` link with no target is a source file that cannot be read (NX0001). A junction under the source root is not entered by the MSVC standard library (the `msvc` and `clang-cl` builds) and is entered by libstdc++ (the `gcc` builds), and a junction used as the source root itself, or as a folder of the `source` path, is followed by all three builds. Directory symbolic links were not tried: they need a privilege that the development machine lacks, and the test that expects one under the source root not to be entered skips without it. The [package manifest contract](../contracts/package-manifest.md#module-paths) says what each does, and the second part is an open question for the owner (E2, above). A file checked on its own is a standalone package of one module, named by its file stem. Any name is accepted there, only `std.fs` can be imported (any other import is NX0301), and it never gets NX0305.

**Consequences.** A file that cannot be imported is an error and not a silent skip.

### 4. A bare name finds fields, not methods

**Context.** The reference searches "the implicit receiver in a method" without saying what that offers.

**Decision.** A name in an expression is searched in this order, and the first match wins:

1. locals and parameters, innermost first;
2. in a method with a receiver, the **fields** of its type;
3. the module's declarations and import bindings;
4. the prelude (and `expect` inside a `test`).

No match is NX0301. A method is not found by a bare name: write `self.name()`, and the diagnostic's help says so. A `static fn` has no receiver, so a field name there is NX0301, and so is `self` outside a method. A field found in step 2 that is private to another file is NX0302, and the search does not go on. A name in a type position is searched in the generic parameters, then the module namespace, then the prelude. Locals and fields do not hide types. In an expression the generic parameters come after the prelude, and a generic parameter found there is deferred (D3). That order differs from the type position, and is an open question for the owner (above).

The generic parameters in scope are kept in indexed frames, one for each declaration that declares some, and a place holds the id of its innermost frame. A method without generics of its own shares the frame of its type, and one with generics has a frame that links to the type's frame. A frame stores each name once, sorted, and a lookup bisects the frame and then the frames around it in a loop. So a name costs a logarithm of the number of generics of its declaration, the parameters of a type are stored once whatever the number of its methods, and no scope is copied. (The scope used to be a vector that each type name scanned and each method copied: quadratic time, and quadratic memory for a struct with many methods.) The lookup returns an id and keeps no view of a name.

In a method with a receiver of an `impl` whose target does not resolve, the fields are unknown, so an unknown bare name is deferred and not NX0301. The one mistake, the target, is reported once.

**Consequences.** Adding a method to a type does not change what a bare name in its other methods means.

### 5. One member namespace for each type, across files

**Context.** `impl` blocks can add methods to a type from any file of the package.

**Decision.** A type has one namespace for its members: fields, cases, the methods of its body and the methods of every `impl` for it in the package. An import is not needed for a method of an `impl` to count. A second member of one name is NX0303 at the one that comes later in diagnostic order (module path, then offset), and its related location is the first declaration, which is the member that holds the name when the resolver is done (a method of an `impl` in an earlier place can replace a later one after a repeat was found, so the message reads the holder at the end, not at that moment). An `impl` for a built-in type adds its methods to that type, and a clash with a built-in member is NX0303 at the `impl` method. A method of an `impl` is visible by its own `pub`, relative to the file of the `impl`. The signatures of an interface form its member namespace.

An `impl` whose target has type arguments, such as `Box<u8>`, or is an array type, stays outside the namespace. Its methods are not checked for duplicates. A member that only such an `impl` supplies is deferred (slice 6). The array target is the open question E4c above: the reference exempts arrays, the spec names only targets with type arguments. "Only" is meant strictly: a private field or a `static fn` of the type wins over a method of the same name from a generic `impl`. So `b.show()` is NX0302 when `show` is a private field of another file, and NX0301 when `show` is a `static fn`.

The target is read through its aliases: type arguments written on any link of the chain count (`type A = Box`, `type B = A<u8>`, `type C = B`, then `impl I for C`).

**Consequences.** Two files cannot both add `show` to one concrete type.

### 6. Imports, re-exports and failed bindings

**Decision.**

- `import a.b` binds `b` to module `a.b`, `as c` binds `c`, and `import a.b.{x, y as z}` binds the items and not the module.
- A selected item must be declared in the module or imported into it. Private: NX0302. Absent: NX0301.
- `pub import` re-exports what it binds, and chains are followed to the declaration.
- `std.fs` is the one standard module. A package with a module `std` or `std.*` that imports a path starting with `std` gets NX0305. NX0305 takes precedence over NX0301 for such a path.
- A binding whose import failed is poisoned: its uses report nothing, and that does not depend on which module sorts first. An import binding's target is known only after every chain has been followed, so a private import binding is reported (NX0302) only once its chain is known to reach a declaration. A chain that fails, such as one whose last item is absent, reports its one NX0301 at the supplier and nothing at any consumer, in every order of the modules. A private declaration is still NX0302 at once.
- A binding inside a cycle of bindings (`a` imports `x` from `b`, and `b` imports `x` from `a`) never reaches a declaration, so it is poisoned too, and a private one gives only the NX0304 of the module cycle. This follows from the rule above and from the way chains already treat a cycle (a re-export chain through a cycle is silent). The earlier code also gave NX0302 there. It is flagged for the owner's confirmation (above).
- A duplicate binding (NX0303) is left out and is not looked up further. The path of its import is still resolved and reported, and still gives a dependency edge. Only the duplicate items are skipped.

### 7. One diagnostic for each tangle of import cycles

**Context.** The reference says where one ring is reported. Modules can be in several rings at once.

**Decision.** The edges are the imports between modules of the package, whether or not their items resolve. Each strongly connected set with a cycle gets one NX0304. It is in the module of the set whose path sorts last, at the import that starts the shortest cycle through that module. Of equally short ones, the first in source order wins. The related locations are the other imports of that cycle. A module that imports itself is a cycle of one.

**Consequences.** Breaking the reported ring can uncover another one. The next run reports it.

### 8. What has a known type

**Context.** `file.close` needs the type of `file` before type checking exists. The owner chose to follow declared types (spec, Approaches).

**Decision.** A value has a known type only from this list:

1. a written annotation on a parameter, field, `let`, `var` or `const`;
2. `self`, and a bare field name;
3. a field of a value of known type;
4. a struct literal;
5. a call of a resolved function or method: its declared result;
6. `?` on a call of a function with `throws`: the declared result. `?` on a value of written type `Result<T, E>`: `T`;
7. a numeric conversion such as `usize(x)`;
8. a binding or constant with no annotation whose initializer has a known type by these rules, and parentheses around any of them.

Everything else is unknown, an `Enum.case` value included. Type arguments are never substituted, except to read `T` from a written `Result<T, E>`. Aliases are followed, and a cyclic alias or constant gives unknown. In a method of an `impl` whose target has type arguments, `self` has the base declaration of the target (`Box` for `Box<u8>`), so its fields, their visibility and its unknown members are checked as for any other `self`. A member that only a generic `impl` supplies stays deferred, and so does anything that needs the arguments, such as a field of type `T`. The code once left such a `self` untyped, so `self.n` was deferred where the bare `n` was NX0302; the spec and the plan make the two equal, and this record follows them.

**Inferred constants.** A constant with no annotation can stay unknown where its value is used. Constants are walked so that one comes after the constant its initializer takes its type from: the one at the bottom of its parentheses, member bases, `?` operands and call callees. A constant used anywhere else in an initializer, in an operand of an operator for example, adds no such order. The array lengths of signatures are resolved before any constant, so no inferred constant has a type there. In these two places a member of a constant may be deferred, and whether it is checked can depend on declaration and module order. It never gives a wrong diagnostic. It can miss one, and slice 5 has to finish these.

### 9. A lookup that cannot be decided is recorded, not reported

**Decision.** Each such lookup is kept in `Resolution::deferred` with its module, its expression or pattern (none for a constraint), the member name and one reason.

| Reason | When |
|---|---|
| `unknown_receiver` | A member of a value of unknown or interface type, what follows a deferred segment, a literal field or a pattern case whose type is unknown, and a bare name in a method of an `impl` with an unresolved target (decision 4) |
| `leading_dot_case` | `.case`, which needs an expected type |
| `generic_type` | A generic parameter used as a value or a literal or pattern type, a member of a value of generic type, and a member only a generic `impl` supplies |
| `result_value` | A member of a `Result` value, also from a `throws` call without `?`. Slice 5 reports the unhandled result better |
| `wrong_kind` | A module, type or constraint used as a value, a constraint that names no interface or constraint, a struct literal of something that is no struct |
| `library_member` | An undescribed member of a built-in type name, such as `u32.max` |
| `later_rule` | An unknown case under `throw` (NX0503), an unknown field of a struct literal (NX0407), a literal of a cyclic alias |

An unknown member of a built-in **value** is NX0301. An attribute other than `repr` and `export` is NX0301. The name in a `from` clause is not looked up (slice 8).

**Consequences.** Slice 5 must empty this list or report each entry.

### 10. Stages, order, limits and printed forms

**Decision.** The check reads the package, parses every module, collects declarations, resolves imports and cycles, then signatures, then bodies. A read or manifest error stops before parsing. A lexical or syntax error in any file stops before names. An error in a function header or in a field or payload type stops before the bodies (the reference's [rejected signature](../language/reference.md#one-diagnostic-per-program)).

**One NX0301 for each missing name.** A module reports each spelling that is missing from one place once, at its first mention in source order. A place is the bare-name lookup, which expression and type positions share; one module or type whose member is missing; the attributes; or the module paths of the package. So one member missing from two types is two diagnostics, and two modules that miss one name give one each. Every later mention still has the outcome failed, and a later mention in a signature still stops the check before the bodies. The mention that is kept is the earliest in source order, whichever stage found it (an array length is walked after the types but can be written before them). NX0302 and a name of the wrong kind ("is not a type") are reported at each use. A visible local, parameter or field that is used as a type or as a pattern head is a name of the wrong kind, not a missing one.

**Compact candidates.** A diagnostic of the resolver is first a small record (its kind, the span, the symbols it is about and a view of the spelling) and not a message, because a message embeds the name of a declaration, which can be long, and formatting one for every failed use took memory in proportion to the uses times the length of the name. The records cover the NX0301 of a name that does not exist, NX0302, NX0303, and the "is not a type" of a visible local, parameter or field used as a type. A missing name keeps one record for each module, place and name, and a repeat replaces it only when it is earlier in source order, and otherwise allocates nothing. The uses of a private name and the duplicates are not merged, so each keeps one record, which is linear in the uses. The records are sorted, and only the diagnostics that the limit keeps are formatted, at the end. The text of every message is unchanged. These are formatted when they are found: the "is not a type" of a symbol that exists and is no type (`types.cpp`, `body_names.cpp`), NX0304 (whose message for a large cycle is not shortened) and NX0305. Each of them holds only text that is written at the use, or is one per cycle. The views point at the source text or at a node-based set that the resolver owns, never at storage that grows.

`--max-errors` limits lexical and syntax diagnostics for each file, and semantic diagnostics once for the package, counted after the repeats of a missing name are dropped. The diagnostics of reading the package are not limited.

The path of a diagnostic in a package is the argument without the `/` and `\` at its end, `/`, and the path inside the package. A root (`/`, `C:\`) keeps its one separator.

`--emit=interface` and `--emit=deps` print only when there is no error. Neither is a stable format. In the interface, attributes are not printed, and an array length is printed as written, so a length on several lines keeps its line breaks. An `impl` for a public type written through a private alias prints the alias name.

### 11. Rules the plan fixed where the spec left a choice

| # | Rule |
|---|---|
| D1 | A `--emit=deps` line is the module path, then, if it imports any, ` -> ` and the imported paths sorted in byte order, without repeats, joined by `, `. `std.fs` is listed on the right and gets no line |
| D2 | A standalone file can import only `std.fs`. Any other import path is NX0301, never NX0305 |
| D3 | A generic parameter used in an expression is deferred (`generic_type`), not NX0301. It is looked up after the module bindings and the prelude (an open question, above; E4b) |
| D4 | A constraint, a conformance or the interface of an `impl` must name an interface or a built-in constraint. Another kind is deferred (`wrong_kind`), an absent name is NX0301 |
| D5 | Struct literal paths and case-pattern paths are type positions. A generic parameter there is deferred (`generic_type`). A literal path that is no struct is deferred (`wrong_kind`) |
| D6 | On a built-in type name, a static member and a case resolve, a described instance member (`str.len`) is NX0301, and an undescribed member is deferred (`library_member`) |
| D7 | A repeated signature name in an interface is NX0303. A value of interface type defers its members (an open question, above; E4a); an interface named as a type receiver (`I.name`) has its signatures as members like any other type: a `static fn` resolves, any other name is NX0301 |
| D8 | A duplicate binding stays out of its namespace and is not resolved further. A duplicate import still adds its edge |
| D9 | A diagnostic is a signature diagnostic when it is in a parameter, result or `throws` type of a function, method or interface signature, in the name or type of a struct field, or in a payload type of an enum case. Names of functions, generic parameters, constraints, attributes and field defaults are not |
| D10 | Order: the diagnostics of reading first (the manifest, then source files in byte order of their path in the package), then modules by module path, then by start offset, ties in the order found |
| D11 | In `nex.toml`, invalid UTF-8, a control character (comments included), a byte order mark, a CR not followed by LF, and a `source` that is empty, starts or ends with `/`, has an empty segment or holds `\` or `:` are NX0003 at their line |
| D12 | In `--emit=interface`, members of a listed item appear only with `pub`; enum cases and interface signatures always appear. `edit`, `take` and `static` are written; `read` is not |
| D13 | Usage reasons keep their slice 3 words. The usage line changed |
| D14 | The module path of an import is one name use, at its last segment. `import a.b` always names module `a.b`. `import std` alone names no module (NX0301, or NX0305 by decision 6) |

## Consequences

- Slice 5 reads `Resolution`. It has to resolve or report every deferred lookup, the inferred constants of decision 8 included.
- Slice 6 has to bring the methods of generic impls into member lookup.
- The built-in table records member names, results, `static` and error types. It records no receiver mode, no parameter mode and no parameter type. Slice 5 needs the parameter types and slice 8 the modes, unless the owner rules (E3, above) that slice 4 completes the table.
- `std` is a fixed table of two types, `File` and `IoError`. A real library is slice 12.
- Not claimed: a type check, an ownership check, a working compiler or any benchmark. This record is not a gate result for any preset.
