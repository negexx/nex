---
title: Modules
module: Language
status: partly
summary: One file is one module, imports bind names explicitly, and only `pub` crosses a file boundary.
order: 60
---
One source file defines one module. Its path below the package source root gives its name, so `src/network/http.nex` is `network.http`. A package has a manifest, `nex.toml`, naming the package and the source root (`src` by default). Every folder name and file stem below the root must be an identifier that is not a keyword or reserved word, or the file is rejected (`NX0306`). A standalone file may be a target with no manifest: it is one module named by its stem, and it can import only `std.fs`.

Modules contain items only at top level. Importing code runs no initialization. There is no textual inclusion, no wildcard import and no lookup based on argument types.

The examples that need more than one file are marked as not checked, because this page's build checks one file at a time.

## Name lookup order

For a bare name: the nearest lexical bindings, then the fields of the implicit receiver in a method, then generic parameters in scope, then module declarations and explicit imports, then the prelude. A method is not found by a bare name. A name in a type position is searched in generic parameters, then module declarations and imports, then the prelude. [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 2, will reject a name that is both a field and something outside the method.

## Names usable without an import

`bool`, the integer and float types, `void`, `str`, `String`, `View`, `ViewMut`, `Buffer`, `Option`, `Result`, `AllocError`, `Copy`, `Ordered`, `print`, `assert`, the cases `.some .none .ok .err` where the type is known, and `expect` inside a `test` block. `File` and `IoError` need `import std.fs.{File, IoError}`. A user declaration may take a prelude name such as `print`, and today it replaces it in its module.

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0301` | A name or module does not resolve |
| `NX0302` | A private item of another module is used |
| `NX0303` | A name is declared or imported twice |
| `NX0304` | An import cycle |
| `NX0305` | An import's first name could mean two things |
| `NX0306` | A file or folder name is not an identifier |

## import {status=checks group="Imports"}
```sig
import path
import path as name
import path.{item, item as name}
```
Binds names in the importing file only.

`import std.fs` binds the module `fs`. `import std.fs.{File}` binds the item and not the module name. An alias renames either form, but an alias cannot combine with a list. An empty list, a wildcard and commas missing from a list are syntax errors. A module and one of its items may share a name, because the braces select the item.

### Errors
- `NX0301`: no such module or item.
- `NX0303`: two imports, or an import and a declaration, bind one name.
- `NX0102`: a wildcard or a malformed list.

### Example
```nex check
import std.fs.{File as F, IoError}

fn open_close() throws(IoError) {
    let file = F.open("a.bin")?
    file.close()?
}
```

```nex check
import std.fs

fn open_close() throws(fs.IoError) {
    let file = fs.File.open("a.bin")?
    file.close()?
}
```

```nex fails=NX0301
import records
```

```nex fails=NX0303
import std.fs.{File}
import std.fs.{File}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `use std::fs::{File as F};` | `import std;` or `#include` | Nex imports files, not text |

## pub visibility {status=partly group="Visibility"}
```sig
pub fn  pub struct  pub enum  pub const  pub type  pub interface  pub field: T  pub import
```
A declaration is private to its file unless it says `pub`.

This covers functions, types, constants, aliases, interfaces, struct fields, methods and ordinary imports. Enum cases are as visible as their enum. A `main` function needs no `pub`. Using a private item of another module is `NX0302`, reported at the import line or at the use. There is no package-level visibility level yet (ruling 10).

### Errors
- `NX0302`.

### Example
```nex
// src/records.nex
fn helper() -> u32 { return 1 }
pub fn version() -> u32 { return 2 }

// src/main.nex
import records

fn main() {
    print(records.version())
    print(records.helper())   // NX0302
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `pub`, `pub(crate)` | `export` | Nex has two levels |

## pub import {status=partly group="Imports"}
```sig
pub import path.{name}
pub import path
```
Re-exports an imported name, so importers of this module may use it as if it were declared here.

`import api.{version}` works when `api` says `pub import version.{version}`. A name imported without `pub` is private to the module (`NX0302`). A type is identified by module path and name, so a public signature may name a type that its module imported privately, and callers need no import of their own to use it. `lib.nex` publishes the package's public declarations and re-exports.

### Errors
- `NX0301`: the module neither declares nor imports the name.
- `NX0302`: it imports the name without `pub`.

### Example
```nex
// src/version.nex
pub fn version() -> u32 { return 1 }

// src/api.nex
pub import version.{version}

// src/main.nex
import api.{version}

fn main() {
    print(version())
}
```

## Qualified access {status=checks group="Visibility"}
```sig
module.item      Type.member      value.member      .case
```
The left side of a dot decides what is searched.

A module gives its exported declarations. A type gives associated functions, such as `File.open`. A value gives fields and instance methods. A `static fn` has no receiver, so calling it on a value is `NX0301`. A contextual `.case` needs a known enum. There is no argument-dependent lookup: passing an `images.Image` never imports `images.save`.

### Errors
- `NX0301`.

### Example
```nex check
import std.fs.{File, IoError}

fn f() throws(IoError) {
    let file = File.open("a")?
    file.close()?
}
```

```nex fails=NX0301
import std.fs.{File, IoError}

fn f(file: File) throws(IoError) {
    let other = file.open("x.bin")?
}
```

## Duplicate declarations {status=checks group="Names"}
```sig
fn a() {}   fn a(x: u8) {}      // NX0303
```
Two declarations of one name in one scope are rejected, at the second one.

The scopes are a module (functions, types, constants, aliases, interfaces and imports), a block (the outermost block of a body includes the parameters), one declaration (parameters, generic parameters and pattern bindings) and one type (fields, cases and every method, from every file). Functions are not overloaded. The same name in two modules is valid, and a nested block may shadow an outer name.

### Errors
- `NX0303`.

### Example
```nex check
fn shadow(n: usize) {
    {
        let n: usize = 2
        print(n)
    }
    print(n)
}
```

```nex fails=NX0303
fn twice() {
    let n: usize = 1
    let n: usize = 2
}
```

```nex fails=NX0303
fn parse(input: View<u8>) -> u8 {
    return input[0]
}

fn parse(input: View<u8>, i: usize) -> u8 {
    return input[i]
}
```

## Unresolved names {status=checks group="Names"}
```sig
name      // NX0301 when nothing declares it
```
Every name must resolve to a declaration before it is used.

This covers variables, parameters, functions, types, cases, fields, module members, imports and attributes. A built-in member that the current library stubs do not describe, such as `u32.max`, does not resolve. Each missing name is reported once per place.

### Errors
- `NX0301`.

### Example
```nex check
const extra: usize = 2

fn size(input: View<u8>) -> usize {
    return input.len + extra
}
```

```nex fails=NX0301
fn size(input: View<u8>) -> usize {
    return input.len + extra
}
```

## const {status=checks group="Items"}
```sig
[pub] const name [: Type] = expression
```
Declares a compile-time value at module level or in a block.

The initializer must be a compile-time expression. It is built from literals, constants, operators, parentheses, numeric conversions, `len` of a constant array, and aggregate literals. Overflow and division by zero in an integer initializer are rejected. An unannotated literal constant takes the type of each use. See [operators](operators.html).

### Errors
- `NX0701`: not compile-time, or a cycle of constants.
- `NX0702`: overflow or division by zero.
- `NX0403`: a literal that does not fit.

### Example
```nex check
const block_size = 4_096
const capacity: usize = block_size * 2
```

```nex fails=NX0701
fn read_size() -> usize {
    return 4
}

const from_call = read_size()
```

## type alias {status=checks group="Items"}
```sig
[pub] type Name = Type
```
Gives another name to an existing type.

An alias is transparent. It does not create a new type, and containment through it counts. A cycle of aliases is rejected.

### Errors
- `NX0401`: an alias cycle.

### Example
```nex check
pub type Bytes = View<u8>

fn len_of(b: Bytes) -> usize {
    return b.len
}
```

```nex fails=NX0401
type A = B
type B = A
```

## test block {status=checks group="Items"}
```sig
test "description" { ... }
```
A named block that the test runner will execute, with `expect` supplied.

`test` is contextual and recognised only at the start of an item before a string. A test accepts `?` with any error type, and a propagated error fails the test. A production build omits test bodies. `nex test` does not exist yet, so `nex check` checks them and nothing runs them.

### Errors
- `NX0102`: `test` with no string.

### Example
```nex check
test "sum" {
    expect.equal(1 + 1, 2)
}
```

## Import cycles and ambiguous roots {status=partly group="Items"}
```sig
a imports b imports a      // NX0304
```
An import cycle is rejected, and so is an import whose first name could mean two things.

A module that imports itself is a cycle of one. A cycle is reported at the `import` line of the module whose path sorts last. Modules tied by several cycles get one diagnostic. A first path name that is both a module and a dependency package, or a module `std` of this package importing `std`, is `NX0305`. Ruling 29 decides that the message will advise renaming.

### Errors
- `NX0304`, `NX0305`.

### Example
```nex
// src/a.nex
import b

// src/b.nex
import a     // NX0304: b sorts last in the cycle
```

## Libraries and executables {status=partly group="Items"}
```sig
main in a module      lib.nex
```
A package with no `main` and no `lib.nex` is accepted as a library.

Checking never needs `main`. A `main` is needed only to build an executable, which does not exist yet. `lib.nex` publishes the public declarations and re-exports of the package, and other packages cannot reach an unexposed file.

### Example
```nex check
pub fn double(n: u32) -> u32 {
    return n + n
}
```

## Attributes {status=partly group="Items"}
```sig
@name      @name(arg, ...)
```
An attribute comes before an item or a struct member, and only `@repr(C)` and `@export(C)` are known.

Any other name is `NX0301`, including `@derive`. `nex build` takes `@export(C)` on a `pub` top-level function of a library and reports any other place or argument as `NX1004`, and an export in a package with `main` as `NX1001`; `nex check` does not check them yet. Where `@repr(C)` may appear is not specified for this version. Ruling 27 decides fixed places for `@repr`, `@derive`, `@export` and `@extern`.

### Errors
- `NX0301`: an unknown attribute.

### Example
```nex check
@repr(C)
struct Header { length: u8 }

@export(C) pub fn twice(x: u32) -> u32 {
    return x + x
}
```

```nex fails=NX0301
@frobnicate
struct Header { length: u8 }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `#[repr(C)]`, `#[no_mangle]` | `[[...]]`, `extern "C"` | `nex build` exports `@export(C)` for integers and `View<u8>` only, and a view needs `throws`; `@repr(C)` is not built |
