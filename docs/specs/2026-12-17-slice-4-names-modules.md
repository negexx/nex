# Slice 4: names and modules

**Status** · Approved by the project owner, 17 December 2026. Slice 4 of the [master plan](2026-12-12-nex-master-plan.md), backlog item #5, mode standard.

## Intent

`nex check` today reads one file and checks its syntax. After this slice it checks a package of several files: every name resolves to a declaration or gets a diagnostic with a code and a location. The result is what slice 5 (types) starts from.

## Goals

The four slice 4 boxes of the master plan:

1. File modules, selective and aliased imports, `pub` declarations and re-exports resolve. Collisions, cycles, implicit field lookup, `self` shadowing and dot lookup on types, values and modules are tested (`File.open`, `file.close`, `records.payload`).
2. Unresolved names, duplicate declarations and private-item use give diagnostics with codes and locations.
3. A module interface and a dependency graph can be printed.
4. A minimal `nex.toml` identifies the package and its source files.

## Non-goals

- Type checking, type compatibility, `?` and `throw` validity, `match` exhaustiveness (slice 5).
- Generic inference and constraint checking (slice 6).
- Ownership, borrowing and origin rules, including what a `from` clause may name (slice 8).
- Dependency packages, `nex.lock`, `lib.nex` exports to other packages, `nex new` (slice 14).
- A real standard library (slice 12).
- A stable format for the printed interface.

## Anti-goals

- A diagnostic on a valid program. When slice 4 cannot know something, it records the lookup as deferred and says nothing.
- One mistake reported twice.

## Constraints

- No change to `compiler/frontend/`, where a refactor may be in progress. The resolver uses its public headers (`parser.hpp`, `syntax.hpp`, `lexer.hpp`, `diagnostic_list.hpp`). None of this design needs a change there.
- A lexical or syntax error in any file of a package stops semantic checking of the whole package (reference).
- A syntax tree can be any height ([ADR 0010](../decisions/0010-syntax-tree-and-recovery.md), topic 9). Every walk over expressions, statements, types and patterns, and every chain of imports, aliases or bindings, is iterative or bounded.
- [C++ standard](../contracts/cpp-style.md). No new third-party dependency. The library build without vcpkg keeps working.
- Output is deterministic: the same files give the same bytes.

## Approaches

**How far `value.member` goes before type checking exists.** `file.close` needs the type of `file`, and `let file = File.open(path)?` does not write it.

| Option | Trade-off |
|---|---|
| 1. Follow declared types: annotations, parameters, `self`, fields, struct literals, declared results, also through `?` | Resolves the usual cases. Adds a small type-reading step that slice 5 absorbs or replaces |
| 2. Written annotations, parameters and `self` only | Less to redo, but the example above waits for slice 5 |
| 3. All value members wait for slice 5 | Cleanest split, but box 1 changes |

**Chosen: option 1**, by the project owner on 17 December 2026, with four conditions: follow declared types and return signatures, including the success payload through `?`; defer unknown receivers without a diagnostic; record each deferral for slice 5; leave compatibility, propagation validity, generic inference and ownership to their slices.

**Where the resolver lives.** The architecture document puts names in `nex_frontend`. A separate library in `compiler/names/` (`nex_names`) keeps this slice out of the frontend refactor's files and gives names their own tests. Building it into `nex_analysis` with types would merge slices 4 and 5. **Chosen: `nex_names`**, approved by the owner.

## Components

| Part | Where | Does |
|---|---|---|
| `nex_names` | `compiler/names/` | Read a manifest from text. Take the parsed modules of a package, resolve them, return symbols, per-module resolutions, deferred lookups, dependency edges and diagnostics. Render the interface and the graph. No file system access |
| `nex` driver | `tools/nex/` | Find and read the files, call the parser and `nex_names`, order and print |

`nex_names` depends on `nex_frontend` and `nex_support`. Slice 5 reads its result: for each name use, one of *resolved* (a symbol), *deferred* (with a reason) or *failed* (already reported). IDs are dense indices qualified by module, and never pointers into growing storage.

## Command

```
nex check [--json] [--max-errors=<n>] [--emit=interface|deps] <path>
```

