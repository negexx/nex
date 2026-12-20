# Slice 5: Type Checking Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `nex check` also checks types, patterns, results and required constants, and records the type of every expression for slice 7.

**Architecture:** A new library `nex_analysis` (`compiler/analysis/`) takes the parsed package and the slice 4 `Resolution`, asks `nex_names` for members, written types and signatures through a new read-only interface, and checks bidirectionally with local inference. Results go into side tables keyed by syntax IDs; the syntax tree does not change. The driver runs it after a resolution with no error.

**Tech Stack:** C++23, CMake 3.28+, Ninja, CTest, GoogleTest (vcpkg), clang-format and clang-tidy 23.1.7.

**Spec:** [docs/specs/2026-12-18-slice-5-types.md](../specs/2026-12-18-slice-5-types.md). Read it before any task. The plan argues from it and does not repeat its rules. The language rules are in the [reference](../language/reference.md); read the sections a task names.

## Global Constraints

- No change to any file under `compiler/frontend/`. Use its public headers only.
- No recursion (clang-tidy `misc-no-recursion` stays silent with no NOLINT). Every walk over expressions, statements, types, patterns, type containment and constant dependencies uses an explicit stack or a loop with a visited state. Destructors of the checker's own data must not recurse either: nested values live in pools and name each other by index. 100,000 elements must not overflow a 1 MiB stack.
- `nex_analysis` links `nex_names`, `nex_frontend`, `nex_support` and `nex_options` and nothing else. No file system access in `compiler/analysis/`.
- Namespace `nex::analysis`, internal headers `nex::analysis::detail`, includes written `"analysis/<file>.hpp"`.
- IDs are dense indices, never pointers into growing storage. No output, diagnostic order or interned numbering depends on the iteration order of an unordered container.
- No new third-party dependency. `cmake -S . -B build/lib -G Ninja -DNEX_BUILD_TESTS=OFF` keeps building the libraries and the driver.
- C++ follows [cpp-style](../contracts/cpp-style.md). `tidy` runs once, in Task 15, and in no other task.
- Builds and tests use at most 6 parallel jobs.
- Test first: each behaviour below has a test that fails before its code exists. A test states the final behaviour of the slice, never a transitional one.
- A construct that a task does not handle yet gets the `error` type and no diagnostic, so that no task makes a valid program fail.
- Messages are free text. Tests match code, module and line.
- Commands run on Windows in a shell where `vcvars64.bat` has run, `VCPKG_ROOT` is set and the LLVM 23.1.7 tools are first on `PATH`. There is no Python. Never push or merge.
- Commit (bash), with the attribution line of the session:

  ```bash
  git -c user.name="$(git log -1 --no-merges --format=%an)" -c user.email="$(git log -1 --no-merges --format=%ae)" commit -m "<message>" -m "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>"
  ```

**The gate** (every C++ task, after its tests pass):

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug --parallel 6
ctest --preset quick-clang-cl-debug -j 6
ctest --preset clang-cl-debug -j 6 -R nex_corpus
cmake --build --preset clang-cl-debug --target format-check
```

Expected: no warning, every test passes, `format-check` prints no finding. Report the output with the task.

**The red step.** `ctest` runs binaries that already exist, so every step that runs a failing test builds first. A new source or test file is added to its `CMakeLists.txt` in the step that creates it.

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug --parallel 6
```

A build that fails because the thing under test does not exist yet is a red result.

**Test tables.** Each code span is one line of Nex. Spans joined by `,` are lines of one body, and `·` separates bodies, each of which declares what it uses.

**Corpus while the slice is incomplete.** `tests/e2e/run_corpus_case.cmake` requires exactly the expected diagnostic for the codes in `^NX(010[1-3]|030[1-6])$` and a clean document otherwise. Some type cases need rules from several tasks, so Task 3 makes the runner accept, for an expected NX04xx, NX05xx or NX07xx, either no diagnostic or exactly the expected one (code, file and line). Any other diagnostic still fails. Task 13 removes this and requires them all.

## Review Focus

1. A chain of 100,000 aliases of array types, or 100,000 structs each holding the next by value: linear time, no stack overflow. Test: Task 13, `AnalysisDepth.LongContainmentChainsAreLinear`.
2. Constants that double an array by spreading it, 70 times: NX0702, and no memory proportional to the length. Test: Task 12, `Constants.DoublingSpreadsOverflowWithoutExpanding`.
3. One wrong constant or field used in 1,000 places: one diagnostic, no cascade. Test: Task 12, `Constants.ABadConstantIsReportedOnce`.
4. A file with 5,000 type errors and `--max-errors=3`: three diagnostics and one NX0105. Test: Task 3, `AnalysisLimit.KeepsTheFirstAndSaysHowManyAreLeft`.
5. An operator error in an expression split over lines, with a comment that holds an operator character: the line of the real operator. Test: Task 5, `Operators.TheLineIsTheOperatorsNotACommentsLine`.

## Decisions this plan takes where the spec leaves a choice

Binding for every task. Task 14 records them in ADR 0012.

| # | Decision |
|---|---|
| D1 | Where a diagnostic sits: NX0401 at the argument, initializer, operand or operator that has the wrong type; NX0402 at `match`; NX0403 at the literal or conversion; NX0404 at the operator or the condition; NX0405 at the initializer or the `.case`; NX0406 at the index or bound; NX0407 at the named field, or at the literal for a missing one; NX0408 at `match`; NX0502 at `?`; NX0503 at `throw`; NX0504 at `return` or the closing `}`; NX0702 at the operator or initializer; NX0703 at `comptime`. |
| D2 | `error` and `handed_off` are compatible with every type and never cause a diagnostic. |
| D3 | Integer constants are exact (`ExactInteger`, Task 3), so `18446744073709551615 + 1 - 1` is a `u64` value. One compiler limit: a magnitude over `kMaxIntegerBits = 4'096` bits is NX0702, because repeated squaring would otherwise use memory without bound. Accepted by the project owner on 18 December 2026. |
| D4 | An array constant is kept as its elements and spreads and is never expanded. A length that does not fit `std::uint64_t` is NX0702. |
| D5 | The match work limit is `kMatchWorkLimit = 100'000`; one unit is one pattern row examined during specialization. `Options` can lower it for tests. |
| D6 | A signature diagnostic is one in a place of slice 4 decision D9, an alias target, or a containment or alias cycle. After one, no body, module constant or `comptime assert` is checked. |
| D7 | A struct or enum type carries its type arguments, so `Pair<u8>` and `Pair<u32>` are different types. Whatever needs substitution is handed off. |
| D8 | Spec R14: a written type has exactly the type arguments its name takes: one for `View`, `ViewMut`, `Buffer` and `Option`, two for `Result`, one per generic parameter for a struct or enum, none for any other type, an alias or a generic parameter. Otherwise NX0401 at the written type, and the type is `error`. Every written type goes through one function. |
| D9 | Spec R15: constant `/` truncates toward zero and `%` takes the sign of the dividend. An untyped constant is checked only where it is used: a value that does not fit is NX0403 at the use. |

