# Slice 4: Names and Modules Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `nex check` checks a package of several files: every name resolves to a declaration, is deferred to a later slice with a recorded reason, or gets an NX03xx diagnostic. It can print a module interface and a dependency graph.

**Architecture:** A new library `nex_names` (`compiler/names/`) reads a manifest from text, takes the parsed modules of a package, runs stages 3 to 7 of the spec over them with iterative walks, and returns symbols, per-module name uses, deferred lookups, dependency edges and ordered diagnostics. It never touches the file system. The `nex` driver finds and reads the files, parses them with `nex_frontend`, calls `nex_names`, and prints.

**Tech Stack:** C++23, CMake 3.28+, Ninja, CTest, GoogleTest (vcpkg), clang-format and clang-tidy 23.1.7.

**Spec:** [docs/specs/2026-12-17-slice-4-names-modules.md](../specs/2026-12-17-slice-4-names-modules.md). Read it before any task: the plan argues from it and does not repeat its rules.

## Global Constraints

- No change to any file under `compiler/frontend/`. Use its public headers only: `syntax.hpp`, `parser.hpp`, `lexer.hpp`, `token.hpp`, `diagnostic_list.hpp` (for `kDefaultMaxDiagnostics`, `kNoDiagnosticLimit`), `syntax_codes.hpp` (for `kErrorsNotReported`, NX0105).
- `nex_names` links `nex_frontend`, `nex_support` and `nex_options` and nothing else. No `<filesystem>`, `<fstream>` or other file access in `compiler/names/`.
- Namespace `nex::names` for the public API, `nex::names::detail` for the internal headers. Headers are included as `"names/<file>.hpp"`.
- No recursion anywhere in `compiler/names/` (clang-tidy `misc-no-recursion` must stay silent with no NOLINT). Every walk over expressions, statements, types and patterns uses an explicit stack; every chain of imports, aliases, constants or bindings is a loop with a visited state. Inputs of 100,000 elements must not overflow the default 1 MiB stack.
- IDs are dense indices (`ModuleId`, `SymbolId`, the frontend's IDs paired with a `ModuleId`), never pointers into growing storage.
- Output is deterministic: no output, diagnostic order or symbol numbering may depend on the iteration order of an unordered container or of the file system.
- C++ follows [cpp-style](../contracts/cpp-style.md). Every C++ task ends with the gate below, on `clang-cl-debug`. `tidy` runs once, in Task 11, not in the other tasks (owner, 17 December 2026).
- No new third-party dependency. `cmake -S . -B build/lib -G Ninja -DNEX_BUILD_TESTS=OFF` keeps building the libraries and the driver.
- Test first: each behaviour below has a test that fails before its code exists.
- A test written in an early task states the final behaviour of the slice, never a transitional one. Where a later task completes a rule (value members in Task 6), earlier tests avoid inputs whose outcome that task changes.
- Diagnostic messages are free text (spec, "Left to the builder"); tests match code, path and line, plus the exact strings this plan gives.
- Commands run on Windows in a shell where `vcvars64.bat` has run, `VCPKG_ROOT` is set and the LLVM 23.1.7 tools are first on `PATH`. There is no Python. Never push or merge.
- Commit (bash), with the attribution line of the session:

  ```bash
  git -c user.name="$(git log -1 --no-merges --format=%an)" -c user.email="$(git log -1 --no-merges --format=%ae)" commit -m "<message>" -m "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>"
  ```

**The gate** (every C++ task, after its tests pass):

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug
ctest --preset quick-clang-cl-debug
ctest --preset clang-cl-debug -R "<this task's slow suites>"
cmake --build --preset clang-cl-debug --target format-check
```

Expected: no warning, every test passes, `format-check` prints no finding. Report the output with the task.

## Review Focus

1. Entries under the source root that are not `.nex` files (`README.md`, `x.NEX`, an empty directory named `sub.nex`) are ignored, not read and not NX0306. Test: Task 8, `PackageCommand.EntriesThatAreNotNexFilesAreIgnored`.
2. A manifest written by a person: CRLF line endings, a trailing `# comment` after a value, tabs around `=`, blank lines and comment lines. All are accepted. Test: Task 1, `Manifest.AcceptsCrLfTabsAndTrailingComments`.
3. The same files give the same bytes whatever order the file system lists them in. Test: Task 9, `PackageCommand.OutputDoesNotDependOnCreationOrder`.
4. A parameter or local that shares its spelling with a function, a type or a module item is not a duplicate, and the body sees the innermost binding. Test: Task 5, `NamesBodies.ParameterMayShareANameWithAFunctionOrAType`.
5. An empty `.nex` file is a valid module: it gives no diagnostic and prints as `module <path>`. Test: Task 7, `NamesRender.EmptyModulePrintsItsLineOnly`.

---

## Decisions this plan takes where the spec leaves a choice

These are binding for every task. Task 10 records them in ADR 0011.

| # | Decision |
|---|---|
| D1 | `--emit=deps` line: the module path, then, if it imports any, ` -> ` and the imported module paths sorted in byte order, without repeats, joined by `, `. Standard modules (`std.fs`) are listed on the right; they get no line of their own. |
| D2 | A standalone file can import only `std.fs` paths: any other import path is NX0301, and a standalone file never gets NX0305. |
| D3 | A generic parameter is not in the expression lookup of the spec. When all four steps fail and the name is a generic parameter in scope, the use is deferred (`generic_type`), not NX0301. |
| D4 | A constraint, a conformance or the interface of an `impl` must name an interface or a built-in constraint. A name of another kind is deferred (`wrong_kind`); an absent name is NX0301. |
| D5 | Struct literal paths and case-pattern paths are looked up as type positions (generic parameters, module, prelude; locals do not hide them). A generic parameter there is deferred (`generic_type`). A non-struct literal path is deferred (`wrong_kind`). |
| D6 | On a built-in **type name**, a static member and a case resolve, a described instance member (`str.len`) is NX0301 (spec table), and an undescribed member is deferred (`library_member`). |
| D7 | Interface method signatures form the interface's member namespace: a repeated signature name is NX0303. A value whose type is an interface defers its members (`unknown_receiver`). |
| D8 | A duplicate binding (NX0303) stays out of its namespace and is not resolved further. A duplicate import still adds its dependency edge. |
| D9 | Stage 6 placement: a diagnostic is a signature diagnostic when its primary span lies in a parameter (name or type), the result type or the `throws` type of a function, method or interface signature, or in the name or type of a struct field, or in a payload type of an enum case. Names of functions, generic parameters, constraints, attributes and field defaults are not. |
| D10 | Diagnostic order: stage 1 diagnostics first (the manifest's, then per source file in byte order of its path inside the package); then per module in module-path order, by primary begin offset, ties in the order found. |
| D11 | Manifest: bytes that are not valid UTF-8, a control character (0x00 to 0x1F other than tab, LF and the CR of a CR LF, or 0x7F) anywhere, comments included, a UTF-8 byte order mark, a CR not followed by LF, and a `source` that is empty, starts or ends with `/`, has an empty segment, or holds `\` or `:` are NX0003 at their line. |
| D12 | `--emit=interface`: members inside a listed item appear only with `pub` (fields, struct methods, impl methods); enum cases and interface signatures always appear. Receiver words `edit`, `take` and `static` are written; no word and `read` are not. |
| D13 | Usage reasons keep their slice 3 words ("missing file", "more than one file given", "must come before the file"). Only the usage line changes. |
| D14 | An import's module path is one name use, at the span of its last segment. A plain `import a.b` always names the module `a.b`. `import std` alone names no module (NX0301). |

---

## Task 1: `nex_names` library, codes, identifiers, module paths and the manifest

**Files:**
- Create: `compiler/names/CMakeLists.txt`, `compiler/names/name_codes.hpp`, `compiler/names/identifier.hpp`, `compiler/names/identifier.cpp`, `compiler/names/manifest.hpp`, `compiler/names/manifest.cpp`
- Modify: `CMakeLists.txt` (`add_subdirectory(compiler/names)` after `compiler/frontend`)
- Modify: `tests/unit/CMakeLists.txt` (a `nex_add_names_test` function, the two tests)
- Test: `tests/unit/manifest_test.cpp`, `tests/unit/module_path_test.cpp`

**Interfaces:**
- Consumes: `nex::lex`, `nex::SourceMap`, `nex::Diagnostic`, `nex::DiagnosticCode`.
- Produces:

```cpp
// names/name_codes.hpp
namespace nex::names {
inline constexpr DiagnosticCode kBadPackage = DiagnosticCode::code<3>();
inline constexpr DiagnosticCode kUnresolvedName = DiagnosticCode::code<301>();
inline constexpr DiagnosticCode kPrivateItem = DiagnosticCode::code<302>();
inline constexpr DiagnosticCode kDuplicateDeclaration = DiagnosticCode::code<303>();
inline constexpr DiagnosticCode kImportCycle = DiagnosticCode::code<304>();
inline constexpr DiagnosticCode kAmbiguousRoot = DiagnosticCode::code<305>();
inline constexpr DiagnosticCode kNotAModulePath = DiagnosticCode::code<306>();
}
// names/identifier.hpp
namespace nex::names {
// An ASCII name that the lexer reads as exactly one ident token: not a keyword, a reserved word or "_".
[[nodiscard]] bool is_identifier(std::string_view text);
// "network/http.nex" -> "network.http". nullopt when the path does not end in ".nex" (case-sensitive)
// or a segment is not an identifier.
[[nodiscard]] std::optional<std::string> module_path_of(std::string_view relative_path);
// The NX0306 diagnostic, PathOnly at display_path.
[[nodiscard]] Diagnostic not_a_module_path(std::string_view display_path);
}
// names/manifest.hpp
namespace nex::names {
struct Manifest {
    std::string name;
    std::string source{"src"};
};
// Reads the manifest text of file (its path is the map's path for file). Every problem is one NX0003:
// at the line's span (line start to the byte before its LF or CR LF) or PathOnly at the file's path
// when name is missing. The first problem in line order is the one reported.
[[nodiscard]] std::expected<Manifest, Diagnostic> read_manifest(const SourceMap& map, FileId file);
}
```

`is_identifier` lexes the text in a private `SourceMap` with `nex::lex` and accepts exactly `[ident covering the whole text, eof]` with no diagnostic, and only ASCII bytes; this keeps the keyword table in the lexer. The manifest grammar (spec, Package and manifest, plus D11): lines are blank (spaces and tabs), a comment (`#` after optional blanks), `[package]` with optional blanks around it, or `key = "value"` with optional blanks around `=`, optional blanks and an optional `# comment` after the value. Keys are `name` and `source`, each at most once, only after `[package]`; `[package]` appears once. The value is a basic string with no `\`, no `"` inside and no byte below 0x20. The whole file must be valid UTF-8 (`first_invalid_utf8` of `support/utf8.hpp`) and hold no control character, comments included (D11): TOML forbids both, so accepting them would break "whatever it accepts means the same in TOML". Each is NX0003 at its line, in the same line order as the other problems.

`compiler/names/CMakeLists.txt`: `add_library(nex_names STATIC ...)`, `target_include_directories(nex_names PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")`, `target_link_libraries(nex_names PUBLIC nex_frontend nex_support nex_options)`. In `tests/unit/CMakeLists.txt`, `nex_add_names_test(name ...)` is `nex_add_frontend_test` linking `nex_names` in place of `nex_frontend`, honouring `nex_frontend_test_labels`.

- [ ] **Step 1: Write the failing tests**

`module_path_test.cpp`, suites `ModulePath` and `Identifier`:

```cpp
TEST(ModulePath, MapsRelativePathsToDottedNames)  // "a.nex"->"a", "network/http.nex"->"network.http", "x/y/z.nex"->"x.y.z"
TEST(ModulePath, RejectsSegmentsThatAreNotIdentifiers)
// nullopt for each: "type.nex", "my-file.nex", "1a.nex", "café.nex", "a.b.nex", "_.nex", "sizeof.nex",
// "a/.nex", "a.txt", "a.NEX", ".nex", "a//b.nex"
TEST(Identifier, AcceptsAsciiNamesAndRejectsWords)  // true: "_x", "x1", "Header"; false: "_", "fn", "where", "", "a b", "é"
TEST(ModulePath, NotAModulePathIsNx0306AtThePathWithNoRange)  // code NX0306, primary PathOnly{"pkg/src/my-file.nex"}
```

`manifest_test.cpp`, suite `Manifest` (each text added to a `SourceMap` as `pkg/nex.toml`):

```cpp
TEST(Manifest, ReadsNameAndDefaultsSourceToSrc)        // "[package]\nname = \"records\"\n" -> {records, src}
TEST(Manifest, AcceptsCrLfTabsAndTrailingComments)
// "# top\r\n\r\n[package]\r\nname=\"records\"\r\n  source =\t\"lib/src\"      # optional\r\n" -> {records, lib/src}
TEST(Manifest, MissingNameIsNx0003AtThePath)           // "[package]\nsource = \"src\"\n" and "" -> NX0003, PathOnly "pkg/nex.toml"
TEST(Manifest, EachRejectedLineIsNx0003AtThatLine)
// {text, line}: version key (3), name twice (3), [package] twice (2), "[dependencies]\n" (1),
// key before [package] (1), single quotes (2), backslash in value (2), name "1abc" (2), name "fn" (2),
// name "café" (2), source "../src" "./src" "/src" "src/" "a//b" "C:/src" "" (3 each),
// `name = "a" x` (2), "\xEF\xBB\xBF[package]\nname = \"a\"\n" (1), "[package]\rname = \"a\"\n" (1)
TEST(Manifest, RejectedLineSpanIsTheLineWithoutItsEnding)
// "[package]\nname = \"a\"\nversion = \"1\"\r\n" -> span begin 21, end 34
TEST(Manifest, InvalidUtf8AndControlCharactersAreNx0003AtTheirLine)
// {text, line}: "# \x01\n[package]\nname = \"a\"\n" (1), the same with "# \x7f" (1) and "# \xff" (1),
// "name = \"a\" # \x0c" (2), source = "a\x7fb" (3), source = "\xc3\x28" (3), source = "a<tab>b" (3)
TEST(Manifest, NonAsciiAndTabInACommentAreAccepted)    // "# caf\xc3\xa9\tx\n[package]\nname = \"a\"\n" -> {a, src}
```

- [ ] **Step 2: Run them to see them fail**

Run: `cmake --build --preset clang-cl-debug` — Expected: compile errors, `names/manifest.hpp` not found.

- [ ] **Step 3: Implement the files above with the signatures given**
- [ ] **Step 4: Run the tests**

Run: `ctest --preset clang-cl-debug -R "^(Manifest|ModulePath|Identifier)\."` — Expected: all pass.

- [ ] **Step 5: Run the gate, then commit**

```bash
git add CMakeLists.txt compiler/names tests/unit/CMakeLists.txt tests/unit/manifest_test.cpp tests/unit/module_path_test.cpp
# commit: "feat(names): nex_names library, manifest reader and module paths"
```

---

## Task 2: Package model, result types, built-ins, the context and declaration collection (stage 3)

**Files:**
- Create: `compiler/names/package.hpp`, `package.cpp`, `resolution.hpp`, `builtins.hpp`, `builtins.cpp`, `context.hpp`, `context.cpp`, `collect.hpp`, `collect.cpp`, `resolve.hpp`, `resolve.cpp` (all in `compiler/names/`)
- Modify: `compiler/names/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_fixture.hpp`, `tests/unit/names_collect_test.cpp`, `tests/unit/names_builtins_test.cpp`

**Interfaces:**
- Consumes: Task 1 codes; `SyntaxTree` accessors (`items`, `declaration_of`, `attributes_of`, `decl`, `fn`, `struct_decl`, `enum_decl`, `interface_decl`, `member`, `sig`, `list`, `span`).
- Produces the public contract that every later task and slice 5 read:

```cpp
// names/package.hpp
namespace nex::names {
struct ParsedModule {
    std::string path;   // dotted module path
    SyntaxTree tree;    // a parse with no lexical or syntax diagnostic
};
struct Package {
    std::vector<ParsedModule> modules;  // sorted by path in byte order, paths unique
    bool standalone{};                  // one file: only std.fs paths can be imported (D2)
};
[[nodiscard]] Package make_package(std::vector<ParsedModule> modules, bool standalone);  // sorts by path
}

// names/resolution.hpp
namespace nex::names {
struct ModuleId { std::uint32_t index{}; /* defaulted == and <=> */ };   // index into Package::modules
struct SymbolId { std::uint32_t index{}; /* defaulted == and <=> */ };   // index into Resolution::symbols

enum class SymbolKind : std::uint8_t {
    module, function, method, struct_type, enum_type, interface, type_alias, constant, field,
    enum_case, generic_param, param, local, self_value, import_binding, builtin_type, constraint,
    attribute, test_context,
};

using SymbolSite = std::variant<std::monostate, DeclId, FnId, StructId, EnumId, InterfaceId, ImplId,
                                MemberId, SigId, StmtId, ExprId, PatternId>;

struct Symbol {
    SymbolKind kind{SymbolKind::module};
    std::string name;                  // the spelling; a module's dotted path
    std::optional<ModuleId> module;    // the declaring module; nullopt for built-ins and std.fs
    std::optional<Span> name_span;     // nullopt for built-ins and package modules
    bool is_pub{};                     // built-ins: true
    bool is_static{};                  // a method with no receiver
    std::optional<SymbolId> parent;    // see the table below
    SymbolSite site;                   // see the table below
    std::uint32_t index{};             // position in its list (parameter, generic, case, import item)
    std::optional<SymbolId> target;    // import_binding: the declaration bound, chains followed; nullopt: poisoned
};

enum class DeferReason : std::uint8_t {
    unknown_receiver, leading_dot_case, generic_type, result_value, wrong_kind, library_member, later_rule,
};
struct Resolved { SymbolId symbol; };   // each with a defaulted ==
struct Deferred { DeferReason reason{}; };
struct Failed {};                       // reported, or a poisoned binding: nothing more to say
using Outcome = std::variant<Resolved, Deferred, Failed>;

enum class UseKind : std::uint8_t {
    path, member, context_case, literal_field, constraint, import_path, import_item, attribute, self_value,
};
struct NameUse {
    UseKind kind{};
    Span name;          // the name token; (module, name.begin) is unique
    Outcome outcome;
};

using DeferredNode = std::variant<std::monostate, ExprId, PatternId>;   // monostate: a constraint path
struct DeferredLookup {
    ModuleId module;
    DeferredNode node;  // the PathExpr, Member, ContextCase, StructLiteral or CasePattern
    Span name;
    std::string member; // the spelling of name
    DeferReason reason{};
};
struct DependencyEdge {
    ModuleId from;
    SymbolId to;        // a module symbol: a package module or std.fs
    DeclId import;      // the import declaration in from (inner, under attributes)
};
struct ModuleResolution {
    std::string path;
    SymbolId symbol;              // the module's own symbol
    std::vector<SymbolId> scope;  // the module namespace in source order, duplicates left out
    std::vector<NameUse> uses;    // ascending name.begin after resolve
};
struct Resolution {
    std::vector<Symbol> symbols;
    std::vector<ModuleResolution> modules;   // parallel to Package::modules
    std::vector<DeferredLookup> deferred;    // module order, then name.begin
    std::vector<DependencyEdge> edges;       // module order, then source order of the imports
    bool signatures_rejected{};              // stage 6 stopped before the bodies
    std::vector<Diagnostic> diagnostics;     // ordered (D10) and limited
};
[[nodiscard]] std::optional<NameUse> use_at(const ModuleResolution& module, std::uint32_t begin) noexcept;
[[nodiscard]] const Symbol& symbol(const Resolution& resolution, SymbolId id) noexcept;
}

// names/resolve.hpp
namespace nex::names {
// Stages 3 to 7 of the spec. max_diagnostics as for parse: kNoDiagnosticLimit keeps all; when some
// are left out, one NX0105 note (severity note, "N further errors were not reported", "1 further
// error was not reported") at the first one left out ends the list.
[[nodiscard]] Resolution resolve(const SourceMap& map, const Package& package,
                                 std::size_t max_diagnostics = kDefaultMaxDiagnostics);
}
```

Symbol fields by kind (who creates it in brackets):

| Kind | parent | site | index | Notes |
|---|---|---|---|---|
| module [T2] | none | monostate | 0 | `name` is the path; package modules have `module` set to themselves; `std.fs` has none |
| function [T2] | none | FnId | 0 | |
| struct_type, enum_type, interface [T2] | none | StructId, EnumId, InterfaceId | 0 | |
| type_alias, constant [T2] | none | DeclId (inner) | 0 | |
| field [T2] | the struct | MemberId | 0 | `is_pub` from the field |
| method [T2 body, T4 impl] | the struct, or the impl's target type | MemberId (SigId for an interface) | 0 | `is_static` for `static`; `module` is the module of the struct or of the impl |
| enum_case [T2] | the enum | EnumId | case position | `is_pub` = the enum's |
| import_binding [T2, target T3] | none | DeclId (inner) | item position, 0 for a plain or aliased import | `is_pub` = the import's `pub` |
| generic_param, param [T4] | the function, method, struct or enum | FnId, SigId, StructId or EnumId | position | |
| self_value [T4] | the method | MemberId | 0 | one per method with a receiver |
| local [T5] | none | StmtId (let, var, const, for), PatternId, or ExprId (catch capture) | 0 | |
| builtin_type, constraint, attribute, test_context, built-in function/field/method/case [T2] | the type for a member or case; the `std.fs` module for `File` and `IoError` | monostate | 0 | `module` none |

`names/builtins.hpp` exposes the table as constexpr data (`enum class BuiltinHome : std::uint8_t { prelude, std_fs, hidden }`; `struct BuiltinMember { std::string_view name; bool method{}; bool is_static{}; std::string_view result; std::string_view error; }`; `struct BuiltinType { std::string_view name; BuiltinHome home{}; bool numeric{}; std::span<const BuiltinMember> members; std::span<const std::string_view> cases; }`; `struct BuiltinFunction { std::string_view name; std::string_view result; }`) and `[[nodiscard]] std::span<const BuiltinType> builtin_types() noexcept`, `builtin_functions()`, `builtin_constraints()` (`Copy`, `Ordered`), `builtin_attributes()` (`repr`, `export`). Exact content, from the spec's table and the reference appendix:

- Prelude types in this order: `bool i8 i16 i32 i64 u8 u16 u32 u64 isize usize f32 f64 void str String View ViewMut Buffer Option Result AllocError` (22); `numeric` for the ten integer and two float types.
- `str`: `len` (field, `usize`), `bytes` (method, `View`). `View`: `len`, `get` (`Option`). `ViewMut`: `len`. `Buffer`: `len`, `get` (`Option`), `clear` (`void`), `try_reserve` (`void`, error `AllocError`), `push_reserved` (`void`), `try_push` (`void`, error `AllocError`). `Option` cases `some none`; `Result` cases `ok err`.
- `std.fs`: `File` with `open` (static, `File`, error `IoError`) and `close` (method, `void`, error `IoError`); `IoError` with none.
- Hidden (never found by name): `[T; n]` with `len`, `get` (`Option`); `expect` with `error` (`void`), `equal` (`void`).
- Functions `print`, `assert`, both `void`. The test context `expect` (kind `test_context`) has the hidden type `expect`.

`names/context.hpp` (internal; each later task adds its own members and functions to it):

```cpp
namespace nex::names::detail {
enum class Placement : std::uint8_t { other, signature };   // D9
struct Report { ModuleId module; std::uint64_t sequence{}; Placement placement{}; Diagnostic diagnostic; };
struct Context {
    std::reference_wrapper<const SourceMap> map;
    std::reference_wrapper<const Package> package;
    Resolution result;
    std::vector<Report> reports;
    // tables: builder's choice, never iterated for output
};
[[nodiscard]] Context make_context(const SourceMap& map, const Package& package);  // module symbols, ModuleResolution rows, built-ins
[[nodiscard]] const SyntaxTree& tree(const Context& context, ModuleId module) noexcept;
[[nodiscard]] Span span_in(const Context& context, ModuleId module, LocalSpan local) noexcept;
[[nodiscard]] std::string_view spelling(const Context& context, ModuleId module, LocalSpan local);
[[nodiscard]] std::string_view spelling(const Context& context, Span span);
// add_symbol also indexes (module, kind, site, index) when module and site are set. The site alone is not
// a key: a function and its parameters share an FnId, an enum and its cases an EnumId, a method and its
// self a MemberId, and the items of one import a DeclId.
SymbolId add_symbol(Context& context, Symbol symbol);
[[nodiscard]] std::optional<SymbolId> declared_symbol(const Context& context, ModuleId module, SymbolKind kind,
                                                      SymbolSite site, std::uint32_t index = 0);
[[nodiscard]] Diagnostic error(DiagnosticCode code, std::string message, Span primary,
                               std::vector<RelatedLocation> related = {}, std::optional<std::string> help = std::nullopt);
void report(Context& context, ModuleId module, Diagnostic diagnostic, Placement placement = Placement::other);
void record_use(Context& context, ModuleId module, UseKind kind, Span name, Outcome outcome);
void defer(Context& context, ModuleId module, UseKind kind, DeferredNode node, Span name, DeferReason reason);  // use + DeferredLookup
[[nodiscard]] std::optional<SymbolId> module_binding(const Context& context, ModuleId module, std::string_view name);
[[nodiscard]] std::optional<SymbolId> bind_module_name(Context& context, ModuleId module, SymbolId symbol);  // existing on clash
[[nodiscard]] std::optional<SymbolId> member_of(const Context& context, SymbolId type, std::string_view name);
[[nodiscard]] std::optional<SymbolId> add_member(Context& context, SymbolId type, SymbolId member);  // existing on clash, kept
void replace_member(Context& context, SymbolId type, SymbolId member);
[[nodiscard]] std::optional<SymbolId> prelude(const Context& context, std::string_view name, bool in_test);
[[nodiscard]] std::optional<SymbolId> builtin(const Context& context, std::string_view type_name);  // any built-in type, hidden ones included
[[nodiscard]] std::optional<SymbolId> std_module(const Context& context, std::string_view path);    // "std.fs" only
[[nodiscard]] std::optional<ModuleId> find_module(const Context& context, std::string_view path);
[[nodiscard]] bool earlier(const Context& context, SymbolId first, SymbolId second) noexcept;  // D10 order of the names; built-ins first
[[nodiscard]] bool has_signature_error(const Context& context) noexcept;
void finish(Context& context, std::size_t max_diagnostics);  // orders (D10), limits, sorts uses and deferred
}
// names/collect.hpp
namespace nex::names::detail { void collect_declarations(Context& context); }  // stage 3
```

`resolve` in this task: `make_context`, `collect_declarations`, `finish`. Later tasks insert their stage calls in `resolve.cpp` in this final order: `resolve_imports`, `report_cycles` (T3); `resolve_signatures` (T4); `resolve_signature_lengths` (T5); then `if (has_signature_error) result.signatures_rejected = true; else resolve_bodies` (T4 adds the gate, T5 the call).

Collection (spec, Declarations and scopes): module namespace for functions, structs, enums, aliases, interfaces, constants and every import binding (plain: last segment; `as c`: `c`; list: each item's alias or name); member namespaces for struct fields and body methods, enum cases, interface signatures (D7). A clash is NX0303 at the second name in source order, related at the first, message "`<name>` is already declared in this scope", related message "first declared here". A struct field clash is `Placement::signature` (D9). `test`, `impl` and `comptime assert` bind nothing. `ErrorDecl` items cannot occur (the driver never resolves a tree with syntax errors).

`tests/unit/names_fixture.hpp` (header-only, `namespace names_fixture`):

```cpp
struct Module { std::string path; std::string text; };
struct Checked { nex::SourceMap map; nex::names::Package package; nex::names::Resolution resolution; };
// Adds each text as "src/<path with '.' as '/'>.nex", parses it (ADD_FAILURE on any parse diagnostic),
// then make_package and resolve.
[[nodiscard]] Checked check(std::vector<Module> modules, bool standalone = false,
                            std::size_t max_diagnostics = nex::kDefaultMaxDiagnostics);
[[nodiscard]] Checked check_one(std::string text);   // one module "main", not standalone
struct Reported { std::string code; std::string module; std::uint64_t line{}; /* defaulted == */ };
[[nodiscard]] std::vector<Reported> reported(const Checked& checked);  // in order; PathOnly: module "", line 0
// The use at the n-th whole-word match of needle in module's text (ADD_FAILURE when there is none).
[[nodiscard]] nex::names::NameUse use_of(const Checked& checked, std::string_view module,
                                         std::string_view needle, std::size_t occurrence = 0);
[[nodiscard]] const nex::names::Symbol& resolved(const Checked& checked, const nex::names::NameUse& use);  // ADD_FAILURE unless Resolved
[[nodiscard]] std::optional<nex::names::DeferReason> deferred_reason(const Checked& checked, std::string_view module,
                                                                     std::string_view needle, std::size_t occurrence = 0);
```

- [ ] **Step 1: Write the failing tests**

`names_builtins_test.cpp`, suite `NamesBuiltins`:

```cpp
TEST(NamesBuiltins, PreludeTypesAreTheTwentyTwoOfTheAppendixInOrder)
TEST(NamesBuiltins, NumericTypesAreTheIntegersAndFloats)            // 12, bool and void not numeric
TEST(NamesBuiltins, FileAndIoErrorLiveInStdFsNotInThePrelude)
TEST(NamesBuiltins, MembersAndCasesAreThoseOfTheSpecTable)          // Buffer: 6 members in the order above; File.open static, result File, error IoError
TEST(NamesBuiltins, EmptyPackageHasEveryBuiltinSymbolAndNoDiagnostic) // check({}) -> diagnostics empty, a builtin_type symbol "usize", a module symbol "std.fs"
```

`names_collect_test.cpp`, suite `NamesCollect` (module `main` unless said):

```cpp
TEST(NamesCollect, SecondFunctionOfOneNameIsNx0303)
// "fn parse(input: View<u8>) -> u8 {\n    return input[0]\n}\n\nfn parse(input: View<u8>, i: usize) -> u8 {\n    return input[i]\n}\n"
// -> {NX0303, main, 5}; related line 1, "first declared here"
TEST(NamesCollect, ImportAndDeclarationShareTheModuleNamespace)
// records: "pub fn version() -> u32 {\n    return 2\n}\n"; main: "import records.{version}\nfn version() -> u32 {\n    return 1\n}\n" -> {NX0303, main, 2}
TEST(NamesCollect, TwoImportsThatBindOneNameAreNx0303AtTheSecond)   // the duplicate_import_name corpus files without header -> {NX0303, main, 2}
TEST(NamesCollect, EveryKindOfDeclarationSharesTheNamespace)        // struct X/enum X, const X/fn X, type X/interface X -> NX0303 on the second line
TEST(NamesCollect, TestImplAndComptimeAssertBindNothing)
// "test \"a\" { }\ntest \"a\" { }\ncomptime assert(true)\ncomptime assert(true)\ninterface Show {\n    fn show() -> u8\n}\nstruct A { }\nimpl Show for A { }\nimpl Show for A { }\n" -> none
TEST(NamesCollect, FieldAndMethodShareTheMemberNamespace)
// "struct S {\n    a: u8,\n    fn a() -> u8 {\n        return 1\n    }\n}\n" -> {NX0303, main, 3}
TEST(NamesCollect, RepeatedCaseAndRepeatedSignatureAreNx0303)        // "enum E { x, x }" -> line 1; interface with two "fn f()" lines -> second line
TEST(NamesCollect, ScopeListsTheModuleNamespaceInSourceOrder)       // scope names {"records","Header","limit"} for an import, a struct and a const
TEST(NamesCollect, SymbolsSharingASiteAreFoundByKindAndIndex)
// make_context + collect_declarations on "import records.{x, y}\nenum E { a, b }\n":
// declared_symbol(enum_type, EnumId) is E, (enum_case, EnumId, 0) is a, (enum_case, EnumId, 1) is b,
// (import_binding, DeclId, 0) is x, (import_binding, DeclId, 1) is y
TEST(NamesCollect, DiagnosticsAreOrderedByModulePathThenOffset)
// modules "b" and "a", each "fn x() { }\nfn x() { }\n" -> {NX0303,a,2},{NX0303,b,2}
TEST(NamesCollect, PackageLimitKeepsTheFirstAndEndsWithOneNote)
// same, max_diagnostics 1 -> {NX0303,a,2},{NX0105,b,2}; the note's severity note, message "1 further error was not reported"; max 0 keeps both, no note
```

- [ ] **Step 2: Run them to see them fail** — `cmake --build --preset clang-cl-debug`: compile errors.
- [ ] **Step 3: Implement the headers above, `builtins.cpp`, `context.cpp`, `collect.cpp`, `package.cpp`, `resolve.cpp`**
- [ ] **Step 4: Run** `ctest --preset clang-cl-debug -R "^Names(Builtins|Collect)\."` — Expected: pass.
- [ ] **Step 5: Gate, then commit** — `feat(names): package model, symbols, built-ins and declaration collection`

---

## Task 3: Imports, re-exports, the dependency graph and cycles (stage 4)

**Files:**
- Create: `compiler/names/lookup.hpp`, `lookup.cpp`, `imports.hpp`, `imports.cpp`, `cycles.hpp`, `cycles.cpp`
- Modify: `compiler/names/resolve.cpp`, `compiler/names/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_import_test.cpp`, `tests/unit/names_import_depth_test.cpp` (label `slow`)

**Interfaces:**
- Consumes: Task 2 context functions.
- Produces:

```cpp
// names/lookup.hpp
namespace nex::names::detail {
// A symbol seen from a module: built-ins, the same module, or pub.
[[nodiscard]] bool is_visible(const Context& context, SymbolId symbol, ModuleId from) noexcept;
enum class Access : std::uint8_t { found, private_item, absent };
struct ModuleMember {
    Access access{Access::absent};
    std::optional<SymbolId> binding;  // what the module's namespace holds (a declaration or an import binding)
    std::optional<SymbolId> target;   // the declaration, chains followed; nullopt when poisoned
};
// Looks name up in a module symbol (package module or std.fs) as seen from `from`. Never reports.
[[nodiscard]] ModuleMember module_member(const Context& context, SymbolId module, std::string_view name, ModuleId from);
}
// names/imports.hpp
namespace nex::names::detail { void resolve_imports(Context& context); }
// names/cycles.hpp
namespace nex::names::detail { void report_cycles(Context& context); }
```

`resolve_imports`, for each module in order and each import in source order: the module path (D14) gives NX0301 "module `<path>` does not exist" at the span from its first to its last segment when it names no module (also in a standalone package for any non-`std.fs` path, D2); NX0305 at the import declaration's span when the package has a module `std` or `std.*` and the path starts with `std` (not in a standalone package); otherwise one `import_path` use, resolved to the module symbol, and one `DependencyEdge` (D8: duplicates too). Items: one `import_item` use per item; absent is NX0301 at the item, private is NX0302 at the item with related at the binding's name ("declared here without pub"). A failed path, a failed item or NX0305 poisons the binding (`target` nullopt, use `Failed` with no further report). Chains follow `pub import` bindings to a declaration with an explicit stack and four states (unresolved, in progress, resolved, poisoned); a chain that re-enters a binding in progress poisons every binding on the stack silently (it runs through an import cycle, which `report_cycles` reports).

`report_cycles`: edges between package modules only, strongly connected components by an iterative Tarjan; for each component with a cycle (two or more modules, or a self-import): the module M whose path sorts last; distances to M by breadth-first search on reversed edges inside the component; the reported import is M's import whose target has the least distance, ties first in source order; the related locations are the imports of the cycle from that target back to M (at each step the first import in source order whose target is one step closer), message "the cycle continues here". NX0304 is at the import declaration's span (inner declaration), message "import cycle: `<M>` -> ... -> `<M>`".

- [ ] **Step 1: Write the failing tests**, suite `NamesImports` (texts without corpus headers):

```cpp
TEST(NamesImports, PlainImportBindsTheLastSegment)        // "import network.http\n": scope binding "http", target = module symbol "network.http"
TEST(NamesImports, AliasedImportBindsTheAlias)            // "import network.http as web\n" -> binding "web"
TEST(NamesImports, ListImportBindsTheItemsNotTheModule)   // "import records.{payload, DecodeError as Error}\n" -> bindings payload, Error; none called records
TEST(NamesImports, PathThatNamesNoModuleIsNx0301)          // "import nothing\n" -> {NX0301,main,1}; "import network\n" with only network.http -> {NX0301,main,1}
TEST(NamesImports, MissingItemIsNx0301AtTheItem)           // "import records.{nothing}\n" -> {NX0301,main,1}
TEST(NamesImports, PrivateDeclarationIsNx0302)             // records "fn helper() -> u32 {\n    return 1\n}\n"; "import records.{helper}\n" -> {NX0302,main,1}, related records line 1
TEST(NamesImports, PrivateImportIsNx0302)                  // the reference api/main/version example -> {NX0302,main,1}
TEST(NamesImports, PubImportReExportsAndChainsAreFollowed) // a: "pub import b.{x}", b: "pub import c.{x}", c: "pub fn x() { }", main: "import a.{x}" -> no diagnostic, main's x target is c's function
TEST(NamesImports, PubImportOfAModuleReExportsTheModuleName) // api: "pub import decoder\n"; main: "import api.{decoder}\n" -> target module decoder
TEST(NamesImports, StdFsIsTheOneStandardModule)
// "import std.fs.{File, IoError}" ok; "import std.fs" binds fs; "import std" NX0301; "import std.io" NX0301; "import std.fs.{Missing}" NX0301
TEST(NamesImports, PackageModuleStdMakesStdImportsNx0305) // modules std ("pub fn f() { }") and main ("import std.fs.{File}") -> {NX0305,main,1}
TEST(NamesImports, StandaloneFileImportsOnlyStd)           // standalone "t": "import other\n" -> {NX0301,t,1}; "import std.fs.{File}\n" -> none; standalone "std" with "import std.fs\n" -> none
TEST(NamesImports, EdgesListEveryImportOfAPackageModule)   // "import records.{nothing}\nimport records\n" -> two edges main->records (and one NX0301)
TEST(NamesImports, ImportUsesAreRecordedAtTheirNames)      // use_of(main, "http").kind == import_path, Resolved module
```

Suite `NamesCycles`:

```cpp
TEST(NamesCycles, TwoModulesAreReportedInTheOneThatSortsLast) // a: "import b\n", b: "import a\n" -> {NX0304,b,1}, one related at a line 1
TEST(NamesCycles, ThreeModulesAreReportedAtTheImportOfC)       // a->b->c->a -> {NX0304,c,1}
TEST(NamesCycles, SelfImportIsACycle)                          // a: "import a\n" -> {NX0304,a,1}
TEST(NamesCycles, ShortestCycleThroughTheLastModuleWins)      // c: "import a\nimport b\n", a: "import b\n", b: "import c\n" -> {NX0304,c,2}
TEST(NamesCycles, TiesGoToTheFirstImportInSourceOrder)        // c: "import b\nimport a\n", a: "import c\n", b: "import c\n" -> {NX0304,c,1}, related b line 1
TEST(NamesCycles, EachComponentIsReportedOnce)                // a<->b and c<->d -> {NX0304,b,1},{NX0304,d,1}
TEST(NamesCycles, ReExportChainThroughACycleIsSilent)         // a: "pub import b.{x}", b: "pub import a.{x}", main: "import a.{x}" -> only {NX0304,b,1}
```

`names_import_depth_test.cpp`, suite `NamesImportDepth` (slow), modules `m000000` to `m099999`:

```cpp
TEST(NamesImportDepth, RingOfOneHundredThousandModulesIsOneNx0304) // m_i: "import m_{i+1}", last imports m000000 -> exactly {NX0304,m099999,1}
TEST(NamesImportDepth, ReExportChainOfOneHundredThousandModulesResolves)
// m_i: "pub import m_{i+1}.{x}", m099999: "pub fn x() { }", main: "import m000000.{x}" -> none; target is m099999's function
```

- [ ] **Step 2: Run to fail; Step 3: implement; Step 4:** `ctest --preset clang-cl-debug -R "^Names(Imports|Cycles|ImportDepth)\."` passes.
- [ ] **Step 5: Gate (slow suite `NamesImportDepth`), then commit** — `feat(names): imports, re-exports, dependency edges and import cycles`

---

## Task 4: Signatures, types, impls, attributes and the stage 6 gate (stages 5 and 6)

**Files:**
- Create: `compiler/names/types.hpp`, `types.cpp`, `signatures.hpp`, `signatures.cpp`
- Modify: `compiler/names/context.hpp`, `context.cpp`, `resolve.cpp`, `CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_signature_test.cpp`, `tests/unit/names_signature_depth_test.cpp` (slow)

**Interfaces:**
- Consumes: Tasks 2 and 3 (`module_member`, `is_visible`).
- Produces:

```cpp
// names/types.hpp
namespace nex::names::detail {
struct TypeScope { std::vector<SymbolId> generics; };   // searched last to first
// Resolves every NamedType under root (explicit stack): each path segment is a `path` use; a
// module prefix goes through module_member; the last segment must be a struct, enum, alias,
// interface, built-in type or generic parameter, else NX0301 "`<name>` is not a type". NX0302 for a
// private one with related at its name. Returns the length expressions of the ArrayTypes found, in
// source order, unresolved.
[[nodiscard]] std::vector<ExprId> resolve_type(Context& context, ModuleId module, TypeId root,
                                               const TypeScope& scope, Placement placement);
// Constraint, conformance and impl interface paths: interface or built-in constraint resolves;
// another kind is deferred wrong_kind with node monostate (D4); absent is NX0301.
[[nodiscard]] Outcome resolve_constraint(Context& context, ModuleId module, const Path& path, const TypeScope& scope);
// The symbol a NamedType's path resolved to (aliases not followed); nullopt for an ArrayType, an
// unresolved path or a type node never resolved.
[[nodiscard]] std::optional<SymbolId> named_type_symbol(const Context& context, ModuleId module, TypeId type) noexcept;
struct AliasEnd { SymbolId type; ModuleId module; TypeId node; };   // the last written type of the chain
// Follows type aliases with a loop and a visited set; nullopt for a cycle or an unresolved target.
[[nodiscard]] std::optional<AliasEnd> follow_aliases(const Context& context, SymbolId alias);
}
// names/signatures.hpp
namespace nex::names::detail {
struct FnInfo {
    SymbolId symbol;                       // the function or method
    std::vector<SymbolId> params;
    TypeScope types;                       // enclosing type's generics, then the function's
    std::optional<SymbolId> self_type;     // struct or enum of the body, or the impl's target base
    std::optional<SymbolId> self_value;    // the self symbol; set for a method with a receiver
    bool self_generic{};                   // the impl's target has type arguments
};
struct PendingLength { ModuleId module; ExprId length; Placement placement{}; };
void resolve_signatures(Context& context);
[[nodiscard]] const FnInfo* fn_info(const Context& context, ModuleId module, FnId fn) noexcept;  // nullptr: not a function of the package
[[nodiscard]] std::span<const PendingLength> pending_lengths(const Context& context) noexcept;
[[nodiscard]] std::optional<SymbolId> impl_target(const Context& context, ModuleId module, ImplId impl) noexcept;  // base type after aliases
// Names that only impls with type arguments supply for a base type (spec: deferred, generic_type).
[[nodiscard]] bool generic_impl_supplies(const Context& context, SymbolId type, std::string_view name);
}
```

`fn_info` returns a pointer because "not a function of the package" is the normal case for interface signatures; callers treat `nullptr` as absent (an `std::optional<std::reference_wrapper<const FnInfo>>` is also acceptable).

`resolve_signatures` runs in two passes over every module (attributes unwrapped with `declaration_of` and `attributes_of`). Pass 1 resolves the target of every type alias in the package. Pass 2 does everything else, per module and item in source order. Without pass 1, an `impl I for A` written before `type A = S`, or in a module that sorts before the alias, would not reach `S`. Pass 2:
- attributes of items and struct members: `repr` and `export` resolve to their `attribute` symbols (`attribute` use); any other name is NX0301 "unknown attribute `@<name>`" at the name. Arguments are not resolved.
- functions, struct and impl methods, interface signatures: generic parameters (`generic_param` symbols, NX0303 for a repeat, `Placement::other`), their constraints, parameters (`param` symbols, NX0303 for a repeat, `Placement::signature`), parameter, result and `throws` types with `Placement::signature`. The `from` name is not looked up. A method with a receiver gets a `self_value` symbol.
- structs: generics, conformance, field types (`signature`); enums: generics, conformance, payload types (`signature`); aliases: nothing more (pass 1 did the target); constants: the annotation (`other`).
- impls: the interface path, the target type (`other`); then each method gets a `method` symbol (module = the impl's module, parent = `impl_target`). A target with type arguments, an array or a generic parameter adds nothing to a member namespace and records each method name for `generic_impl_supplies` (spec, Declarations and scopes). Otherwise `add_member`; on a clash the later of the two in D10 order is NX0303, the earlier stays (`replace_member` when the new one is earlier); a clash with a built-in member has no related location.
- array lengths of every type resolved here go to `pending_lengths` with the placement of the type.

`resolve.cpp` gains the stage 6 gate: after stage 5, `if (has_signature_error(ctx)) { ctx.result.signatures_rejected = true; }` else stage 7 (added by Task 5).

- [ ] **Step 1: Write the failing tests**, suite `NamesSignatures`:

```cpp
TEST(NamesSignatures, UnresolvedParameterTypeRejectsTheSignature)  // "fn f(x: Missing) {\n    undefined_name()\n}\n" -> only {NX0301,main,1}; signatures_rejected
TEST(NamesSignatures, ResultThrowsFieldAndPayloadAreSignaturePositions) // one test each -> NX0301 on its line and signatures_rejected
TEST(NamesSignatures, ConstraintAliasAndConstAnnotationAreNot)    // "fn f<T: Missing>() { }" etc. -> NX0301, signatures_rejected false
TEST(NamesSignatures, NameThatIsNotATypeIsNx0301)                  // "fn f(x: print) { }" and "fn f(x: Copy) { }" -> {NX0301,main,1}
TEST(NamesSignatures, PrivateImportedTypeThroughItsModuleIsNx0302)
// header: "pub struct Header { pub length: u8 }\n"; api: "import header.{Header}\n\npub fn parse(input: View<u8>) -> Header {\n    return Header { length: input[0] }\n}\n";
// main: "import api\n\nfn show(h: api.Header) {\n    print(h.length)\n}\n" -> {NX0302,main,3}, related api line 1
TEST(NamesSignatures, PublicTypeImportedFromItsModuleResolves)    // main: "import header.{Header}\n\nfn show(h: Header) {\n    print(h.length)\n}\n" -> none
TEST(NamesSignatures, ModuleQualifiedTypeResolves)                // throws(records.DecodeError): use "DecodeError" resolves to the enum of records
TEST(NamesSignatures, GenericsAndBuiltinConstraintsResolve)       // "fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n    return a\n}\n" -> none; "T" use is generic_param
TEST(NamesSignatures, RepeatedGenericIsNx0303ButNotASignatureError) // "fn f<T, T>() { }" -> {NX0303,main,1}, rejected false
TEST(NamesSignatures, RepeatedParameterIsASignatureError)        // "fn f(a: u8, a: u8) { }" -> {NX0303,main,1}, rejected true
TEST(NamesSignatures, ConstraintOfTheWrongKindIsDeferred)        // "fn f<T: u8>() { }" -> none; use "u8" deferred wrong_kind
TEST(NamesSignatures, ImplMethodClashesWithABodyMethod)          // struct S with "fn show() -> u8", impl Show for S with "fn show() -> u8" -> NX0303 at the impl method line
TEST(NamesSignatures, ClashAcrossFilesIsReportedAtTheLaterInDiagnosticOrder) // impl in module "a" (imports b.{S, Show}), struct S with method show in "b" -> NX0303 in b at the method line
TEST(NamesSignatures, ImplsOfTypeArgumentTargetsDoNotClash)      // impl Show for Box<u8> and for Box<u16>, each "fn show() -> u8" -> none
TEST(NamesSignatures, ImplMayPrecedeTheAliasItUses)
// struct S with method f, then "impl I for A { fn f() ... }", then "type A = S" -> NX0303 at the impl method
TEST(NamesSignatures, ImplReachesAnAliasOfAModuleThatSortsLater)
// a: "import b.{A, I}\n\nimpl I for A {\n    pub fn f() -> u8 {\n        return 1\n    }\n}\n"
// b: "pub struct S {\n    pub fn f() -> u8 {\n        return 1\n    }\n}\npub type A = S\npub interface I {\n    fn f() -> u8\n}\n"
// -> {NX0303,b,2}, related a line 4
TEST(NamesSignatures, ImplForABuiltinTypeAddsAndClashes)         // impl Show for u8 { fn show ... } -> none; impl Measure for str { fn len() -> usize ... } -> NX0303 at len, no related
TEST(NamesSignatures, UnknownAttributeIsNx0301AtItsName)         // the unknown_attribute corpus file without header -> {NX0301,main,1}; "struct S {\n    @bogus\n    a: u8,\n}\n" -> {NX0301,main,2}
TEST(NamesSignatures, KnownAttributesAndTheirArgumentsAreAccepted) // "@repr(C)\nstruct H { a: u8 }\n@export(C)\nfn f() { }\n" -> none
TEST(NamesSignatures, FromClauseIsNotLookedUp)                   // "fn pick(a: View<u8>, b: View<u8>) -> View<u8> from nothing {\n    return a\n}\n" -> none
```

`names_signature_depth_test.cpp`, suite `NamesSignatureDepth` (slow):

```cpp
TEST(NamesSignatureDepth, ImplThroughAnAliasChainOfOneHundredThousandReachesTheType)
// "type A0 = A1" ... "type A99999 = S", struct S with "fn f() -> u8", impl I for A0 with "fn f() -> u8" -> one NX0303 at the impl's method
TEST(NamesSignatureDepth, CyclicAliasChainOfOneHundredThousandIsQuiet)  // A99999 = A0, impl I for A0 { fn f() ... } -> none
```

- [ ] **Steps 2–4:** fail, implement, `ctest --preset clang-cl-debug -R "^NamesSignature"` passes.
- [ ] **Step 5: Gate (slow `NamesSignatureDepth`), then commit** — `feat(names): signatures, types, impls, attributes and the rejected-signature gate`

---

## Task 5: Bodies (stage 7) with scopes, lookup and deferrals

**Files:**
- Create: `compiler/names/bodies.hpp`, `bodies.cpp` (split helpers into more files freely), `compiler/names/declared_types.hpp`, `declared_types.cpp` (stub, see below)
- Modify: `compiler/names/context.hpp`, `resolve.cpp`, `CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_body_test.cpp`, `tests/unit/names_body_depth_test.cpp` (slow)

**Interfaces:**
- Consumes: Tasks 2–4 (`resolve_type`, `fn_info`, `pending_lengths`, `module_member`, `member_of`, `prelude`).
- Produces:

```cpp
// names/bodies.hpp
namespace nex::names::detail {
void resolve_signature_lengths(Context& context);   // the pending array lengths, module scope, their placement
void resolve_bodies(Context& context);              // stage 7
}
// context.hpp gains
struct WrittenType { ModuleId module; TypeId node; };
struct KnownType {
    SymbolId type;                       // struct, enum, interface, built-in type or generic_param, aliases followed
    std::optional<WrittenType> written;  // the type as written, to read T of Result<T, E>
};
// Context gains: std::vector<std::optional<KnownType>> symbol_types;   // by SymbolId.index
// names/declared_types.hpp: Task 5 writes these signatures and a stub; Task 6 replaces the stub
namespace nex::names::detail {
struct BodyFacts {
    std::vector<std::optional<KnownType>> expr_types;   // by ExprId.index of the module's tree
    std::vector<std::optional<SymbolId>> expr_symbols;  // what a PathExpr (last segment) or Member resolved to
};
[[nodiscard]] std::optional<KnownType> type_of_written(const Context& context, ModuleId module, TypeId type);  // stub: nullopt
// Called when the walker leaves an expression, after its children; stub: nullopt.
[[nodiscard]] std::optional<KnownType> type_of_expression(const Context& context, ModuleId module,
                                                          const BodyFacts& facts, ExprId expr);
// The member of a value (spec, Dot lookup, value rows). Reports NX0301 or NX0302 itself; the caller
// records the use (or the deferral) from the outcome. Stub: Deferred{unknown_receiver}.
[[nodiscard]] Outcome lookup_value_member(Context& context, ModuleId module, const std::optional<KnownType>& receiver,
                                          std::string_view name, Span name_span, Placement placement);
// Module constants in an order where a constant comes after the one its initializer's type depends
// on. Stub: module order, then source order.
[[nodiscard]] std::vector<std::pair<ModuleId, DeclId>> constant_order(const Context& context);
}
```

The walker (in `bodies.cpp`): an explicit work stack of frames (enter node, leave node, open scope, close scope, bind after initializer), never recursion. What it resolves, in this order: module constant initializers in `constant_order`, then per module in source order function bodies, struct and impl method bodies, `test` bodies (where `expect` is in the prelude), field defaults and `comptime assert` conditions (module scope only). The walker carries a `Placement` and passes it to every `report` it causes, those of `resolve_type` and `lookup_value_member` included: it is `signature` while walking an array length of a signature, `other` elsewhere. A diagnostic that loses it would let stage 7 run after a rejected signature. Rules, all from the spec (Declarations and scopes, Name lookup, Dot lookup) plus D3, D5, D6:

- Scopes: parameters and the body block share the outermost scope; a `let`, `var` or `const` binds after its initializer; a repeat in one block is NX0303 at the later name, related at the earlier (a parameter included); nested blocks shadow. A `for` variable, a `catch` capture and the bindings of a match arm sit in a scope of their own around the body. Two bindings of one name in one pattern are NX0303. Each binding is a `local` symbol; its `symbol_types` entry is `type_of_written` of the annotation, else the initializer's `expr_types` entry (rule 8); parameters get `type_of_written` of their type when the function is entered; the self symbol gets the self type when it is not generic.
- Expression names (`path` uses): locals innermost first; fields of the self type in a method with a receiver (a field not visible from this module, as in an `impl` written outside the struct's file, is NX0302 with related at the field, exactly as `self.field` is, and the lookup stops there); module namespace (import bindings give their target; a poisoned binding gives `Failed` silently); prelude. Else NX0301 "`<name>` is not declared", with the help "write self.<name>() to call the method" when the self type has a method of that name, or deferred `generic_type` for a generic parameter in scope (D3). `self` is a `self_value` use, NX0301 where there is no receiver.
- A path is looked up left to right; a failed segment stops the path; after a deferred segment every following segment is deferred `unknown_receiver`. Module: `module_member` (absent NX0301 "module `<m>` has no item `<name>`", private NX0302 with related). Type (struct, enum, alias followed, built-in): `static` methods and cases resolve; a private static method of another module is NX0302; a name that is absent and that `generic_impl_supplies` is deferred `generic_type`; anything else on a package type is NX0301; on a built-in type name D6. Value (any other symbol): `lookup_value_member` with the value's known type.
- A module or a type used as a value, and a call of a type that is not numeric, are deferred `wrong_kind`. A call of a numeric built-in type is a conversion: its name resolves.
- `Member` nodes: `lookup_value_member` with the base's `expr_types` entry. `ContextCase` and leading-dot case patterns: deferred `leading_dot_case`.
- Struct literal (D5): the path as a type position; fields of the struct resolve as `literal_field` uses (private of another module NX0302); an unknown field is deferred `later_rule`; the literal's value is walked like any expression.
- `throw` with a path (or a call of a path) whose last segment is not a case of the named enum: deferred `later_rule`.
- Case patterns `T.c(...)`: the path as a type position, the last segment must be a case, else NX0301. Binding patterns make locals.
- Types inside bodies (annotations): `resolve_type` with the function's `TypeScope`; the length expressions it returns are walked in the current scope.
- Every deferral goes through `defer` with the PathExpr, Member, ContextCase, StructLiteral or CasePattern as its node.

- [ ] **Step 1: Write the failing tests**, suite `NamesBodies` (no test may rely on a value member's final outcome: Task 6 decides it):

```cpp
TEST(NamesBodies, UnresolvedNameIsNx0301)            // the unresolved_name corpus file without header -> {NX0301,main,2}
TEST(NamesBodies, ReferenceScopeExamples)            // shadow and shadow_param: none; twice: {NX0303,main,3}; reuse: {NX0303,main,2}
TEST(NamesBodies, LocalIsInScopeAfterItsInitializer) // "fn f() {\n    let x = x\n}\n" -> {NX0301,main,2}
TEST(NamesBodies, ForCaptureAndArmBindingsMayBeShadowedInTheirBlock)
// "fn f() {\n    for i in 0..3 {\n        let i: usize = 1\n        print(i)\n    }\n}\n" -> none; same for "catch |e| { let e: u8 = 1 ... }" and a match arm block
TEST(NamesBodies, RepeatedBindingInOnePatternIsNx0303) // "match p {\n        .pair(a, a) => 0,\n        _ => 1,\n    }" -> NX0303 at the second a
TEST(NamesBodies, BareFieldParameterAndExplicitSelf)
// the reference Counter: none; in "edit fn set(count: usize) {\n        self.count = count\n    }" the bare count is the param
TEST(NamesBodies, PrivateFieldByBareNameInAnotherModuleIsNx0302)
// s: "pub struct S {\n    n: u8,\n}\npub interface I {\n    fn f() -> u8\n}\n"
// m: "import s.{S, I}\n\nimpl I for S {\n    pub fn f() -> u8 {\n        return n\n    }\n}\n" -> {NX0302,m,5}, related s line 2
TEST(NamesBodies, StaticMemberOnlyAGenericImplSuppliesIsDeferred)
// "struct Box<T> {\n    value: T,\n}\ninterface Factory {\n    static fn make() -> u8\n}\nimpl Factory for Box<u8> {\n"
// "    static fn make() -> u8 {\n        return 1\n    }\n}\nfn f() {\n    Box.make()\n    Box.nothing()\n}\n"
// -> only NX0301 at nothing; make deferred generic_type
TEST(NamesBodies, StaticFnHasNoFieldsAndNoSelf)      // "struct C {\n    count: usize,\n    static fn make() -> usize {\n        return count\n    }\n}\n" -> {NX0301,main,4}; "print(self)" there -> NX0301
TEST(NamesBodies, SelfOutsideAMethodIsNx0301)        // "fn f() {\n    print(self)\n}\n" -> {NX0301,main,2}
TEST(NamesBodies, MethodByBareNameIsNx0301WithHelp) // method b calls a() -> {NX0301,main,6}; help contains "self.a()"
TEST(NamesBodies, ModuleMemberResolvesAndPrivateIsNx0302) // private_function_other_module corpus files -> {NX0302,main,4}; records.version() resolves
TEST(NamesBodies, TypeMembers)
// Lookup.found resolves to the case; Lookup.nothing NX0301; Counter.reset (instance) NX0301; Counter.make (static) resolves;
// File.open resolves after "import std.fs.{File}"; u32.max deferred library_member; str.len NX0301
TEST(NamesBodies, PreludeAndTestContext)             // print, assert resolve; the use "expect" resolves in a test; expect outside a test NX0301
TEST(NamesBodies, LeadingDotCasesAreDeferred)        // "throw .missing_length" -> none, deferred leading_dot_case
TEST(NamesBodies, WrongKindIsDeferred)               // "let x = Counter" and "let m = records" -> none, deferred wrong_kind
TEST(NamesBodies, NumericConversionResolvesTheType)  // "usize(x)": use "usize" Resolved to the built-in type
TEST(NamesBodies, StructLiteralFields)               // Config { port: 1 } resolves; Config { port: 1, speed: 3 } -> none, speed deferred later_rule;
// the reference config/main example -> {NX0302,main,4}
TEST(NamesBodies, UnknownCaseUnderThrowIsDeferred)   // "throw DecodeError.nothing" -> none, later_rule; "throw Nothing.x" -> NX0301
TEST(NamesBodies, CasePatterns)                      // "Lookup.found(x) => x" resolves; "Lookup.gone => 0" -> NX0301
TEST(NamesBodies, PoisonedBindingIsSilent)           // "import missing.{x}\nfn f() {\n    x()\n}\n" -> only {NX0301,main,1}
TEST(NamesBodies, FailedSegmentStopsThePath)         // "print(nothing.a.b)" -> one NX0301; uses for a and b absent
TEST(NamesBodies, GenericParameterInAnExpressionIsDeferred) // "fn f<T>() {\n    T.make()\n}\n" -> none, generic_type
TEST(NamesBodies, ArrayLengthsInSignaturesUseModuleScope)  // "fn f(a: [u8; n]) { }" -> {NX0301,main,1} and rejected; with "const n: usize = 4" before -> none
TEST(NamesBodies, DefaultsConstantsAndComptimeAsserts) // "struct C {\n    port: u16 = missing,\n}" -> line 2; "const a = missing" -> NX0301; "comptime assert(missing > 0)" -> NX0301
TEST(NamesBodies, ParameterMayShareANameWithAFunctionOrAType) // Review Focus 4
// "fn count(count: usize) -> usize {\n    return count\n}\nfn g(u8: u8) -> u8 {\n    return u8\n}\n" -> none; both returns resolve to the param
TEST(NamesBodies, EveryUseIsRecordedOnceInOrder)      // after any of the above: uses strictly ascending by name.begin
```

`names_body_depth_test.cpp`, suite `NamesBodyDepth` (slow), each with exactly the diagnostics stated:

```cpp
TEST(NamesBodyDepth, BinaryChainOfOneHundredThousand)       // "fn f(x: u8) -> u8 {\n    return x + x + ... + y\n}" -> one NX0301 (y); 100,000 resolved uses of x
TEST(NamesBodyDepth, ElseIfChainOfOneHundredThousand)       // every condition is the param c -> none
TEST(NamesBodyDepth, BlockOfOneHundredThousandBindings)     // "let a1 = a0" chain -> none
TEST(NamesBodyDepth, CatchChainOfOneHundredThousand)        // "g() catch g() catch ..." -> none
TEST(NamesBodyDepth, MemberChainOnAnUnknownBase)            // "print(x[0].a.a ... .a)" with x: View<u8> -> none; 100,000 deferred unknown_receiver
```

- [ ] **Steps 2–4:** fail, implement, `ctest --preset clang-cl-debug -R "^NamesBod"` passes.
- [ ] **Step 5: Gate (slow `NamesBodyDepth`), then commit** — `feat(names): body resolution with scopes, lookup and deferred lookups`

---

## Task 6: Declared types and value member lookup

**Files:**
- Modify: `compiler/names/declared_types.cpp` (replaces the stub; the header does not change), `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_declared_type_test.cpp`, `tests/unit/names_declared_type_depth_test.cpp` (slow)

**Interfaces:**
- Consumes: Task 5's `declared_types.hpp` signatures, `KnownType`, `BodyFacts`, `symbol_types`; Task 4's `named_type_symbol`, `follow_aliases`, `fn_info`, `generic_impl_supplies`; built-in table results.
- Produces: the real behaviour of the four functions; nothing new.

Rules (spec, Declared types, Deferred lookups, Built-in names):
- `type_of_written`: a NamedType's symbol with aliases followed (keeping the last written node); an ArrayType is the hidden `[T; n]` type; a cycle or an unresolved path is nullopt.
- `type_of_expression`: `PathExpr` and `Member` read `expr_symbols` (a param, local, constant or field gives its `symbol_types` entry, a field's from its written type in the struct's module); `SelfExpr` the self type; `StructLiteral` its struct; `Call` of a resolved function or method its declared result (none is `void`; a built-in's from the table), and when that function has `throws` the value is the built-in `Result` with no written node; `Propagate` of a call of a `throws` function its declared result, of a value of written type `Result<T, E>` the type `T`; `Call` of a numeric built-in type that type; `Paren` its inner. Everything else nullopt.
- `lookup_value_member`: nullopt receiver: `unknown_receiver`; `Result`: `result_value`; generic parameter: `generic_type`; interface: `unknown_receiver` (D7). Else the member namespace: a field or instance method resolves (NX0302 for a private one of another module, relative to the struct's module or the impl's); a static method or a case is NX0301 "`<name>` is a static fn and takes no receiver" or "`<name>` is a case and needs its type"; absent: `generic_type` when `generic_impl_supplies`, else NX0301 "`<type>` has no member `<name>`" (built-in values included).
- `constant_order`: for each module constant without annotation, the spine of its initializer (through `Paren`, `Member` bases, `Propagate` operands and `Call` callees, down to a path; a method call `b.make()` depends on `b`) names at most one other constant (first segment through module namespaces and import targets). Follow those links with a loop and a visited state; a cycle leaves its constants unknown. The result lists every module constant once.

- [ ] **Step 1: Write the failing tests**, suite `NamesDeclaredTypes`:

```cpp
TEST(NamesDeclaredTypes, FileCloseAfterOpenWithQuestionMark)
// "import std.fs.{File, IoError}\n\nfn main() throws(IoError) {\n    let file = File.open(\"records.bin\")?\n    file.close()?\n}\n" -> none; "close" is File's method
TEST(NamesDeclaredTypes, IoErrorWithoutItsImportIsOneNx0301)  // the reference rejected main -> {NX0301,main,1}, rejected
TEST(NamesDeclaredTypes, StaticFnThroughAValueIsNx0301)       // the reference open_again with the import -> {NX0301,main,4}; other.close deferred unknown_receiver
TEST(NamesDeclaredTypes, EachSourceOfAKnownType)
// 1 annotation (let v: View<u8>; v.len), 2 self.count and bare field bytes.len, 3 pair.first.len,
// 4 struct literal then c.reset(), 5 frame.body().len and payload(x)?.len, 6 r? on r: Result<File, IoError> then close,
// 7 "let n = usize(b)\n    print(n.bits)" -> NX0301 at bits, 8 "let a = (file)\n    a.close()?" and an unannotated const
TEST(NamesDeclaredTypes, UnknownSourcesDeferWithUnknownReceiver) // string literal, index, catch, match, array literal, for variable, catch capture, pattern binding: none
TEST(NamesDeclaredTypes, ResultValueMemberIsDeferred)       // "let r = payload(x)\n    print(r.len)" and a param r: Result<u8, E> -> none, result_value
TEST(NamesDeclaredTypes, GenericValueMemberIsDeferred)      // "fn f<T>(x: T) {\n    print(x.len)\n}\n" -> none, generic_type
TEST(NamesDeclaredTypes, AliasesAreFollowedAndCyclesAreQuiet) // "type Bytes = View<u8>" b.len resolves; type A = B, B = A, x.len deferred
TEST(NamesDeclaredTypes, UnknownMemberOfABuiltinValueIsNx0301) // "fn f(s: str) -> usize {\n    return s.size\n}\n" -> {NX0301,main,2}
TEST(NamesDeclaredTypes, StaticFnAndCaseThroughAValueAreNx0301) // c.make() with static make; e.truncated with e: DecodeError
TEST(NamesDeclaredTypes, HeaderResultNeedsNoImport)
// the reference header/api/main: "let h = api.parse([1])\n    print(h.length)" -> none; length resolves to Header's field; a private field there -> NX0302
TEST(NamesDeclaredTypes, MemberOnlyAGenericImplSuppliesIsDeferred) // b: Box<u8>, impl Show for Box<u8>: b.show() deferred generic_type; b.nothing NX0301
TEST(NamesDeclaredTypes, InterfaceValueMemberIsDeferred)    // x: Show; x.show() -> none, unknown_receiver
TEST(NamesDeclaredTypes, CyclicConstantsAreQuiet)           // "const a = b\nconst b = a\nfn f() {\n    print(a.x)\n}\n" -> none, unknown_receiver
TEST(NamesDeclaredTypes, ConstantFromAMethodCallOfALaterConstant)
// "struct S {\n    n: u8,\n    fn make() -> S {\n        return self\n    }\n}\nconst a = b.make()\nconst b = S { n: 1 }\n"
// "fn f() {\n    print(a.n)\n}\n" -> none; "n" in a.n resolves to the field
TEST(NamesDeclaredTypes, PrivateFieldThroughSelfInAnotherModuleIsNx0302)
// the modules of NamesBodies.PrivateFieldByBareNameInAnotherModuleIsNx0302 with "return self.n" -> {NX0302,m,5}
TEST(NamesDeclaredTypes, UnknownMemberInASignatureLengthRejectsTheSignature)
// "fn f(a: [u8; usize(1).oops]) {\n    nope()\n}\n" -> only {NX0301,main,1}; signatures_rejected
TEST(NamesDeclaredTypes, TestContextMemberResolves)          // "test \"a\" {\n    expect.error(1)\n}\n" -> none; "error" resolves
```

`names_declared_type_depth_test.cpp`, suite `NamesDeclaredTypeDepth` (slow):

```cpp
TEST(NamesDeclaredTypeDepth, FieldPathOfOneHundredThousand)    // struct S { next: S, n: u8 }; "print(s.next.next ... .n)" -> none, all resolved
TEST(NamesDeclaredTypeDepth, MethodChainOfOneHundredThousand)  // "fn me() -> S" method; "print(s.me().me() ... .n)" -> none
TEST(NamesDeclaredTypeDepth, ConstantChainOfOneHundredThousand) // "const c0 = c1" ... "const c99999 = S { n: 1 }" in reverse source order; c0.n resolves
TEST(NamesDeclaredTypeDepth, LocalChainOfOneHundredThousand)   // "let a1 = a0" ... with a0: S; a99999.n resolves
```

- [ ] **Steps 2–4:** fail, implement, `ctest --preset clang-cl-debug -R "^NamesDeclaredType"` passes; Task 5's suites still pass.
- [ ] **Step 5: Gate (slow `NamesDeclaredTypeDepth`), then commit** — `feat(names): declared types and member lookup on values`

---

## Task 7: Printing the interface and the dependency graph

**Files:**
- Create: `compiler/names/render.hpp`, `render.cpp`
- Modify: `compiler/names/CMakeLists.txt`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/names_render_test.cpp`

**Interfaces:**
- Consumes: `Package`, `Resolution`, `named_type_symbol` (through the uses of the type paths: a type's spelling comes from the resolved symbol of its last segment).
- Produces:

```cpp
// names/render.hpp
namespace nex::names {
// Both require a resolution with no error diagnostic. Each line ends with LF; the text ends with LF.
[[nodiscard]] std::string render_interface(const SourceMap& map, const Package& package, const Resolution& resolution);
[[nodiscard]] std::string render_dependencies(const Package& package, const Resolution& resolution);
}
```

Interface format (spec, Printed forms, plus D12): `module <path>` per module; items at two spaces, members at four, in source order; only `pub` items, plus every `impl` whose interface and target are public (a built-in target counts as public), printed `impl <interface> for <type>`. A function is `pub fn <name>[<generics>](<params>) -> <T>[ from <name>|self][ throws(<E>)]`, with `-> void` when it has no result; a parameter is `[edit |take ]<name>: <type>`; generics are `<T: A + B, U>`. Struct: `pub struct <name>[<generics>][: <conformance>]` then `pub <field>: <type>` and its `pub` methods (`pub [edit |take |static ]fn ...`). Enum: header then cases `<name>` or `<name>(<T>, <U>)`. Interface: header then each signature without `pub`. Alias `pub type <name> = <type>`; constant `pub const <name>[: <type>]`; re-export `pub import <path>`, `pub import <path> as <alias>`, `pub import <path>.{<a>, <b> as <c>}`. Types: built-in bare (`View<u8>`), package types `<module>.<Name>`, `std.fs` types `std.fs.File`, generic parameters bare, arrays `[<T>; <length as written>]`, aliases by their own qualified name.

- [ ] **Step 1: Write the failing tests**, suite `NamesRender`:

```cpp
TEST(NamesRender, MultiModuleDecoderInterface)   // the two corpus files (headers kept) -> exactly
// "module decode\nmodule records\n  pub enum DecodeError\n    missing_length\n    truncated\n"
// "  pub fn payload(input: View<u8>) -> View<u8> throws(records.DecodeError)\n"
TEST(NamesRender, MultiModuleDecoderDeps)        // "decode -> records\nrecords\n"
TEST(NamesRender, PubImportReExportInterface)    // "module api\n  pub import version.{version}\nmodule main\nmodule version\n  pub fn version() -> u32\n"
TEST(NamesRender, PubImportReExportDeps)         // "api -> version\nmain -> api\nversion\n"
TEST(NamesRender, EveryKindOfItem)
// one module "main" with: import std.fs.{IoError}; pub struct Counter (pub count: usize, secret: u8, pub fn is_empty() -> bool,
// pub edit fn reset(), pub static fn make() -> Counter, fn hidden()); pub enum Shape<T> { circle(T), square };
// pub interface Show { fn show() -> u8; take fn close() throws(IoError) }; pub type Bytes = View<u8>;
// pub const limit: usize = 4; pub const other = 5; pub fn copy<T: Ordered + Copy>(edit dst: Buffer<u8>, take src: Buffer<u8>, read n: T, list: [u8; 4]) -> T;
// pub fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a; impl Show for Counter { pub fn show() -> u8 ...; pub take fn close() throws(IoError) ... }
// -> exactly:
// "module main\n  pub struct Counter\n    pub count: usize\n    pub fn is_empty() -> bool\n    pub edit fn reset() -> void\n"
// "    pub static fn make() -> main.Counter\n  pub enum Shape<T>\n    circle(T)\n    square\n  pub interface Show\n"
// "    fn show() -> u8\n    take fn close() -> void throws(std.fs.IoError)\n  pub type Bytes = View<u8>\n"
// "  pub const limit: usize\n  pub const other\n"
// "  pub fn copy<T: Ordered + Copy>(edit dst: Buffer<u8>, take src: Buffer<u8>, n: T, list: [u8; 4]) -> T\n"
// "  pub fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a\n  impl main.Show for main.Counter\n    pub fn show() -> u8\n"
// "    pub take fn close() -> void throws(std.fs.IoError)\n"
TEST(NamesRender, DepsSortListsStdAndDropsRepeats) // a: "import std.fs.{File}\nimport b\nimport b.{x}\n" -> "a -> b, std.fs\nb\n"
TEST(NamesRender, EmptyModulePrintsItsLineOnly)  // Review Focus 5: module "empty" with "" -> interface "module empty\n", deps "empty\n", no diagnostic
```

- [ ] **Steps 2–4:** fail, implement, `ctest --preset clang-cl-debug -R "^NamesRender\."` passes.
- [ ] **Step 5: Gate, then commit** — `feat(names): print the module interface and the dependency graph`

---

## Task 8: Driver, part 1: packages from directories (stages 1 and 2)

**Files:**
- Create: `tools/nex/package_load.hpp`, `tools/nex/package_load.cpp`, `tests/unit/temp_directory.hpp` (moves `TempDirectory` and `write_bytes` out of `check_command_test.cpp` unchanged)
- Modify: `tools/nex/check.cpp`, `tools/nex/CMakeLists.txt` (add `package_load.cpp` to `nex_cli`, link `nex_names` PRIVATE), `tests/unit/check_command_test.cpp`, `tests/unit/CMakeLists.txt`
- Test: `tests/unit/package_command_test.cpp` (links `nex_cli`, `nlohmann_json`, like `check_command_test`)

**Interfaces:**
- Consumes: Task 1 (`read_manifest`, `module_path_of`, `not_a_module_path`, `kBadPackage`); the existing `read_bounded`, `cannot_read`, `too_large`, `native_path`.
- Produces:

```cpp
// tools/nex/package_load.hpp
namespace nex {
struct LoadedModule { std::string path; FileId file; };   // module path, file in the map
struct LoadedPackage {
    SourceMap map;
    std::vector<LoadedModule> modules;     // sorted by module path
    bool standalone{};
    std::vector<Diagnostic> diagnostics;   // stage 1, ordered (D10); empty when every file was read
};
// A directory argument (spec, Command): nex.toml, src/, or NX0003 at the argument.
[[nodiscard]] LoadedPackage load_directory(std::string_view argument, const std::filesystem::path& directory, std::uintmax_t limit);
// One file: the slice 3 read (NX0001, NX0002), module path = standalone_module_path(argument).
[[nodiscard]] LoadedPackage load_file(std::string_view argument, std::uintmax_t limit);
[[nodiscard]] LoadedPackage load_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size, std::uintmax_t limit);
// The text after the last '/' or '\', without its last ".ext" unless the dot is first: "dir/t.nex" -> "t".
[[nodiscard]] std::string standalone_module_path(std::string_view path);
}
```

`load_directory`: the display path of a file is the argument, `/`, and its path inside the package with `/` (spec, Command). With `nex.toml` (a regular file): add it to the map as `<argument>/nex.toml`, `read_manifest`; a failure is the only diagnostic. Without it, `src/` must be a directory, else NX0003 PathOnly `<argument>` ("`<argument>` is not a package: it has neither nex.toml nor src/"). The source root `<argument>/<source>` must be a directory (NX0003 PathOnly at it, "source root does not exist") holding at least one `.nex` file (NX0003, "source root has no .nex file"). Files: `std::filesystem::recursive_directory_iterator` with default options (directory symbolic links are not followed), regular files whose name ends in `.nex` (case-sensitive), relative paths with `/`, sorted in byte order. Each file: `module_path_of` (NX0306 when nullopt, not read) else the slice 3 read (NX0001, NX0002). Any stage 1 diagnostic stops: the caller parses nothing.

`check.cpp`: `check_file` becomes "status of the path": a directory goes to `load_directory`, anything else to `load_file` (so a missing path stays NX0001). Then every module is parsed with the per-file `max_errors` (slice 3 meaning); with any parse diagnostic, all of them are reported in module order and the check stops. In this task a package that parses cleanly gives no diagnostic (names come in Task 9). `check_stream` uses `load_stream`; its behaviour does not change in this task.

- [ ] **Step 1: Write the failing tests.** In `check_command_test.cpp`, replace `CheckCommand.DirectoryIsNx0001` with `CheckCommand.DirectoryWithoutManifestOrSrcIsNx0003` (empty folder: status 1, text starts `error[NX0003]: `, JSON location path equals the folder argument, range null). New suite `PackageCommand` (`dir` is a `TempDirectory`, `D` its path argument):

```cpp
TEST(PackageCommand, DirectoryWithSrcIsAPackage)          // src/a.nex "const a = 1\n", src/b.nex "const b = 2\n" -> status 0, empty document
TEST(PackageCommand, DiagnosticPathIsTheArgumentAndThePathInsideThePackage) // src/net/http.nex "const = 1\n" -> NX0102 line 1, path "D/src/net/http.nex"
TEST(PackageCommand, SyntaxErrorsAreOrderedByModulePathWithAPerFileLimit)
// src/b.nex and src/a/z.nex, each "const = 1\nconst = 2\n"; --max-errors=1 -> NX0102 (a.z), NX0105 (a.z), NX0102 (b), NX0105 (b)
TEST(PackageCommand, ManifestNamesTheSourceRoot)          // nex.toml "[package]\nname = \"records\"\nsource = \"code\"\n", code/a.nex -> status 0
TEST(PackageCommand, BadManifestIsNx0003AtItsLineAndNothingIsParsed) // version key on line 3, src/a.nex "const = 1\n" -> only NX0003 line 3, path "D/nex.toml"
TEST(PackageCommand, MissingSourceRootIsNx0003AtItsPath)  // source "code" absent -> NX0003, path "D/code", range null
TEST(PackageCommand, SourceRootWithoutNexFilesIsNx0003)   // src/README.md only -> NX0003, path "D/src"
TEST(PackageCommand, FileNameThatIsNotAModulePathIsNx0306) // src/my-file.nex, src/type.nex, src/ok.nex "const = 1\n" -> NX0306 "D/src/my-file.nex", NX0306 "D/src/type.nex", no NX0102
TEST(PackageCommand, EntriesThatAreNotNexFilesAreIgnored) // Review Focus 1: src/a.nex valid, src/README.md, src/x.NEX "const = 1\n", empty dir src/sub.nex -> status 0
TEST(PackageCommand, DirectorySymlinkIsNotFollowed)       // src/link -> an outside dir holding bad.nex "const = 1\n"; GTEST_SKIP when the link cannot be created -> status 0
```

- [ ] **Steps 2–4:** fail, implement, `ctest --preset clang-cl-debug -R "^(PackageCommand|CheckCommand|NativePath)\."` passes; `nex_corpus_*` still pass (file-by-file, unchanged).
- [ ] **Step 5: Gate, then commit** — `feat(nex): nex check reads a package from a directory`

---

## Task 9: Driver, part 2: names, `--emit` and the corpus as packages

**Files:**
- Modify: `tools/nex/check.cpp`, `tools/nex/check.hpp` (comments), `tests/unit/check_command_test.cpp`, `tests/unit/package_command_test.cpp`, `tests/e2e/CMakeLists.txt`, `tests/e2e/run_corpus_case.cmake`
- Create: `tests/e2e/run_nex_emit.cmake`, `tests/e2e/fixtures/emit/multi_module_decoder.interface.txt`, `multi_module_decoder.deps.txt`, `pub_import_reexport.interface.txt`, `pub_import_reexport.deps.txt` (in `tests/e2e/fixtures/emit/`)

**Interfaces:**
- Consumes: Task 8 loaders; `names::make_package`, `names::resolve`, `names::render_interface`, `names::render_dependencies`.
- Produces: the command of the spec.

After a clean parse, `check.cpp` moves the trees into `ParsedModule`s, calls `make_package(modules, loaded.standalone)` and `resolve(map, package, max_errors)` (the same `--max-errors` value is the package's semantic limit). Arguments: `--emit=interface` or `--emit=deps`, at most once, before the path; usage reasons "--emit cannot be used with --json" (either order), "invalid value for --emit: '<v>'", "--emit given more than once", "--emit must come before the file". The usage line becomes `usage: nex check [--json] [--max-errors=<n>] [--emit=interface|deps] <path>\n`. With `--emit` and no error diagnostic: the rendered text on standard output, nothing on standard error, status 0. With an error: the text of the diagnostics on standard error, nothing on standard output, status 1.

`run_corpus_case.cmake` (header comment rewritten to match): a single-file case runs `nex check --json <CASE>`; a directory case runs `nex check --json <CASE>` once, or `<CASE>/rev1` and `<CASE>/rev2` when `rev1` exists, each twice with byte-identical streams (`run_twice`). A *reported* code is NX0101 to NX0103 or NX0301 to NX0306. A case expecting a reported code gives, in the run that holds the named file, exactly one diagnostic with that code, that line and the location path `<run argument>/<path inside the run>` (for `rev2/src/b.nex` the argument is `<CASE>/rev2` and the inside path `src/b.nex`; for a single file the path is `<CASE>`), status 1; every other run, and every case expecting another code or `ok`, gives an empty document and status 0. Every document validates against the schema. `nex_syntax_dump` still runs twice on every file. The count mode is unchanged.

`run_nex_emit.cmake`: runs `NEX` with `NEX_ARGS` (split on `|`), requires status 0, empty standard error, and standard output byte-identical to `EXPECT_FILE` (`cmake -E compare_files`). `tests/e2e/CMakeLists.txt` registers `nex_emit_<case>_<form>` for the two cases and both forms, on the corpus directories, with the golden files holding exactly the strings of Task 7's first four tests.

- [ ] **Step 1: Write the failing tests.** `check_command_test.cpp`: `kUsageLine` becomes the new line; `ValidProgramGivesNoDiagnosticInBothForms` uses `"const a = 1\nfn g() { }\nfn f() {\n    g()\n}\n"`; add the emit rows to `UsageErrorsWriteOnlyTheReasonAndTheUsageLine`; add

```cpp
TEST(CheckCommand, UnresolvedNameInAFileIsNx0301)   // check_source("fn f() {\n    g()\n}\n", true) -> {NX0301, offset 13, line 2, column 5}
TEST(CheckCommand, StandaloneFileImportsOnlyStd)    // "import other\n" -> NX0301 line 1; "import std.fs.{File}\n" -> empty document
```

`package_command_test.cpp`:

```cpp
TEST(PackageCommand, PrivateFunctionAcrossFilesIsNx0302) // the corpus case's files without header -> NX0302 line 4, path "D/src/main.nex"
TEST(PackageCommand, SemanticLimitIsOneForThePackage)    // a.nex and b.nex with two unknown names each, --max-errors=3 -> three NX0301 then NX0105 at b's second
TEST(PackageCommand, SyntaxErrorStopsNameResolution)     // a.nex "const = 1\n", b.nex "fn f() {\n    g()\n}\n" -> only NX0102
TEST(PackageCommand, EmitInterfaceAndDepsPrintToStandardOutput) // multi_module_decoder files -> the Task 7 strings, err empty, status 0
TEST(PackageCommand, EmitWithErrorsPrintsOnlyDiagnostics) // --emit=deps on a package with NX0301 -> status 1, out "", err starts "error[NX0301]"
TEST(PackageCommand, EmitOnAFile)                         // ok.nex "const answer = 42\n" -> interface "module ok\n", deps "ok\n"
TEST(PackageCommand, OutputDoesNotDependOnCreationOrder)  // Review Focus 3: z, m, a created in that order and in reverse in two dirs -> same deps text "a\nm\nz\n"; two runs give identical bytes
```

- [ ] **Step 2: Run to see them fail; Step 3: implement; Step 4:** `ctest --preset clang-cl-debug` (all, the corpus included: `-R nex_corpus` gives 107 passing tests, `-R nex_emit` 4).
- [ ] **Step 5: Gate, then commit** — `feat(nex): name resolution, --emit and the corpus checked as packages`

Tests that change behaviour in this task, checked against the tree: `CheckCommand.ValidProgramGivesNoDiagnosticInBothForms` (its `g()` had no declaration), the two usage tests (usage line), and every `nex_corpus_*` test (runner). No e2e fixture changes: `valid.nex` (`const answer = 42`) and the syntax fixtures stay valid. Every other `check_command_test` input is valid without undeclared names or has a lexical or syntax error.

---

## Task 10: Documentation and ADR 0011

**Files:**
- Create: `docs/decisions/0011-names-and-modules.md`, `docs/contracts/package-manifest.md`
- Modify: `docs/language/reference.md`, `docs/architecture.md`, `docs/contracts/diagnostic-codes.md`, `docs/contracts/diagnostics-json.md`, `.claude/CLAUDE.md`, `docs/backlog.md`, `docs/specs/2026-12-12-nex-master-plan.md`

- [ ] **Step 1: ADR 0011** (status Proposed, for the owner to accept), in the shape of ADR 0010: the resolver library and its boundary, the manifest subset, module file names and NX0306, fields-only bare lookup, the shared member namespace and the cross-file rule, the cycle tie-break, the declared-type list and the deferral reasons, and D1 to D14 of this plan.
- [ ] **Step 2: `package-manifest.md`** (stable interface): the accepted grammar, `name` and `source`, every NX0003 case with its location, the module path rule.
- [ ] **Step 3: Registry** — rows NX0003 (group 00: bad manifest or package) and NX0306 (group 03: a source file path that is not a module path), and the status line. `corpus_lint_corpus` must still pass.
- [ ] **Step 4: Diagnostics contract** — the `nex check` section: `<path>` (file or directory), `--emit`, the package path rule, the order D10, the two limits, NX0003 and NX0306 in the input errors table, NX0001 no longer for a directory.
- [ ] **Step 5: Reference** — where it is silent and the spec decides: module file names (NX0306), the lookup steps (fields only, prelude last), the shared member namespace, the cycle tie-break, and the manifest pointer. Keep every label (Core, Draft, Prototype).
- [ ] **Step 6: Architecture** — the `nex_names` row of the targets table, the status line, the frontend row; **CLAUDE.md** — the command line, `nex_names`, that `nex check` now resolves names and the corpus runs as packages (stay under 200 lines); **backlog** #5 state; **master plan** slice 4 boxes ticked.
- [ ] **Step 7: Check and commit** — `cmake --build --preset clang-cl-debug` then `ctest --preset clang-cl-debug -R "corpus_lint"` pass. Commit `docs: slice 4 names and modules, ADR 0011 and the package manifest contract`.

---

## Task 11: Full verification gate

**Files:** none changed, unless a preset finds a fault; then fix it in a separate commit and rerun everything.

- [ ] **Step 1:** for each preset in `clang-cl-debug clang-cl-release msvc-debug msvc-release gcc-debug gcc-release`: `cmake --preset <p>`, `cmake --build --preset <p>`, `ctest --preset <p>`. Expected: no warning, every test passes, slow ones included.
- [ ] **Step 2:** `cmake --build --preset clang-cl-debug --target format-check` and `cmake --build --preset msvc-debug --target tidy -- -k 0`. Expected: no finding.
- [ ] **Step 3:** `cmake -S . -B build/lib -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNEX_BUILD_TESTS=OFF` and `cmake --build build/lib`. Expected: `nex_names` and `nex` build without vcpkg.
- [ ] **Step 4:** record the outputs (counts of tests per preset) in the task report. No commit when nothing changed.

---

## Order and parallelism

Tasks run in the order 1 to 11. Two overlaps are possible, each needing a hand merge of the lines it appends to the same CMake files: Task 8 depends only on Task 1 and can run beside Tasks 2 to 7 (shared file: `tests/unit/CMakeLists.txt`); Task 7 depends on Task 4 and can run beside Tasks 5 and 6 (shared: `tests/unit/CMakeLists.txt`, `compiler/names/CMakeLists.txt`). Tasks 9, 10 and 11 run last and alone.

## Self-review

- Spec coverage: Command and Package (Tasks 1, 8, 9); stages 3 to 7 (Tasks 2 to 6); Declarations and scopes (2, 4, 5); Name lookup and Dot lookup (5, 6); Visibility (3, 4, 5, 6); Imports and cycles (3); Declared types and Deferred lookups (5, 6); Built-in names (2, 6); Diagnostics table (1 to 6, 8); Printed forms (7, 9); Testing (every task; corpus and goldens 9; depth 3 to 6); Documentation (10); gate (11).
- Types used across tasks are those of the Interfaces blocks: `ModuleId`, `SymbolId`, `Symbol`, `Outcome`, `DeferReason`, `UseKind`, `NameUse`, `DeferredLookup`, `DependencyEdge`, `Resolution`, `Package`, `ParsedModule`, `Context`, `Placement`, `KnownType`, `WrittenType`, `BodyFacts`, `FnInfo`, `TypeScope`, `AliasEnd`, `LoadedPackage`.