| `<path>` | Meaning |
|---|---|
| A file | A standalone package of one module, named by the file stem. Only `std` can be imported. Any file name is accepted: the module-path rule (NX0306) is for package files |
| A directory with `nex.toml` | That package |
| A directory without `nex.toml` but with `src/` | An unnamed package with source root `src` (the corpus cases have this shape) |
| Any other directory | NX0003 |

- `--emit` prints to standard output and only when the check has no error. With errors, the diagnostics go to standard error as text, nothing goes to standard output and the status is 1. `--emit` with `--json` is a usage error (status 2).
- A diagnostic `path` in a package is the argument, `/`, and the file's path inside the package with `/`.
- Diagnostics are ordered: the manifest, then modules by module path (byte order), then start offset.
- `--max-errors` keeps its meaning for lexical and syntax errors, per file, as today. Semantic diagnostics have one limit of the same size for the package, with the NX0105 note.
- A directory path was NX0001 before. That changes.

## Package and manifest

```toml
[package]
name = "records"
source = "src"      # optional, this is the default
```

- The reader accepts a strict subset of TOML: blank lines, `#` comments, the `[package]` table and `key = "string"` with no backslash. Whatever it accepts means the same in TOML.
- `name` is required and is an ASCII identifier. `source` is a relative path with `/`, with no `.` or `..` segment.
- Anything else (another table or key, a duplicate, another value form) is NX0003 at its line. So is a missing source root or a source root with no `.nex` file.
- The source files are every `*.nex` file under the source root. `network/http.nex` is module `network.http`. Every segment must be an identifier that is not a keyword or reserved word, else NX0306.

## Check stages

1. Read the manifest and the files. A failure stops here.
2. Parse every module. Any lexical or syntax error: report all of them and stop.
3. Collect declarations, and the members written in type bodies. Report duplicates.
4. Resolve imports and re-exports. Build the dependency graph. Report cycles.
5. Resolve the signatures: names in headers, fields, payloads, constraints, conformances, `impl` heads, alias targets, `const` annotations and array lengths in them. Add the methods of each `impl` to its type and report their duplicates. Report unknown attributes.
6. If any diagnostic so far sits at a function header (a parameter, `->`, `from` or `throws`) or at a field or payload of a type declaration, stop. This is the reference's [rejected signature](../language/reference.md#one-diagnostic-per-program).
7. Resolve bodies: functions, methods, tests, `const` initializers, field defaults and `comptime assert`.

The name in a `from` clause is not resolved: what it may name is an ownership rule (slice 8).

## Declarations and scopes

- **Module namespace**, one for all: functions, structs, enums, aliases, interfaces, constants and import bindings. A second binding of a name is NX0303 at the second in source order. `test`, `impl` and `comptime assert` bind nothing.
- **Member namespace of a type**, one for all: fields, cases, methods of the body and methods of every `impl` for it in the package. A second is NX0303; across files, the second is the later one in diagnostic order. An `impl` for a built-in type adds its methods to that type.
- An `impl` whose target has type arguments, such as `Box<u8>` or `View<f32>`, or is an array type, such as `[u8; 4]`, stays outside that namespace: two instantiations, or two array types, may each have a `show`. Its methods are not checked for duplicates, and a member that only such an `impl` supplies is deferred (slice 6). For arrays this is a temporary limitation: slice 5 defines when two array types are the same one, and until then no two are merged into one built-in type.
- Two parameters, or two generic parameters, with one name are NX0303. So are two bindings of one name in one pattern.
- **Blocks.** Parameters share the function body's outermost scope. A `let`, `var` or `const` that repeats a name of its own block is NX0303. A nested block may shadow. A local is in scope after its initializer. A `for` variable, a `catch` capture and the bindings of a match arm enclose their block or arm expression, so the block may shadow them.

## Name lookup

**A name in an expression**, first match wins:

1. locals and parameters, innermost first
2. in a method with a receiver, the **fields** of that type
3. the generic parameters in scope
4. the module's declarations and import bindings
5. the prelude

A generic parameter shadows a declaration, an import or a built-in of the same name, as in a type position. It is not a value: a use of it, and whatever is named after it, is deferred until slice 6.