## Files

| File | Holds |
|---|---|
| `compiler/analysis/analysis.hpp` | The public API: `TypeKind`, `TypeRef`, `TypeData`, `TypeTable`, `Analysis`, `Options`, `analyze` |
| `compiler/analysis/{analyze,types,context}.cpp` | Stage order, the interner, diagnostics ordering and limit |
| `compiler/analysis/declarations.cpp` | Written types, signatures, structs, enums, aliases, cycles |
| `compiler/analysis/integer.{hpp,cpp}` | Exact integers and literal parsing |
| `compiler/analysis/walker.cpp`, `expressions.cpp`, `statements.cpp` | The iterative engine, literals, names, bindings |
| `compiler/analysis/operators.cpp`, `aggregates.cpp`, `generics.cpp`, `arrays.cpp`, `patterns.cpp`, `results.cpp`, `handling.cpp`, `constants.cpp` | One rule group each (Tasks 5 to 12) |
| `tests/unit/analysis_fixture.hpp`, `analysis_*_test.cpp` | One test file per task |

---

## Task 1: Three changes to `nex_names`

**Files:**
- Modify: `compiler/names/body_names.cpp` or `body_walker.cpp` (name lookup), `compiler/names/signatures.{hpp,cpp}`, `compiler/names/builtins.{hpp,cpp}`
- Test: `tests/unit/names_bodies_test.cpp` (add), `tests/unit/names_signature_test.cpp` (edit), `tests/unit/names_builtins_test.cpp` (add)

**Interfaces:**
- Produces: `BuiltinMember` gains `std::string_view element;` and `std::span<const std::string_view> params;`. `BuiltinFunction` gains `std::span<const std::string_view> params;`. `FnInfo::self_generic` no longer exists. In expressions, a generic parameter is found before a module item of the same name (locals and parameters still come first).

- [ ] **Step 1: Failing tests.**

```cpp
TEST(NamesBodies, AGenericParameterHidesAModuleItemInAnExpression) {
    const auto checked = check_one("const T: u8 = 0\nfn f<T>(x: T) {\n    print(T)\n}\n");
    EXPECT_EQ(deferred_reason(checked, "main", "T", 3), DeferReason::generic_type);
}
```

In `NamesBuiltins`, one table-driven test that asserts every member's `element` and `params`:

| Member | `result` | `element` | `params` |
|---|---|---|---|
| `View.get`, `Buffer.get`, `[T; n].get` | `Option` | `T` | `usize` |
| `str.bytes` | `View` | `u8` | none |
| `Buffer.clear` | `void` | | none |
| `Buffer.try_reserve` | `void` | | `usize` |
| `Buffer.push_reserved`, `Buffer.try_push` | `void` | | `T` |
| `File.open` | `File` | | `str` |
| `File.close` | `void` | | none |
| `expect.error` | `void` | | `Result`, `E` |
| `expect.equal` | `void` | | none (the checker's own rule) |
| `assert` | `void` | | `bool` |
| `print` | `void` | | none (the checker's own rule) |

- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R "Names(Bodies|Builtins)"`. Expected: the build fails.
- [ ] **Step 3: Implement.** Remove `self_generic` and the part of the printed state of `names_signature_test` that shows it.
- [ ] **Step 4: Run the gate, then commit** `feat(names): generic parameters first, built-in parameter types`. Commit the spec, this plan and the architecture edit in a separate first commit: `docs: slice 5 spec and plan`.

## Task 2: The read-only lookup interface of `nex_names`

**Files:**
- Create: `compiler/names/queries.hpp`, `compiler/names/queries.cpp`
- Modify: `compiler/names/resolution.hpp`, `resolve.cpp`, `context.{hpp,cpp}`, `lookup.{hpp,cpp}`, `declared_types.{hpp,cpp}`, `signatures.{hpp,cpp}`, `CMakeLists.txt`
- Test: `tests/unit/names_queries_test.cpp`

**Interfaces:**
- Produces: `Resolution` gains `std::shared_ptr<const detail::Tables> tables;` (`Tables` forward-declared). `resolve` moves the context's tables into it.

```cpp
namespace nex::names {
struct Signature {
    SymbolId symbol;
    std::vector<SymbolId> params;          // in the order written
    std::optional<SymbolId> self_type;
    std::optional<SymbolId> self_value;    // set for a method with a receiver
};
struct AliasTarget { SymbolId type; ModuleId module; TypeId node; bool takes_arguments{}; };

// Read-only questions about a finished resolution. It refers to all three, which must outlive it.
class Queries {
public:
    Queries(const SourceMap& map, const Package& package, const Resolution& resolution) noexcept;
    [[nodiscard]] std::optional<SymbolId> member_of(SymbolId type, std::string_view name) const;
    [[nodiscard]] bool is_visible(SymbolId symbol, ModuleId from) const noexcept;
    [[nodiscard]] std::optional<SymbolId> unaliased(SymbolId type) const;
    [[nodiscard]] std::optional<AliasTarget> alias_target(SymbolId alias) const;
    [[nodiscard]] std::optional<SymbolId> written_type(ModuleId module, TypeId type) const noexcept;
    [[nodiscard]] std::optional<Signature> function(ModuleId module, FnId fn) const;
    [[nodiscard]] std::optional<SymbolId> declared(ModuleId module, SymbolKind kind, SymbolSite site,
                                                   std::uint32_t index = 0) const;
    [[nodiscard]] std::optional<SymbolId> impl_target(ModuleId module, ImplId impl) const noexcept;
    [[nodiscard]] bool generic_impl_supplies(SymbolId type, std::string_view name) const;
    [[nodiscard]] std::optional<SymbolId> builtin(std::string_view name) const;
};
}
```

The internal helpers that these need take the tables and the resolution instead of a `Context`, and their `Context` forms forward to them. No rule is written twice.

- [ ] **Step 1: Failing tests** in `NamesQueries`, on a two-module package (`lib` declares `pub struct S { pub a: u8, b: u8 }`, `pub type Bytes = View<u8>`, `impl`-free method `pub fn get() -> u8`; `main` imports `lib.{S as T, Bytes}`):
  - `MembersIncludeFieldsAndMethodsAndVisibility`: `member_of(S, "a")`, `"b"`, `"get"` exist, `"zz"` does not; `is_visible(b, main)` is false.
  - `AWrittenTypeFollowsImportsAndAliases`: the `TypeId` of a parameter written `T` gives the symbol of `S`; `alias_target(Bytes)` has `takes_arguments` true and the built-in `View`.
  - `AFunctionGivesItsParametersAndSelf`: two parameters in order; a method has `self_value`.
  - `AMovedResolutionStillAnswers`: move the `Resolution`, build `Queries` on the new one, same answers.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R NamesQueries`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(names): a read-only lookup interface for the checker`.

## Task 3: `nex_analysis`, declarations and the driver

**Files:**
- Create: `compiler/analysis/{CMakeLists.txt,analysis.hpp,codes.hpp,context.hpp,context.cpp,types.cpp,declarations.hpp,declarations.cpp,analyze.cpp}`, `compiler/analysis/integer.{hpp,cpp}`, `tests/unit/analysis_fixture.hpp`, `tests/unit/analysis_declarations_test.cpp`, `tests/unit/analysis_integer_test.cpp`
- Modify: `CMakeLists.txt`, `tests/unit/CMakeLists.txt` (add `nex_add_analysis_test`, like `nex_add_names_test`), `tools/nex/{CMakeLists.txt,check.cpp,check.hpp}`, `tests/e2e/run_corpus_case.cmake` (the transitional rule in Global Constraints)
- Test: also `tests/unit/check_command_test.cpp`

**Interfaces:**
- Consumes: `names::Queries`.
- Produces (`analysis.hpp`):

```cpp
namespace nex::analysis {
enum class TypeKind : std::uint8_t {
    error, handed_off, untyped_integer, untyped_float, void_type, boolean,
    i8, i16, i32, i64, u8, u16, u32, u64, isize, usize, f32, f64,
    str, string, view, view_mut, buffer, array, option, result, alloc_error, file, io_error,
    structure, enumeration, generic_param,
};
struct TypeRef { std::uint32_t index{}; friend auto operator<=>(const TypeRef&, const TypeRef&) = default; };
struct TypeData {
    TypeKind kind{TypeKind::error};
    std::vector<TypeRef> arguments;          // element; success then error; generic arguments
    std::optional<std::uint64_t> length;     // array
    std::optional<names::SymbolId> symbol;   // structure, enumeration, generic_param
    friend auto operator<=>(const TypeData&, const TypeData&) = default;
};
class TypeTable {
public:
    TypeRef intern(TypeData data);
    TypeRef of(TypeKind kind);
    [[nodiscard]] const TypeData& get(TypeRef type) const noexcept;
    // As the reference writes it, for messages. Iterative.
    [[nodiscard]] std::string spell(TypeRef type, const names::Resolution& resolution) const;
};
struct ExprInfo { TypeRef type; std::optional<TypeRef> converted; };
enum class TargetKind : std::uint8_t {
    function, method, builtin_function, builtin_member, conversion, enum_case, field, constant, binding,
};
struct Target {
    TargetKind kind{};
    std::optional<names::SymbolId> symbol;   // none for a built-in member or a conversion
    std::string_view builtin_member;         // views the built-in table
    TypeRef type;                            // of a conversion: the target type
};
struct ParameterSite { FnId fn; std::uint32_t index{}; friend auto operator<=>(const ParameterSite&, const ParameterSite&) = default; };
using BindingSite = std::variant<StmtId, PatternId, ExprId, ParameterSite>;
struct SegmentInfo { std::optional<Target> target; TypeRef type; };
struct ModuleTypes {
    std::vector<std::optional<ExprInfo>> expressions;        // by ExprId.index
    std::vector<std::optional<Target>> targets;              // calls, members, cases, literals
    std::vector<std::optional<Target>> patterns;             // by PatternId.index: the case named
    std::map<std::uint32_t, std::vector<SegmentInfo>> paths; // by ExprId.index of a PathExpr
    std::map<BindingSite, TypeRef> bindings;
};
enum class HandoffReason : std::uint8_t {
    generic_operation, generic_member, generic_impl_member, generic_literal, unfixed_parameter,
    unchecked_interface,
};
struct Handoff { names::ModuleId module; Span at; HandoffReason reason{}; };
struct Analysis {
    TypeTable types;
    std::vector<ModuleTypes> modules;        // parallel to Package::modules
    std::vector<Handoff> handoffs;           // module order, then offset
    bool signatures_rejected{};
    std::vector<Diagnostic> diagnostics;     // ordered and limited
};
inline constexpr std::uint64_t kMatchWorkLimit = 100'000;
struct Options {
    std::size_t max_diagnostics{kDefaultMaxDiagnostics};
    std::uint64_t match_work_limit{kMatchWorkLimit};
};
// The resolution must be one of this package with no error diagnostic.
[[nodiscard]] Analysis analyze(const SourceMap& map, const names::Package& package,
                               const names::Resolution& resolution, const Options& options = {});
}
```

- Produces (`integer.hpp`, `detail`):

```cpp
inline constexpr std::size_t kMaxIntegerBits = 4'096;
// A signed integer with a magnitude of at most kMaxIntegerBits bits. nullopt: over that limit.
class ExactInteger {
public:
    // A literal as the lexer accepts it: decimal, 0x or 0b, with '_' between digits.
    [[nodiscard]] static std::optional<ExactInteger> parse(std::string_view literal);
    [[nodiscard]] std::optional<ExactInteger> add(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> subtract(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> multiply(const ExactInteger& other) const;
    // Truncates toward zero. nullopt also for a zero divisor.
    [[nodiscard]] std::optional<ExactInteger> divide(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> remainder(const ExactInteger& other) const;
    [[nodiscard]] ExactInteger negated() const;
    [[nodiscard]] bool is_zero() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> as_unsigned() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> as_signed() const noexcept;
    friend std::strong_ordering operator<=>(const ExactInteger&, const ExactInteger&) noexcept;
    friend bool operator==(const ExactInteger&, const ExactInteger&) = default;
};
```

- `codes.hpp`: constants built with `DiagnosticCode::code<N>()`: `kTypeMismatch` 401, `kNonExhaustive` 402, `kBadConversion` 403, `kBadOperand` 404, `kCannotInfer` 405, `kBadIndex` 406, `kBadLiteral` 407, `kMatchTooLarge` 408, `kUnhandledResult` 501, `kBadPropagate` 502, `kBadThrow` 503, `kBadReturn` 504, `kNotConstant` 701, `kConstantOverflow` 702, `kAssertFalse` 703.
- Fixture: `Typed type_check(std::vector<names_fixture::Module>, const Options& = {})` adds a failure on any name diagnostic; `std::vector<names_fixture::Reported> type_errors(std::string main_text)`; `std::vector<std::string> codes_in_body(std::string_view declarations, std::string_view statements)`, which wraps the statements as `fn f() {\n…\n}\n` and requires every diagnostic to be in the statements; `kDecls`:

```nex
struct Point { x: u8, y: u8 }
enum E { bad, worse(u8) }
fn byte() -> u8 { return 0 }
fn fallible() -> u8 throws(E) { return 0 }
```

Scope of this task: the types of written types (aliases followed, array lengths known only for a literal length until Task 12), parameters, results, `throws`, fields, payloads; the number of type arguments (D8); exact integers for literal lengths; E4a; alias cycles; R8; ordering and limit; driver wiring. The driver runs `analyze` when the resolution has no error, passes `--max-errors` as `Options::max_diagnostics`, prints its diagnostics, and gives `--emit` only when there is no error at all.

- [ ] **Step 1: Failing tests** (`AnalysisDeclarations`, `AnalysisLimit`):
  - `ParametersGetTheirTypes`: `type B = View<u8>\nfn f(a: B, b: Point, c: [u8; 3]) {}` with `Point` declared: binding types spell `View<u8>`, `Point`, `[u8; 3]`.
  - `TheSameTypeIsInternedOnce`: two `View<u8>` parameters have equal `TypeRef`.
  - `ALiteralLengthInAnyRadix`: `fn f(a: [u8; 0x10], b: [u8; 0b1_0000]) {}` → both spell `[u8; 16]`.
  - `AWrongNumberOfTypeArgumentsIsNX0401`, each at its line: `fn f(a: Result<u8>) {}`, `fn f(a: View) {}`, `fn f(a: u8<bool>) {}`, `fn f(a: Option<u8, u8>) {}`, `type B = View`, and `Pair` or `Pair<u8, u8>` for `struct Pair<T> { a: T }`. `View<u8>`, `Pair<u8>` and `Result<void, AllocError>` are clean.
  - `AnalysisIntegers.Values`: `parse` of `0xdead_BEEF`, `0b1010_0101` and `1_000_000` gives 3735928559, 165 and 1000000; `18446744073709551615 + 1 - 1` is `u64` max again; `(2^64 * 2^64) / 2^64` is `2^64`; `-7 / 2` is `-3` and `-7 % 2` is `-1`; a zero divisor and `u64` max squared seven times over are nullopt.
  - `AnInterfaceIsNoValueType`: `interface I { fn a() }\nfn f(x: I) {}` → `{NX0401, main, 2}`.
  - `AStructThatContainsItselfIsReportedOnce`: `struct A { b: B }\nstruct B { a: A }` → one `{NX0401, main, 1}`; `struct C { x: Option<C> }` → NX0401; `struct D { xs: Buffer<D> }` and `struct G { xs: View<G> }` → clean.
  - `AnAliasCycleIsReportedOnce`: `type A = B\ntype B = [A; 1]` → one `{NX0401, main, 1}`.
  - `ARejectedSignatureStopsBodies`: a self-containing struct plus `fn f() { let x = 5 }` → only the NX0401.
  - `KeepsTheFirstAndSaysHowManyAreLeft`: five bad parameter types, `max_diagnostics = 3` → three NX0401 and one NX0105.
  - In `check_command_test`: a file with `struct C { x: Option<C> }` exits 1 with NX0401 in `--json`, and `--emit=interface` prints nothing to standard output.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R "Analysis"`. Expected: the build fails.
- [ ] **Step 3: Implement.** Order declarations by a depth-first walk over containment with an explicit stack and three colours; report a cycle once, at the position of spec R8.
- [ ] **Step 4: Gate, then commit** `feat(analysis): declarations, types and the driver`.

## Task 4: The engine, literals, names and bindings

**Files:**
- Create: `compiler/analysis/{walker.hpp,walker.cpp,expressions.cpp,statements.cpp}`, `tests/unit/analysis_expressions_test.cpp`

**Interfaces:**
- Consumes: `TypeTable`, the declaration types of Task 3, `names::use_at`.
- Produces (`walker.hpp`, `detail`): the one work stack of the checker. An item is an expression or a statement with a step number and an optional expected type; an expression writes its `ExprInfo` before its parent resumes. `synthesizes(ExprId)` is computed once per body in one post-order pass and memoized: false for a `.case`, `[]`, `Option.none`, `Result.ok`/`err`, and a literal, untyped constant or operator over only those. `require(TypeRef actual, TypeRef expected, anchor)` reports D1 when they are not compatible (D2). Later tasks add one function per node kind.

Rules: spec "Expected and synthesized types", R1, R2, literals; reference "Integer literals", "Float literals". Also plain function calls (count and types of arguments), `print`, `assert`, `test` bodies, `const` use, assignment, and the value of `return` (NX0504 when its type is wrong).

- [ ] **Step 1: Failing tests** `AnalysisExpressions.BodyStatements`, table-driven with `codes_in_body(kDecls, …)`:

| Statements | Codes |
|---|---|
| `let x = 5` · `let x = 1 + 2` | NX0405 |
| `let x: u8 = 256` · `let x: u8 = -1` · `let x: f32 = 3.5e38` | NX0403 |
| `let x: i8 = -128` · `let x: f32 = 3.4e38` · `let x: u32 = 4_096` · `let done = false` · `let t = "café"` | none |
| `let x: f64 = 1` · `let x: u8 = 1.5` · `let x: u16 = byte()` · `print(1.5)` · `assert(1)` · `_ = byte(1)` · `let g = byte` | NX0401 |
| `print(1)` · `_ = 18446744073709551615` · `let x: u8 = byte()` | none |
| `_ = 18446744073709551616` | NX0403 |
| `let x: u8 = 0xFF` · `let x: u8 = 0b1111_1111` · `let x: u32 = 0xdead_BEEF` | none |
| `let x: u8 = 0x100` · `let x: u8 = 0b1_0000_0000` | NX0403 |
| `let x: Option = .none` | NX0401 |
| `var x: u8 = 0`, then `x = true` | NX0401 |

  Plus `AnalysisExpressions.AnUntypedConstantTakesEachUse`: with `const limit = 10`, `let a: u8 = limit` and `let b: i64 = limit` are clean, `let c: f32 = limit` is NX0401. `AnalysisExpressions.AWrongReturnValueIsNX0504`: `fn g() -> u8 {\n    return true\n}` → `{NX0504, main, 2}`; `fn h() {\n    return 1\n}` → `{NX0504, main, 2}`. `AnalysisExpressions.ADeepSumIsChecked`: 100,000 terms, no diagnostic with an annotation, one NX0405 without (label the executable `slow`).
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisExpressions`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** Integer literals go through `ExactInteger::parse`: it strips `0x` or `0b`, picks base 16 or 2, drops `_` and requires every character to be consumed. For a float, drop `_` and use `std::from_chars`, again consuming everything; for `f32`, out of range means NX0403 only when the value is too large, not too small.
- [ ] **Step 4: Gate, then commit** `feat(analysis): literals, bindings and calls`.

## Task 5: Operators, conversions, conditions and `for`

**Files:** Create `compiler/analysis/operators.cpp`, `tests/unit/analysis_operators_test.cpp`.

**Interfaces:** Consumes the walker of Task 4. Produces `Target{.kind = TargetKind::conversion, .type = …}` for `T(x)`.

Rules: spec "Conversions and operators", R3; reference "Integer types and conversions", "Conditions and operand types", "Mixed integer operand types", "For ranges". A binary node has no operator span: find the line by running `lex` over the source between the two operands and taking the first token that is the operator.

- [ ] **Step 1: Failing tests** (`codes_in_body` with `kDecls`):

| Statements | Codes |
|---|---|
| `let a: u8 = 1`, `let n: usize = 2`, `_ = a < n` · `var a: u8 = 1`, `a += 1.5` | NX0401 |
| `let a: u8 = 1`, `_ = u32(a) + 1`, `_ = usize(a)`, `_ = u8(a)` | none |
| `let a: u32 = 1`, `_ = u8(a)` · `let a: i8 = 1`, `_ = u16(a)` · `let a: u8 = 1`, `_ = f64(a)` · `_ = u8(true)` | NX0403 |
| `let n: u8 = 1`, `if n {` `}` · `_ = "a" == "b"` · `_ = true < false` · `let a: u8 = 1`, `_ = -a` · `_ = !1` | NX0404 |
| `_ = true == false` · `_ = 1 < 2` · `let c: u8 = 0`, `_ = 0 == c`, `_ = c == 0` | none |
| `for i in 0..3 {` `let k: usize = i` `}` | none |
| `let n: u8 = 1`, `let m: usize = 2`, `for i in n..m {` `}` | NX0401 |

  `Operators.TheLineIsTheOperatorsNotACommentsLine`: `_ = (a // +\n        +\n        b)` with `a: u8`, `b: usize` reports the line of the second `+`. The parentheses are needed: without them the first line ends the statement.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisOperators`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): operators and conversions`.

## Task 6: Structs, enums, members and the deferred lookups

**Files:** Create `compiler/analysis/aggregates.cpp`, `tests/unit/analysis_aggregates_test.cpp`.

**Interfaces:** Consumes `Queries::member_of`, `is_visible`, `Resolution::deferred`, the built-in table. Produces `targets` and `paths` entries for fields, cases, methods and built-in members, and `struct FoundMember { Target target; TypeRef type; };` and `[[nodiscard]] std::optional<FoundMember> member(TypeRef receiver, std::string_view name)` (`detail`), which Task 7 calls again after substitution.

Rules: spec "Calls, literals and patterns" (not patterns), "Built-in members", "Deferred lookups of slice 4" (all rows but `generic_type`, `result_value`), R11 excluded (Task 11). A missing name is reported once for each module, type and name. `self` has the type of its struct or `impl` target.

- [ ] **Step 1: Failing tests** (`codes_in_body`, `kDecls` plus `enum Light { on, off }`):

| Statements | Codes |
|---|---|
| `_ = Point { x: 1 }` · `_ = Point { x: 1, y: 2, z: 3 }` · `_ = Point { x: 1, x: 2, y: 3 }` · `_ = byte { x: 1 }` | NX0407 |
| `_ = Point { x: true, y: 1 }` · `_ = E.worse` · `let p = Point { x: 1, y: 2 }`, `_ = p.x(1)` | NX0401 |
| `let e: E = .worse(1)` · `_ = E.bad` · `let p = Point { x: 1, y: 2 }`, `let v: u8 = p.x` | none |
| `let e = .bad` · `let o = Option.none` | NX0405 |
| `let e: E = .nope` · `_ = u32.max` | NX0301 |
| `let s = "ab"`, `let n: usize = s.len`, `let b: View<u8> = s.bytes()` · `let o = Option.some(byte())` · `print(Light.on)` | none |
| `_ = E.bad == E.bad` | NX0404 |
| `print(Point { x: 1, y: 2 })` · `print(E.bad)` (`E` has a payload case) | NX0401 |

  Plus: `AFieldDefaultIsCheckedAgainstItsField` (`struct D { a: u8 = true }` → NX0401 at the default); `AMethodSeesSelf` (`struct S { n: u8\n fn get() -> u8 { return self.n } }` clean); `PathSegmentsAreRecorded` (for `p.x`, `paths` holds two entries, the second a `field`); `TheTestContextIsChecked` (in a `test` block, `expect.equal(byte(), 1)` and `expect.error(fallible(), .bad)` are clean, `expect.equal("a", "a")` is NX0401).
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisAggregates`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** A field of a value whose type `nex_names` can follow is already diagnosed there (NX0301, NX0302) and never reaches the checker. The checker's own cases need a receiver that names defers, such as an index or a `match` result; Task 8 tests them.
- [ ] **Step 4: Gate, then commit** `feat(analysis): aggregates, members and deferred lookups`.

## Task 7: Generic functions and handoffs to slice 6

**Files:** Create `compiler/analysis/generics.cpp`, `tests/unit/analysis_generics_test.cpp`.

**Interfaces:** Consumes `member(...)` of Task 6. Produces `Analysis::handoffs`.

Rules: spec "Handoffs to slice 6". Inference order: typed arguments, then the expected result type, then untyped literals (NX0405 or R1).

- [ ] **Step 1: Failing tests** with `fn id<T>(x: T) -> T { return x }`, `fn pick<T>(a: T, b: T) -> T { return a }`, `struct Point { x: u8 }`:

| Statements | Codes |
|---|---|
| `let y: u8 = id(1)` · `print(id(1))` · `let p = id(Point { x: 1 })`, `let v: u8 = p.x` | none |
| `let y = id(1)` | NX0405 |
| `let a: u8 = 1`, `let n: usize = 2`, `_ = pick(a, n)` | NX0401 |

  `AGenericBodyIsHandedOffNotReported`: `fn g<T>(a: T, b: T) {\n    _ = a.foo\n    _ = a < b\n}` → no diagnostic; `handoffs` holds `generic_member` and `generic_operation`. `ReturningALiteralForTIsNX0401`. `AUserGenericStructIsHandedOff`: `struct Pair<T> { a: T }` literal and field access → no diagnostic, one `generic_literal` or `generic_member` each. `UnfixedParameterIsHandedOff`: `fn make<T>() -> Option<T>` called in `_ = make()` → `unfixed_parameter`. `InterfacesAreHandedOff`: an `impl` of an interface with a wrong method → no diagnostic, one `unchecked_interface`. `AGenericParameterIsNoValue`: `fn h<T>() {\n    _ = T\n}` → `{NX0401, main, 2}`. `AMemberFromAnArrayImplIsHandedOff`: a method declared by `impl I for [u8; 2]` and called on a `[u8; 2]` → no diagnostic, one `generic_impl_member`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisGenerics`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): generic calls and handoffs`.

## Task 8: Arrays, views and indexing

**Files:** Create `compiler/analysis/arrays.cpp`, `tests/unit/analysis_arrays_test.cpp`.

**Interfaces:** Produces `ExprInfo::converted` where a view is formed, and `[[nodiscard]] bool is_copy(TypeRef)` (`detail`, iterative, reference "Copy types").

Rules: spec "Views, arrays and indexing"; reference "Forming a view", "Bounds-checked indexing and get", "Static data". Constant indexes and bounds are checked here for literals; Task 12 adds named constants.

- [ ] **Step 1: Failing tests** with `fn take_view(v: View<u8>) {}`, `fn edit_view(edit v: ViewMut<u8>) {}`, `fn owned(take v: View<u8>) {}`:

| Statements | Codes |
|---|---|
| `let a: [u8; 3] = [1, 2, 3]`, `let v: View<u8> = a`, `take_view(a)`, `_ = a[0]`, `_ = a[1..]`, `_ = a[^4..]` | none |
| `var a: [u8; 3] = [1, 2, 3]`, `edit_view(a)` | none |
| `let xs = []` | NX0405 |
| `let a: [u8; 2] = [1, 2, 3]` · `let a: [u8; 1] = [1]`, `owned(a)` · `var a: [u8; 1] = [1]`, `let w: ViewMut<u8> = a`, `take_view(w)` | NX0401 |
| `let a: [u8; 3] = [1, 2, 3]`, `_ = a[3]` · `let a: [u8; 3] = [1, 2, 3]`, `_ = a[1..4]` · `let a: [u8; 3] = [1, 2, 3]`, `_ = a[2..1]` · `let a: [u8; 3] = [1, 2, 3]`, `let i: u8 = 0`, `_ = a[i]` | NX0406 |
| `let s = "ab"`, `_ = s[0]` | NX0404 |
| `let s = "ab"`, `let t: str = s[0..1]` · `let a: [u8; 2] = [1, 2]`, `let b: [u8; 3] = [..a, 3]` · `let o: Option<u8> = a.get(0)` | none |
| `let a: [u8; 2] = [1, 2]`, `let v: View<u8> = a`, `_ = [..v]` | NX0401 |

  `AMissingMemberIsReportedOnce`: `let a: [Point; 1] = [Point { x: 1, y: 2 }]`, then `_ = a[0].z` twice → one NX0301, at the first. `APrivateFieldFromAnotherModuleIsNX0302`: `lib` has `pub struct S { pub a: u8, b: u8 }` and `pub fn all() -> [S; 1]`; `_ = all()[0].b` in `main` → NX0302. `GetNeedsACopyElement`: `fn g(v: View<String>) {\n    _ = v.get(0)\n}` → NX0401. `ConvertedTypesAreRecorded`: the argument `a` of `take_view(a)` has `converted` spelling `View<u8>`. `AViewFromAViewMutBindingIsNotReportedHere`: forming `ViewMut` from a `str` or `View` records `converted` and no diagnostic, and a range of a `ViewMut<u8>` parameter has type `ViewMut<u8>`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisArrays`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): arrays, views and indexing`.

## Task 9: `match` and exhaustiveness

**Files:** Create `compiler/analysis/patterns.cpp`, `tests/unit/analysis_match_test.cpp`.

**Interfaces:** Produces `bindings[PatternId]` and, for every case pattern, `patterns[PatternId]` with `TargetKind::enum_case`; a built-in case (`.some`, `.ok`) carries its name in `builtin_member`.

Rules: spec "Calls, literals and patterns" (match), R6, R7, D5; reference "Exhaustive match", "Arms must name cases of the scrutinee type". A block arm has type `void`; all arms have one type. Exhaustiveness is the usual specialization of a pattern matrix, on an explicit stack of (matrix, column) frames, stopping at the first uncovered case.

- [ ] **Step 1: Failing tests** with `enum C { a, b, c(u8) }`, `enum E { bad }` and `fn f(x: C, o: Option<C>, n: u8) { … }`:

| Statements | Codes |
|---|---|
| `_ = match x { .a => 1, .b => 2 }` · `_ = match o { .some(.a) => 1, .some(.b) => 2, .none => 0 }` | NX0402 |
| `_ = match x { .a => 1, .b => 2, .c(v) => v }` · `_ = match x { C.a => 1, _ => 2 }` · `_ = match o { .some(.a) => 1, .some(y) => 2, .none => 0 }` | none |
| `_ = match x { .d => 1, _ => 2 }` | NX0301 |
| `_ = match x { .c => 1, _ => 2 }` · `_ = match x { .a(v) => 1, _ => 2 }` · `_ = match n { _ => 1 }` · `_ = match x { .a => 1, _ => true }` · `_ = match x { E.bad => 1, _ => 2 }` | NX0401 |

  `CasePatternsRecordTheirCase`: in `.some(.c(v))` both case patterns have a target, naming `some` and `c`. `ArmsTakeTheExpectedType`: `let r: u8 = match x { .a => 1, _ => 2 }` clean, both literals `u8`. `AHugeMatchHitsTheLimit`: `match_work_limit = 10` with 20 arms → one `{NX0408, main, <line of match>}`. `AWideMatchIsLinear`: an enum of 10,000 cases, all named, under the default limit → clean.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisMatch`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): match exhaustiveness`.

## Task 10: `throws`, `?`, `throw`, `catch` and return forms

**Files:** Create `compiler/analysis/results.cpp`, `tests/unit/analysis_results_test.cpp`.

**Interfaces:** Produces `[[nodiscard]] bool completes_normally(names::ModuleId module, StmtId block)` (`detail`), which Task 11 uses too.

Rules: spec "Results, `throw` and `return`" and R9; reference "throw and return forms" (the table of forms), "The propagation operator", "catch with a fallback value". A `test` block accepts `?` with any error type.

- [ ] **Step 1: Failing tests** with `enum E { bad, worse(u8) }`, `enum F { other }`, `fn g() -> u8 throws(E) { return 0 }`, `fn v() throws(E) {}`; each row is a whole function:

| Function | Codes |
|---|---|
| `fn f() -> u8 { return g()? }` · `fn f() -> u8 { throw .bad }` | NX0502, NX0503 |
| `fn f() throws(F) { _ = g()? }` · `fn f() { let x: u8 = 0 _ = x? }` (on lines) | NX0502 |
| `fn f() throws(E) { throw .no_such_case }` · `throw .bad(true)` · `throw F.other` | NX0503 |
| `fn f() -> u8 throws(E) { return g() }` · `fn f() -> u8 { return }` | NX0504 |
| `fn f(c: bool) -> u8 { if c { return 1 } }` · `fn f() -> u8 { for i in 0..1 { return 1 } }` | NX0504 at the closing `}` |
| `fn f(c: bool) -> u8 { if c { return 1 } else { return 2 } }` · `fn f() throws(E) { v()? }` · `fn f() -> Result<u8, E> { return .ok(1) }` · `fn f() -> u8 throws(E) { throw .worse(1) }` | none |
| `let x: u8 = g() catch 1` | none |
| `let x: u8 = g() catch true` | NX0401 |
| in `fn f() throws(F)`: `let x: u8 = g() catch \|e\| { throw .other }` · `let x: u8 = g() catch { return }` · `v() catch { print(1) }` | none |
| `let x: u8 = g() catch { print(1) }` · `_ = 1 catch 2` | NX0401 |

  `OneErrorTypeUnderTwoNamesPropagates`: `lib` has `pub enum E { bad }`; `other` imports `lib.{E as B}` and has `pub fn g() throws(B) {}`; `main` imports `lib.{E as A}` and `other.{g}` and calls `g()?` in a `throws(A)` function → clean. `TheCaughtErrorHasTheErrorType`: `bindings` of the catch expression spells `E`. `ATestBlockAcceptsAnyError`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisResults`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): errors, results and return forms`.

## Task 11: Result handling

**Files:** Create `compiler/analysis/handling.cpp`, `tests/unit/analysis_handling_test.cpp`.

**Interfaces:** Consumes the `ExprInfo` and `bindings` tables and `completes_normally`. Runs over each checked body.

Rules: spec R10 and R11. A forward walk of the structured statements keeps the set of bindings that are **pending** (holding an unhandled result on some path that reaches here). After `if` or `match` it is the union over the arms that continue. A `for` loop has a back edge: the set at the entry of its body is the union of the set before the loop and the set at the end of the body, repeated until it stops growing, so what one iteration leaves pending is seen by the next. Diagnostics are reported after the sets have settled, once for each site. The set after the loop is that settled entry set, since the body may run no times. A binding declared in the body is checked at the end of the body. The right operand of `&&` and `||` and a `catch` fallback are one path of two. A path that leaves by `?` or `throw` checks nothing.

- [ ] **Step 1: Failing tests** with `enum E { bad }`, `fn g() -> u8 throws(E) { return 0 }`, `fn b() -> bool throws(E) { return true }`, `fn use(r: Result<u8, E>) {}`; `c: bool` is a parameter:

In this table the spans of a row are the lines of one body.

| Body | Diagnostic |
|---|---|
| `g()` | NX0501 at the statement |
| `let r = g()` | NX0501 at the `let` |
| `let r = g()` · `if c { _ = r }` | NX0501 at the `let` |
| `let r = g()` · `for i in 0..1 { _ = r }` | NX0501 at the `let` |
| `let r = g()` · `let s = r` | NX0501 at `let s` |
| `var r = g()` · `r = g()` · `_ = r` | NX0501 at the assignment |
| `var r = g()` · `_ = r` · `for i in 0..2 {` · `r = g()` · `}` · `_ = r` | NX0501 at `r = g()` in the loop |
| `var r = g()` · `for i in 0..2 {` · `r = g()` · `_ = r` · `}` | NX0501 at `r = g()` in the loop |
| `var r = g()` · `_ = r` · `for i in 0..2 {` · `r = g()` · `_ = r` · `}` | none |
| `let r = g()` · `return` | NX0501 at the `let` |
| `let r = b()` · `_ = c && (r catch false)` | NX0501 at the `let` |
| `let r = g()` · `_ = r.value` | one NX0501 at the member |
| `let r = g()` · then each of `_ = r`, `use(r)`, `_ = r catch 0`, `if c { _ = r } else { _ = r }`, `_ = match r { .ok(x) => x, .err(_) => 0 }` | none |
| in a `throws(E)` function: `let r = g()` · `_ = g()?` · `_ = r` | none |

  Plus: `AnUnhandledTakeParameterIsReportedAtTheBrace`: `fn f(take r: Result<u8, E>) {\n}` → `{NX0501, main, 2}`, and a body error in another function of the same file is still reported (it is no signature error). `AReadParameterNeedsNoHandling`. `AMoveCarriedRoundTheLoop`, which needs a third round: `var a = g()`, `_ = a`, `var b = g()`, `_ = b`, `for i in 0..3 {`, `a = b`, `b = g()`, `}`, `_ = a`, `_ = b` → one NX0501, at `a = b`. `NestedLoopsSettle`: 200 nested `for` loops around the assignment of the first loop row finish within the test timeout, with the one diagnostic.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisHandling`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** Keep the pending set as a bit set indexed by the body's `Result` bindings, so that a long `if` chain stays linear in (statements × words). Settle loops with a worklist over the body's blocks rather than by walking a nested loop from the start each round. Sets only grow, so it ends.
- [ ] **Step 4: Gate, then commit** `feat(analysis): every result is handled`.

## Task 12: Constants and compile-time assertions

**Files:** Create `compiler/analysis/{constants.hpp,constants.cpp}`, `tests/unit/analysis_constants_test.cpp`; modify `declarations.cpp` (array lengths), `arrays.cpp` (named constants as indexes).

**Interfaces:** Produces (`detail`):

```cpp
// Integer values are ExactInteger (integer.hpp).
struct ValueId { std::uint32_t index{}; };   // into the evaluator's pool, so no value nests
// nullopt: reported, or depends on something already reported.
[[nodiscard]] std::optional<ValueId> evaluate(names::ModuleId module, ExprId expr, TypeRef expected);
```

Rules: spec "Constants", R12, R15, D3, D4, D9; reference "Overflow and constants", "Compile-time assertions". The checker types an initializer first and then evaluates it. Constants are processed on demand in dependency order with an explicit stack, so an array length can name a constant whose type has an array length.

- [ ] **Step 1: Failing tests**:

In this table the spans of a row are the lines of one source, except that the two rows of single constants that fail are one source per span.

| Source | Diagnostic |
|---|---|
| `const a: u8 = 200 + 100 - 100` | NX0702 |
| `const a: u8 = 256` | NX0403 |
| `const a: i32 = 1 / 0` · `const a: i64 = -(-9223372036854775808)` | NX0702 |
| `const a = 18446744073709551615 + 1 - 1` · `comptime assert(a == 18446744073709551615)` | none |
| `const a = 18446744073709551615 + 1` | none while unused |
| `const a = 18446744073709551615 + 1` · `const b: u64 = a` | NX0403, at line 2 |
| `comptime assert(-7 / 2 == -3)` · `comptime assert(-7 % 2 == -1)` | none |
| `comptime assert(0xFF == 255)` · `comptime assert(0b1010_0101 == 165)` · `comptime assert(0xdead_BEEF == 3735928559)` · `comptime assert(1_000_000 == 1000000)` · `comptime assert(2.5e-3 == 0.0025)` · `comptime assert(1_000.5 == 1000.5)` | none |
| `fn g() -> u8 { return 0 }` · `const a: u8 = g()` | NX0701 |
| `const a = b` · `const b = a` | one NX0701, at line 1 |
| `comptime assert(1 < 2)` · `const n: usize = 4` · `comptime assert(n == 4)` | none |
| `comptime assert(false)` | NX0703 |
| `fn g() -> bool { return true }` · `comptime assert(g())` | NX0701 |

  Plus: `AConstantSetsAnArrayLength` (`const n: usize = 2 + 2\nfn f(a: [u8; n]) { let b: [u8; 4] = a }` — clean); `AConstantIndexOutOfRangeIsNX0406`; `FieldsAndElementsOfConstantsAreConstant`; `ArithmeticInABodyIsNotFolded` (`let a: u8 = 200 + 100` clean); `RepeatedSquaringStopsAtTheLimit` (`const a0 = 18446744073709551615`, then `const aN = aM * aM` seven times → one NX0702); `DoublingSpreadsOverflowWithoutExpanding` (`const a0: [u8; 1] = [0]`, then `const aN = [..aM, ..aM]` 70 times → one NX0702, test finishes in seconds); `ABadConstantIsReportedOnce` (`const a: u8 = 1 / 0` used 1,000 times → one NX0702).
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R AnalysisConstants`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): required constants`.

## Task 13: Corpus, closure, determinism and depth

**Files:**
- Create: `tests/conformance/pass/catch_block_converts_error.nex`, `tests/conformance/fail/{catch_fallback_mismatch,struct_contains_itself,result_dropped_on_one_path,member_of_result}.nex`, `tests/unit/{analysis_dump.hpp,analysis_closure_test.cpp,analysis_depth_test.cpp}`
- Modify: `tests/conformance/coverage.txt`, the case counts (`tests/e2e/CMakeLists.txt` 111 cases and 126 files, `tests/unit/corpus_parse_test.cpp` 38 pass and 73 fail, `tests/unit/lexer_recovery_test.cpp`, `tests/conformance/README.md`, the comment in `run_corpus_case.cmake`)

Expected codes of the new cases: `catch_fallback_mismatch` NX0401, `struct_contains_itself` NX0401, `result_dropped_on_one_path` NX0501, `member_of_result` NX0501. The pass case opens a `File`, converts the error with a `catch` block that throws, and closes the file once with `?`. Headers follow [the corpus contract](../contracts/conformance-corpus.md).

- [ ] **Step 1: Write the cases**, run the red step (the configure picks up the new files), then `ctest --preset clang-cl-debug -j 6 -R nex_corpus`. Expected: the count tests fail. Update the numbers, run both again, and every test passes.
- [ ] **Step 2: Failing tests** `AnalysisClosure`:
  - `NoDeferredLookupIsLeftOpen`: for every accepted corpus case, each `Resolution::deferred` entry has a segment or expression target (for a `PatternId` node, a pattern target), or a handoff at or around its span.
  - `EveryValueExpressionHasATypeOrAHandoff`: every `ExprId` of the accepted corpus, callees that name a function, method or conversion excepted, has an `ExprInfo` that is not `error`.
  - `TheDumpDoesNotDependOnModuleOrder`: `analysis_dump.hpp` renders types, expression and pattern targets, bindings and handoffs; two packages built from the same modules in two orders give equal text.
  - `AnalysisDepth.LongContainmentChainsAreLinear` (100,000 structs, then 100,000 array aliases), `LongIfChainsAreHandled`, `LongConstantChainsAreLinear` (100,000 constants each naming the one before), registered by hand with `LABELS slow TIMEOUT 300`, as `names_signature_depth_test` is.
- [ ] **Step 3: Fix what they find.**
- [ ] **Step 4: Gate, then commit** `test: slice 5 corpus, closure and depth`.

## Task 14: Documentation

**Files:** Modify `docs/language/reference.md` (R1 to R6 and R8 to R15, each in the section the rule belongs to, labelled Draft), `docs/contracts/diagnostic-codes.md` (widen NX0401, NX0404, NX0407, NX0501, NX0701, NX0702; add NX0408; the line saying which groups are reported), `docs/architecture.md` (the implemented pipeline, `nex_analysis`), `docs/specs/2026-12-17-slice-4-names-modules.md` (E3 and E4c sentences), `docs/decisions/0011-names-and-modules.md` (a line pointing to the proposals; status unchanged), `.claude/CLAUDE.md` (what `nex check` does, case counts), the `docs/language/features.md` rows that name slice 5 work. Create `docs/decisions/0012-type-checking.md`, status Proposed: the separate library, the side tables, the lookup interface, decisions D1 to D9.

- [ ] **Step 1: Write them.** Claim only what a test shows.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 6 -R "corpus|grammar"`. Expected: PASS.
- [ ] **Step 3: Commit** `docs: slice 5`.

## Task 15: Final gate

- [ ] **Step 1:**

```sh
cmake --build --preset clang-cl-debug --parallel 6
ctest --preset clang-cl-debug -j 6
cmake --preset msvc-debug
cmake --build --preset msvc-debug --parallel 6
ctest --preset msvc-debug -j 6
cmake --preset gcc-debug
cmake --build --preset gcc-debug --parallel 6
ctest --preset gcc-debug -j 6
cmake -S . -B build/lib -G Ninja -DNEX_BUILD_TESTS=OFF
cmake --build build/lib --parallel 6
cmake --build --preset clang-cl-debug --target format-check
cmake --build --preset clang-cl-debug --target tidy --parallel 6 -- -k 0
```

Expected: every build without warnings, every test passes, `format-check` and `tidy` print no finding.

- [ ] **Step 2: Fix the findings, rerun what they touched, and commit** `fix: slice 5 final gate findings`.

## Order

The tasks run in order. Each one consumes the interfaces of the ones before it and most touch the walker, so none run in parallel. A slice 3 refactor of `compiler/frontend/` is in progress on another branch; if it merges first, Tasks 4 to 9 may need their tree accesses adjusted.