No match is NX0301. A method is not found by a bare name: write `self.name()`, and the diagnostic's help says so. A `static fn` has no receiver, so a field name there is NX0301, and so is `self` outside a method.

**A name in a type position**: generic parameters, then module declarations and imports, then the prelude. Locals and fields do not hide types. A name that is not a type there is NX0301.

A name of the wrong kind in an expression (a module or a type used as a value) is deferred to slice 5.

**Dot lookup**, left to right:

| Left side | Finds | Otherwise |
|---|---|---|
| A module | Its public declarations and re-exports | NX0301 if absent, NX0302 if private |
| A type | `static fn` members and enum cases | NX0301, for instance methods and fields too |
| A value of known type | Fields and instance methods | NX0301, for `static fn` and cases too |
| A value of unknown type | Deferred | |

`Enum.case` in an expression or a pattern resolves. A leading-dot case (`.truncated`) needs an expected type and is deferred. Binding patterns introduce locals of unknown type.

Two unknown names belong to a later rule and are deferred, not NX0301:

- an unknown case in the path that is the operand of `throw`, or in the path of one call that is the operand, with or without parentheses, which is NX0503 (slice 5). A further call does not pass this on: in `throw E.missing()()` the name is NX0301
- an unknown field in a struct literal, which is NX0407, as a repeated one is (slice 5)

A known field of a literal still resolves, so a private one is NX0302.

## Visibility

A declaration, field or method without `pub` is private to its file. So is an ordinary import. Using one from another module is NX0302 at the use, including a field named in a struct literal. Enum cases are as visible as their enum. A method of an `impl` is visible by its own `pub`, relative to the file of the `impl`.

A public signature may name a type that is private to the reader. A client can use such a result and its `pub` fields with no import, and can import the type from the module that declares it if it is `pub` there.

## Imports

- `import a.b` binds `b` to module `a.b`. `as c` binds `c`. `import a.b.{x, y as z}` binds the items, not the module.
- A module path that names no module is NX0301. So is a directory with no file of its own.
- A selected item must be declared in the module or imported into it. Private declaration or private import: NX0302. Neither: NX0301.
- `pub import` re-exports the names it binds, the module name included. Chains are followed to the declaration.
- `std.fs` is the one standard module in this slice. A package that has a module `std` or `std.*` and imports a path that starts with `std` gets NX0305 at the import.
- A binding whose import failed is poisoned: its uses report nothing.
- **Cycles.** The edges are the imports between modules of the package, whether or not their items resolve. Each strongly connected set with a cycle gets one NX0304: in the module of the set whose path sorts last, at the import that starts the shortest cycle through it (ties: first in source order). The related locations are the other imports of that cycle. A module that imports itself is such a cycle.

## Declared types

A value has a known type only from this list:

1. a written annotation on a parameter, field, `let`, `var` or `const`
2. `self`, and a bare field name
3. a field of a value of known type
4. a struct literal
5. a call of a resolved function or method: its declared result
6. `?` on a call of a function with `throws`: the declared result. `?` on a value of declared type `Result<T, E>`: `T`
7. a numeric conversion such as `usize(x)`
8. a binding or constant with no annotation whose initializer has a known type by these rules, and parentheses around any of them

Everything else is unknown: literals, operators, indexing and slicing, `catch`, `match`, array literals, `for` variables, `catch` captures, pattern bindings.

- A call of a `throws` function without `?` has a `Result`. A member of a `Result` value is deferred, because slice 5 reports the unhandled result better.
- A generic parameter is unknown. Type arguments are never substituted, except to read `T` from a written `Result<T, E>`.
- The members of a value whose declared type is an interface are deferred (unknown receiver), known and misspelled ones alike: slice 5 decides whether an interface is a type of values. An interface named as a type (`I.name`) has the lookup of any type.
- Aliases are followed. A cyclic alias or constant gives unknown (slice 5 reports it).

## Deferred lookups

Each deferred lookup is recorded with its expression or pattern, the member name and one reason: unknown receiver type, leading-dot case, generic type, `Result` value, wrong kind of name, library member not described, or reported by a later rule. Tests read this list. Slice 5 must empty it or report.

## Built-in names

From the reference's [appendix](../language/reference.md#appendix-stub-declarations-the-corpus-assumes), in a table in `nex_names`.

| Name | Members |
|---|---|
| `bool`, the integer and float types, `void` | none |
| `str` | `len`, `bytes()` |
| `String`, `AllocError`, `IoError` | none |
| `View`, `[T; n]` | `len`, `get()` |
| `ViewMut` | `len` |
| `Buffer` | `len`, `get()`, `clear()`, `try_reserve()`, `push_reserved()`, `try_push()` |
| `Option`, `Result` | cases `some`, `none`, `ok`, `err` |
| `Copy`, `Ordered` | constraints |
| `print`, `assert` | functions |
| `expect` | `error()`, `equal()`, in `test` blocks only |
| `std.fs.File` | `static open(str) -> File throws(IoError)`, `take close() throws(IoError)` |

The declared results and error types are those of the appendix, and they are all the table holds beside the member names and whether a member is `static`. Parameter types and access modes are deferred: slice 5 adds the parameter types and slice 8 the modes and origins, each when something first reads them. An unknown member of a built-in **value** is NX0301. An unknown member of a built-in **type name** (`u32.max`, `str.from_utf8`) is deferred, because the library slices define them. `File` and `IoError` need their import.

## Diagnostics

| Code | When | Primary location |
|---|---|---|
| NX0003 (new) | Bad manifest or package: see above | The manifest line, or the path alone |
| NX0306 (new) | A source file's path is not a module path | The file, no range |
| NX0301 | Unresolved name, member, import, case or attribute; `static fn` through a value | The name |
| NX0302 | Private item, field or method from another module | The name at the use; related: the declaration |
| NX0303 | Duplicate declaration | The second name; related: the first |
| NX0304 | Import cycle | The import line |
| NX0305 | `std` is both a package module and the standard library | The import line |

One failed name is reported once: what follows it in the same path is not looked up. The attributes the first version knows are `repr` and `export`.

## Printed forms

Both are text for people and tests. Neither is a stable format yet.

`--emit=interface`: modules by path, items in source order, only `pub` items, two-space indent. Parameter modes are written except `read`. Every function shows `-> T`, `void` included, and its `from` and `throws`. Built-in types are bare, package and `std` types are fully qualified. Structs show `pub` fields and methods, enums their cases, interfaces their signatures. A constant shows its written type, if it has one. An `impl` of a public interface for a public type is listed.

```
module decode
module records
  pub enum DecodeError
    missing_length
    truncated
  pub fn payload(input: View<u8>) -> View<u8> throws(records.DecodeError)
```

`--emit=deps`: one line per module by path, with the modules it imports, sorted and without repeats.

```
decode -> records
records
```

## Testing

Test first, in `tests/unit` unless stated.

- Each rule above and each diagnostic with its code and line, including the reference's rejected examples for NX03xx.
- The backlog's cases: bare field, shadowing parameter and nested local, explicit `self.field`; the `Header` example with `api.Header` as NX0302.
- Declared types: `file.close()` after `let file = File.open(path)?`; each source in the list; each deferral reason, with no diagnostic.
- Deep and long inputs (100,000 elements) do not overflow the stack.
- **Corpus.** The end-to-end runner checks a directory case as one package (each revision on its own) instead of file by file. A case that expects NX0101 to NX0103 or NX0301 to NX0306 gives exactly that diagnostic on that line. Every other case is clean. This is the guard against false positives.
- Golden output of both `--emit` forms for `multi_module_decoder` and `pub_import_reexport`.
- Gate: build and `ctest` on all six presets, `format-check`, `tidy`.

## Documentation

ADR 0011 records what this spec decides where the reference is silent: the resolver library, the manifest, module file names, fields-only bare lookup, the shared member namespace, the cycle tie-break and the declared-type list. Update the language reference, architecture, diagnostic codes, diagnostics contract, a new `docs/contracts/package-manifest.md`, the project instructions, the backlog and the master plan boxes.

## Left to the builder

Data structures, the file split in `compiler/names/`, message wording, test file layout, how the driver walks directories (links: see the [package manifest contract](../contracts/package-manifest.md#module-paths)).
