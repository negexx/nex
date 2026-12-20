# Slice 7: Control-Flow Form Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Every function, method, test block and struct field default of a package that `nex check` accepts lowers to a verified control-flow graph over places and numbered temporaries, printed by `nex check --emit=cfg`.

**Architecture:** A new part of `nex_analysis` in `compiler/analysis/flow/` (namespace `nex::analysis::flow`) reads the syntax trees, the `Resolution` and the `Analysis` of a package with no error and builds one `Graph` per body with an explicit work stack. One function derives guard facts, one function lists what an instruction consumes, a verifier checks six rules in time linear up to a logarithm, and a printer gives deterministic text. The driver gains `--emit=cfg`; nothing else in `nex check` changes.

**Tech Stack:** C++23, CMake 3.28+, Ninja, CTest, GoogleTest (vcpkg), clang-format and clang-tidy 23.1.7.

**Spec:** [docs/specs/2026-12-20-slice-7-control-flow.md](../specs/2026-12-20-slice-7-control-flow.md). Read it before any task. The plan argues from it and does not repeat its rules. The language rules are in the [reference](../language/reference.md): read [implicit transfer sites](../language/reference.md#implicit-transfer-sites), [cleanup order](../language/reference.md#cleanup-order) and [described signatures](../language/reference.md#described-signatures) before Task 6.

## Global Constraints

- No walk recurses on the input ([ADR 0010](../decisions/0010-syntax-tree-and-recovery.md), topic 9): lowering, verifying and printing are linear in the syntax and the graph, up to a logarithm. clang-tidy `misc-no-recursion` stays silent with no NOLINT.
- [C++ standard](../contracts/cpp-style.md). No new dependency. No change to `compiler/frontend/`. Errors are values: the verifier returns problems, it does not throw.
- Slice 6 is built at the same time on `slice-6-generics`. Edits to files it shares (`analysis.hpp`, `context.*`, `declarations.cpp`, the CMake files, `tools/nex/`, the docs) stay small and additive. Do not merge or edit `refactor/slice-4`. The ADR is number 0015.
- Built-in method modes come only from slice 6's first commit (Task 13). Slice 7 keeps no second copy of them.
- Anti-goals of the spec hold in every task: one place decides evaluation order (the lowering), `end-scope` is never read as "destroy", nothing unknown is guessed (it is marked open), and `nex check` accepts and reports exactly what it did.
- Builds, tests and tidy use at most 3 parallel jobs. `tidy` runs once, in Task 14, and in no other task.
- Test first: each behaviour has a test that fails before its code exists. A golden graph and a path trace are written by hand from the source before the code that produces it.
- Commands run in a shell where `vcvars64.bat` has run and `VCPKG_ROOT` is set, with the LLVM 23.1.7 tools first on `PATH`: `cmd.exe`, or Git Bash with `MSYS_NO_PATHCONV=1` through a batch file that calls `vcvars64.bat` first ([conformance README](../../tests/conformance/README.md)). Never push or merge.
- Commit (bash), with no address written into any file:

  ```bash
  git -c user.name="Never" -c user.email="$(git log -1 --format=%ae)" commit -m "<message>" -m "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>"
  ```

**The gate** (every C++ task, after its tests pass):

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug --parallel 3
ctest --preset quick-clang-cl-debug -j 3
ctest --preset clang-cl-debug -j 3 -R nex_corpus
cmake --build --preset clang-cl-debug --target format-check
```

Expected: no warning, every test passes, `format-check` prints no finding. Report the output with the task.

**The red step.** `ctest` runs binaries that exist, so every step that runs a failing test builds first. A new source or test file is added to its `CMakeLists.txt` in the step that creates it. A build that fails because the thing under test does not exist yet is a red result.

## Review Focus

1. An early exit (`?`, `return`, `throw`) inside a `match` arm or `catch` handler, where a later arm creates an owned temporary: the exit's chain must include that temporary, so the verifier passes. Test: Task 10, `FlowHandling.AnExitInAnArmSeesTemporariesOfLaterArms`.
2. Two bindings of one name in nested blocks, a parameter shadowed by a local: each use reaches its own local, printed `x` and `x#2`. Test: Task 6, `FlowLower.ShadowedNamesAreDistinctLocals`.
3. A method that names a field bare, a generic method of a generic struct, an `impl` method: each lowers once, with `self` as the root, and an open field where the tables hand it off. Test: Task 6, `FlowLower.MethodsReadFieldsThroughSelf`.
4. An arm that no value reaches and that holds a `?` or a `return`: its edges reach chains and joins, and the reachable blocks still verify. Test: Task 10, `FlowHandling.AnUnreachedArmWithAnExitVerifies`.
5. A `?` inside a `for` body and a call in a loop bound: the exit leaves through the loop's open items, and the bound is evaluated once. Tests: Task 10, `FlowHandling.AQuestionMarkInALoopLeavesThroughItsItems`; Task 7, `FlowControl.ALoopBoundIsEvaluatedOnce`.

## Decisions this plan takes where the spec leaves a choice

Binding for every task. Task 12 records them in ADR 0015.

| # | Decision |
|---|---|
| F1 | **Two additions to `Analysis`, not one.** The spec names only the unreached arms. Lowering also needs what the checker declared and keeps in `detail::DeclaredTypes`: the type of `self` (no table has it when `self` is not used), of a field (for a default's `$ret`), and the value a function returns (`Result<T, E>` for `throws(E)` must be interned, and the `TypeTable` in `Analysis` is const to lowering). Task 1 adds `declared` and `returned`. Flagged for the owner. |
| F2 | `$ret` exists for a function whose result is not `void` or that throws, and for a field default. A `test` and a `void` function that does not throw have none. |
| F3 | Markers (`begin`, `end-scope`) for: `let`, `var`, pattern bindings, `catch` captures, the `for` binding, `take` parameters and a `take` receiver, owned temporaries, join locals. None for `read`/`edit` parameters and receivers, the hidden loop counter, `$ret`. An owned temporary is begun immediately before its defining instruction unless F5 hoists it. |
| F4 | Statement lifetime. The temporaries and join locals of a statement end after it, in reverse order of creation, before the next statement. For `if`, `for` and a `match` statement that includes the header (condition, bounds, scrutinee): they end after the whole statement. An expression body and a field default are one statement. |
| F5 | Hoisting. Inside one statement, an item with statement lifetime that is created after a *rejoining* fork of that statement (`&&`, `||`, a `match` or `catch`, whether its value is used or it stands as a statement, a condition) is begun in the block where the statement's first rejoining fork branched. `?` does not rejoin and hoists nothing. Exits lowered while a hoist region is open are patched when the outermost region closes (algorithm in Task 5). |
| F6 | Exit chains. Every exit, the normal end of the body included, jumps to `chain(top of the open stack)`. `chain(root)` is the one block with `return`. A chain block for item X holds `end-scope X` and jumps to the chain of X's parent. Chains are made when first needed, from the nearest existing chain down. |
| F7 | Read sites. `holds_view` counts `View`, `ViewMut` and `str` at any depth. A read of a temporary: a `Copy` temporary is passed as it is; any other is `borrow read %t`. A value at a transfer site that is a temporary is passed as it is (it is consumed). |
| F8 | `print` and `assert` take their arguments at a read site. Slice 6 adds modes to built-in *methods* only; built-in functions have none in the table. Flagged for the owner. |
| F9 | The `expect` receiver of `expect.equal` and `expect.error` is no operand: the callee is `expect.equal` and the arguments follow. |
| F10 | Until Task 13, a call of a built-in method has its known callee and `access?` operands, never a guessed mode. No golden test before Task 13 calls a built-in method; `.len` is the `len` instruction and needs no mode. |
| F11 | `Copyness` is three-valued in `flow/modes.cpp` and mirrors the checker's private `Walker::is_copy` (which counts unknown as `Copy`). Flagged: slice 6 adds `Copy` constraints there; one shared rule should follow. |
| F12 | A local `const` statement lowers to nothing, and a read of its name is `const <name>`. A `comptime assert` statement lowers to nothing. |
| F13 | `fact_of` looks for the defining instruction of the condition in the branch's own block only. The lowering always puts the comparison there; a condition defined elsewhere gives no fact. |

## Files

| File | Holds |
|---|---|
| `compiler/analysis/flow/graph.hpp` | The data model: IDs, places, accesses, instructions, terminators, blocks, `Graph`, `GraphSet` |
| `compiler/analysis/flow/flow.hpp` | The public entry points: build, verify, facts, consumption, reachability, print, emit |
| `compiler/analysis/flow/facts.cpp` | `fact_of`, `consumed`, `reachable` |
| `compiler/analysis/flow/print.cpp` | The printer |
| `compiler/analysis/flow/dominators.{hpp,cpp}` | Internal: iterative Lengauer–Tarjan and a pre/post-numbered dominator tree |
| `compiler/analysis/flow/verify.cpp` | The verifier |
| `compiler/analysis/flow/modes.{hpp,cpp}` | Internal: `Copyness`, `holds_view`, `access_at`, call modes |
| `compiler/analysis/flow/builder.{hpp,cpp}` | Internal: `GraphBuilder`, the scope stack, hoisting, chains, patching |
| `compiler/analysis/flow/lowering.hpp` | Internal: the `Lowerer` class, its frames and values |
| `compiler/analysis/flow/lower.cpp` | `build_graphs`, the graph list, bodies, statements |
| `compiler/analysis/flow/lower_values.cpp` | Names, places, literals, operators, calls, conversions |
| `compiler/analysis/flow/lower_aggregates.cpp` | Struct, array and case literals, defaults, views |
| `compiler/analysis/flow/lower_control.cpp` | Conditions, `if`, `for`, `match`, `?`, `catch`, `throw`, `return` |
| `compiler/analysis/flow/lower_index.cpp` | Indexing, ranges, assignment |
| `tests/unit/flow_fixture.hpp` | `lowered`, `printed`, `trace`, hand-built graph helpers |
| `tests/unit/flow_*_test.cpp` | One test file per task |

---

## Task 1: Two additions to `Analysis`

**Files:**
- Modify: `compiler/analysis/analysis.hpp`, `compiler/analysis/context.hpp:121` (comment only), `compiler/analysis/context.cpp` (`finish`), `compiler/analysis/declarations.cpp` (`declare_function`)
- Test: `tests/unit/analysis_match_test.cpp`, `tests/unit/analysis_declarations_test.cpp`

**Interfaces:**
- Produces, in `struct Analysis`, after `handoffs`:

```cpp
    // The arms of a match that no value reaches, by module index and the ExprId.index of the arm's
    // body (slice 7).
    std::set<std::pair<std::uint32_t, std::uint32_t>> unreached_arms;
    // By SymbolId, what the declarations say of a parameter, a self, a field, a constant annotation,
    // an alias target, a struct or an enum (as detail::DeclaredTypes::symbols); nullopt for none.
    std::vector<std::optional<TypeRef>> declared;
    // By the SymbolId of a function or method with a body: the type of the value it returns, its
    // result or, for throws(E), Result<result, E>.
    std::map<names::SymbolId, TypeRef> returned;
```

`finish` moves `context.unreached_arms` and `context.declared.symbols` into the result. `declare_function` interns and records `returned`. `Context::unreached_arms` stays where the checker fills it.

- [ ] **Step 1: Failing tests.**

```cpp
TEST(AnalysisMatch, TheUnreachedArmsAreInTheAnalysis) {
    const auto typed = type_check({{.path = "main", .text =
        "enum E { a, b }\nfn f(e: E) -> u8 {\n    return match e {\n        _ => 1,\n        .a => 2,\n    }\n}\n"}});
    ASSERT_EQ(typed.analysis.unreached_arms.size(), 1U);
    // the body of `.a => 2` is the literal 2, on line 5
    EXPECT_EQ(line_of(typed, typed.analysis.unreached_arms.begin()->second), 5U);
}
TEST(AnalysisDeclarations, ReturnedAndDeclaredTypesAreKept) {
    // fn g() -> u8 throws(E): returned is Result<u8, E>; fn h() -> u8: u8; fn v(): void.
    // struct S { x: u8 = 1, fn get() -> u8 => x }: declared[x] is u8, declared[self of get] is S.
}
```

Spell the types with `TypeTable::spell` and compare to `"Result<u8, E>"`, `"u8"`, `"void"`, `"S"`. `line_of` is a local helper: the line of an `ExprId` of module 0.

- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R "AnalysisMatch|AnalysisDeclarations"`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(analysis): keep unreached arms and declared types for slice 7`.

## Task 2: The graph model, facts and consumption

**Files:**
- Create: `compiler/analysis/flow/graph.hpp`, `compiler/analysis/flow/flow.hpp`, `compiler/analysis/flow/facts.cpp`, `tests/unit/flow_fixture.hpp`, `tests/unit/flow_graph_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt` (add `flow/facts.cpp`), `tests/unit/CMakeLists.txt` (`nex_add_analysis_test(flow_graph_test flow_graph_test.cpp)`)

**Interfaces:**
- Produces (`graph.hpp`, namespace `nex::analysis::flow`). Every ID is a dense index; `%n` prints `TempId{n - 1}`.

```cpp
struct BlockId { std::uint32_t index{}; friend auto operator<=>(const BlockId&, const BlockId&) = default; };
struct TempId  { std::uint32_t index{}; friend auto operator<=>(const TempId&, const TempId&) = default; };
struct LocalId { std::uint32_t index{}; friend auto operator<=>(const LocalId&, const LocalId&) = default; };

enum class LocalKind : std::uint8_t { parameter, self, binding, join, counter, result };
// The mode of a parameter or a receiver: implicit_read prints nothing, read prints "read".
struct Local {
    LocalKind kind{};
    std::string_view name;   // views the source map; empty for join, counter and result
    TypeRef type;
    Span span;
    std::optional<AccessMode> mode;  // parameter and self only
    bool marked{};           // it has begin and end-scope markers (decision F3)
};
enum class TempKind : std::uint8_t { value, loan, static_view };
struct Temp {
    TypeRef type;
    Span span;
    TempKind kind{};
    bool owned{};  // a value whose type is not known to be Copy; never a loan or a static view
};

using Root = std::variant<LocalId, TempId>;
enum class ProjectionKind : std::uint8_t { field, open_field, element, payload };
struct Projection {
    ProjectionKind kind{};
    std::optional<names::SymbolId> symbol;  // field; payload: the case
    std::string_view name;                  // field, open field and payload names
    std::optional<TempId> index;            // element
    std::uint32_t position{};               // payload of a user case
    friend bool operator==(const Projection&, const Projection&) = default;
};
struct Place {
    Root root;
    std::vector<Projection> projections;
    friend bool operator==(const Place&, const Place&) = default;
};

enum class Access : std::uint8_t {
    copy, move, transfer_open, borrow_read, borrow_edit, view_read, view_edit, access_open,
};

struct Read { TempId result; Access access{}; Place place; };
// A literal by its source span, a named constant, or a synthesized bool.
struct Const { TempId result; std::variant<Span, names::SymbolId, bool> value; };
struct Static { TempId result; std::uint32_t elements{}; };
struct UnaryInstr { TempId result; UnaryOp op{}; TempId operand; };
struct BinaryInstr { TempId result; BinaryOp op{}; TempId lhs; TempId rhs; };  // never && or ||
struct Convert { TempId result; TempId operand; };  // to the type of result
struct Len { TempId result; TempId base; };
struct CheckIndex { TempId index; TempId length; };
struct CheckRange { TempId lower; TempId upper; TempId length; };
struct Subview { TempId result; TempId base; TempId lower; TempId upper; };
enum class CalleeKind : std::uint8_t { function, method, builtin_function, builtin_member, open };
struct Callee {
    CalleeKind kind{};
    std::optional<names::SymbolId> symbol;  // function and method
    std::string_view owner;                 // built-in member: its type's name, as the table has it
    std::string_view name;                  // built-ins and open callees
};
enum class ArgumentMode : std::uint8_t { take, lent, open };
struct Argument { TempId value; ArgumentMode mode{}; };
struct CallInstr {
    std::optional<TempId> result;  // none for void
    Callee callee;
    std::vector<Argument> arguments;  // the receiver first
    bool receiver{};
};
enum class AggregateKind : std::uint8_t { structure, array, enum_case, open_case };
struct Part {
    TempId value;
    bool spread{};
    std::optional<names::SymbolId> field;
    std::string_view name;  // a field's name
};
struct Aggregate {
    TempId result;
    AggregateKind kind{};
    std::optional<names::SymbolId> symbol;  // the struct or the case
    std::string_view name;                  // an open case's name
    std::vector<Part> parts;
};
struct DefaultValue { TempId result; names::SymbolId field; };
enum class Wrap : std::uint8_t { none, ok, err };
struct Init { LocalId local; std::optional<TempId> value; Wrap wrap{}; };  // value: none for .ok of void
struct Store { Place place; TempId value; };
struct FailTest { TempId error; };
using Item = std::variant<LocalId, TempId>;
struct Begin { Item item; };
struct EndScope { Item item; };
using InstructionData =
    std::variant<Read, Const, Static, UnaryInstr, BinaryInstr, Convert, Len, CheckIndex, CheckRange,
                 Subview, CallInstr, Aggregate, DefaultValue, Init, Store, FailTest, Begin, EndScope>;
struct Instruction { InstructionData data; Span span; };

struct Jump { BlockId target; };
struct Branch { TempId condition; BlockId on_true; BlockId on_false; };
struct CaseTest {
    Place place;
    std::optional<names::SymbolId> symbol;  // a user case; none for a built-in case. The test is by name (spec), never open.
    std::string_view name;
    BlockId on_match;
    BlockId on_other;
};
struct ReturnTerminator {};
struct Unreachable {};
using Terminator =
    std::variant<std::monostate, Jump, Branch, CaseTest, ReturnTerminator, Unreachable>;  // monostate: none yet

struct Block {
    std::vector<Instruction> instructions;
    Terminator terminator;
    Span span;             // of the construct that made the block
    Span terminator_span;
    bool chain{};          // an exit-chain block, printed c<k>
};

enum class GraphKind : std::uint8_t { function, test, field_default };
using GraphSite = std::variant<FnId, DeclId, MemberId>;  // function or method; test; field
enum class DependencyKind : std::uint8_t { function, field_default, constant };
struct Dependency {
    DependencyKind kind{};
    names::SymbolId symbol;
    friend bool operator==(const Dependency&, const Dependency&) = default;
};
struct WorkCounts {
    std::uint64_t nodes{};  // expression, statement and pattern nodes lowered, each once
    std::uint32_t blocks{};
    std::uint32_t instructions{};  // terminators not counted
    std::uint32_t temporaries{};
    friend bool operator==(const WorkCounts&, const WorkCounts&) = default;
};
struct Graph {
    GraphKind kind{};
    names::ModuleId module;
    GraphSite site;
    std::optional<names::SymbolId> symbol;  // the function, method or field
    Span span;                              // the declaration's
    std::vector<LocalId> parameters;        // self first
    std::optional<LocalId> result;          // $ret (decision F2)
    std::vector<Local> locals;
    std::vector<Temp> temps;
    std::vector<Block> blocks;              // the entry is blocks[0]
    WorkCounts work;
    std::vector<Dependency> dependencies;   // first reference order, no repeats
};
// Module path order, then source order.
struct GraphSet { std::vector<Graph> graphs; };
```

- Produces (`flow.hpp`), in this task:

```cpp
enum class Edge : std::uint8_t { on_true, on_false };
enum class Relation : std::uint8_t { equal, not_equal, less, less_equal, greater, greater_equal };
struct Fact {
    TempId left;
    Relation relation{};
    TempId right;
    friend bool operator==(const Fact&, const Fact&) = default;
};
// What the edge of the branch that ends the block implies: the comparison that defines its
// condition in that block, on integers, negated on the false edge. None for anything else (F13).
[[nodiscard]] std::optional<Fact> fact_of(const Graph& graph, const TypeTable& types, BlockId block,
                                          Edge edge);
// The temporaries that the instruction consumes, as the table "Ownership of temporaries" says:
// init, store, every non-spread part, take arguments, the value of a $ret write or fail-test, and a
// move or transfer? of a bare temporary. A payload move and an open argument consume none here.
[[nodiscard]] std::vector<TempId> consumed(const Instruction& instruction);
// By block: whether it is reached from the entry. Iterative.
[[nodiscard]] std::vector<bool> reachable(const Graph& graph);
```

Integers are `i8` to `usize` and `untyped_integer`, by the type of the left operand's temporary. The negations: `==`/`!=`, `<`/`>=`, `<=`/`>`.

`flow_fixture.hpp` gets a hand-built graph helper: `struct Draft` with `add_temp(TypeRef, bool owned)`, `add_local(LocalKind, std::string_view)`, `add_block()`, `emit(BlockId, InstructionData)`, `end(BlockId, Terminator)`, every span `{file 0, 1, 2}`, returning a `Graph` by `take()`.

- [ ] **Step 1: Failing tests** in `FlowGraph`:
  - `FactsOfEachComparison`: for each of the six operators on `u8` operands `%1 op %2` before `branch`, the true edge gives `{%1, op, %2}` and the false edge the negation; operands keep their order.
  - `NoFactsForFloatsBoolsOrNonComparisons`: `f64` operands, a `bool` `eq`, an `add`, a `copy` condition: none on either edge.
  - `NoFactWhenTheComparisonIsInAnotherBlock` (F13).
  - `ConsumedFollowsTheTable`: one row per instruction kind: `init`, `store`, `aggregate` with a spread (the spread is not consumed), `call` with a take, a lent and an open argument (only the take), `init $ret = .err(%n)`, `fail-test`, `move %3` (consumes %3), `move %3.ok` (none), `copy`, `borrow read`, `len`, `check-index` (none).
  - `ReachableIgnoresBlocksWithNoPathFromTheEntry`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowGraph`. Expected: the build fails.
- [ ] **Step 3: Implement** in `facts.cpp`.
- [ ] **Step 4: Gate, then commit** `feat(flow): the graph model, guard facts and consumption`.

## Task 3: The printer

**Files:**
- Create: `compiler/analysis/flow/print.cpp`, `tests/unit/flow_print_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2.
- Produces (`flow.hpp`):

```cpp
struct PrintOptions {
    bool spans{true};  // " @line:column" after each local, instruction and terminator
    bool work{true};   // the work: and uses: lines
};
[[nodiscard]] std::string print(const Graph& graph, const SourceMap& map,
                                const names::Resolution& resolution, const TypeTable& types,
                                PrintOptions options = {});
// The graphs in order, separated by one blank line.
[[nodiscard]] std::string print(const GraphSet& graphs, const SourceMap& map,
                                const names::Resolution& resolution, const TypeTable& types,
                                PrintOptions options = {});
```

**The printed form** (the spec leaves spelling to this plan; golden tests assert it byte for byte). Lines end with LF. Indentation is two spaces for locals and instructions. `S` stands for ` @line:column`, present only with `spans`, with `path:` before the line where the span's file is not the graph's module file.

| What | Spelling |
|---|---|
| Graph line | `fn <module>.<name>S`, `fn <module>.<Type>.<method>S` (the struct, or the impl's target type), `test <string token>S`, `default <module>.<Struct>.<field>S` |
| Locals, in creation order | `  param [read \| edit \| take ]<name>: <type>S` (implicit read prints no mode; `self` is a param), `  local <name>: <type>S` |
| Local names | as written; join and counter locals `$1`, `$2` in creation order; `$ret`; the second local of a name in a graph `x#2`, the third `x#3` |
| Blocks | body blocks `b<k>` from 0, chain blocks `c<k>` from 1, each in creation order; all body blocks first, then all chain blocks. A block that `reachable` says is not reached: `b4: (unreached)` |
| Types | `TypeTable::spell`, except `?` for a type that has `handed_off` anywhere or is `error` |
| Places | the root (`name` or `%n`), then `.field`, `.field?` (open), `[%i]`, `.ok`/`.err`/`.some` (a built-in case), `.worse.0` (case `worse` of a user enum, payload position 0) |
| `Read` | `%n: T = copy P` (`move`, `transfer?`, `borrow read`, `borrow edit`, `view read`, `view edit`, `access?`) |
| `Const` | `%n: T = const <literal text>`, `const <module>.<NAME>`, `const <NAME>` (local const), `const true` |
| `Static` | `%n: T = static [<elements>]` |
| `UnaryInstr`, `BinaryInstr` | `neg`, `not`; `mul div rem add sub eq ne lt le gt ge`: `%n: T = add %1, %2` |
| `Convert`, `Len` | `%n: T = convert %1`, `%n: usize = len %1` |
| Checks, `Subview` | `check-index %2, %3`, `check-range %2, %3, %4`, `%n: T = subview %1[%2..%3]` |
| `CallInstr` | `[%n: T = ]call <callee>(<args>)`; callee `main.f`, `main.Counter.bump`, `print`, `Buffer.clear`, `expect.equal`, open `call? <name>`; a take argument prints `take %4`, others `%4` |
| `Aggregate` | `%n: T = aggregate main.Point { x: %1, y: %2 }`, `aggregate [%1, ..%2]`, `aggregate .some(%1)`, `aggregate main.E.worse(%1)`, `aggregate .none`, open `aggregate case? .name(%1)` |
| `DefaultValue` | `%n: T = default main.Point.x` |
| `Init`, `Store` | `init x = %3`, `init $ret = .ok(%3)`, `init $ret = .ok`, `init $ret = .err(%6)`, `store %1[%2] = %7` |
| Others | `fail-test %6`, `begin x`, `end-scope %4` |
| Terminators | `jump b3`, `branch %3 -> b1 [%1 == %2], b2 [%1 != %2]` (facts from `fact_of`, none: `branch %3 -> b1, b2`), `case %5 .ok -> b3, b4`, (with or without a symbol: a case test is by name), `return`, `unreachable`, and a block with no terminator yet `<none>` |
| Work, with `work` | `work: nodes <n>, blocks <n>, instructions <n>, temporaries <n>` then `uses: fn main.f, default main.Point.x, const main.LIMIT` or `uses: none` |

- [ ] **Step 1: Failing tests** in `FlowPrint`, on hand-built graphs (`Draft`) over a resolution from `names_fixture::check` so names spell:
  - `EverySpellingOfTheTable`: one graph that holds one instance of each row above; the expected text is written in full in the test.
  - `SpansAreLineAndColumn`: a graph over a real two-line module, with `spans` on: `%1: u8 = const 1 @2:13`.
  - `DuplicateNamesAndHiddenLocals`: two locals `x` and a join and a counter: `x`, `x#2`, `$1`, `$2`.
  - `UnreachedBlocksAreMarked`, `ChainBlocksComeLast`.
  - `OpenTypesPrintAQuestionMark`: a temp of `Buffer<handed_off>` prints `?`.
  - `TheSameGraphPrintsTheSameBytes`: print twice, equal.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowPrint`. Expected: the build fails.
- [ ] **Step 3: Implement** in `print.cpp`, with `std::format`. Names come from `names::symbol(resolution, id).name`, module paths from `resolution.modules[i].path`, lines from `SourceMap::locate`.
- [ ] **Step 4: Gate, then commit** `feat(flow): print graphs deterministically`.

## Task 4: The verifier

**Files:**
- Create: `compiler/analysis/flow/dominators.hpp`, `compiler/analysis/flow/dominators.cpp`, `compiler/analysis/flow/verify.cpp`, `tests/unit/flow_verify_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2 (`consumed`, `reachable`).
- Produces (`flow.hpp`):

```cpp
enum class VerifyMode : std::uint8_t { built, resolved };
// The rules of the spec's Verifier section, numbered as there.
enum class Rule : std::uint8_t { structure = 1, definitions, scopes, consumption, spans, resolved };
struct Problem {
    Rule rule{};
    std::optional<BlockId> block;  // none for a problem of the graph, such as no entry
    std::string message;
    friend bool operator==(const Problem&, const Problem&) = default;
};
// Every problem, in block order then instruction order. Linear in the graph up to a logarithm.
[[nodiscard]] std::vector<Problem> verify(const Graph& graph, const TypeTable& types,
                                          VerifyMode mode);
```

- Produces (`dominators.hpp`, `nex::analysis::flow::detail`):

```cpp
// The dominator tree of the blocks reached from the entry, by iterative Lengauer–Tarjan (the
// simple version, with path compression done in a loop), numbered by an iterative walk.
class Dominators {
public:
    explicit Dominators(const Graph& graph);
    [[nodiscard]] bool reached(BlockId block) const noexcept;
    // Whether a dominates b; both reached. O(1) by pre and post numbers.
    [[nodiscard]] bool dominates(BlockId a, BlockId b) const noexcept;
    [[nodiscard]] std::optional<BlockId> immediate(BlockId block) const noexcept;
    // The reached blocks in a preorder of the tree, and the children of each.
    [[nodiscard]] std::span<const BlockId> preorder() const noexcept;
    [[nodiscard]] std::span<const BlockId> children(BlockId block) const noexcept;
};
```

Algorithm notes that the signatures do not determine:
- Rule 2 and rule 4 use `dominates` plus the instruction index within one block. Edges from blocks that are not reached are ignored.
- Rule 3: open stacks are interned nodes of a trie, `(parent node, item) -> node` in a `std::map`, so two stacks compare in O(1). Propagate in reverse postorder; every predecessor must arrive with the same node. "Used only while open": record each use of a marked item with the node current at the use, then walk the trie once with an explicit stack keeping a count per item, and check the uses at each node. `return` must be reached with the root node. A `begin` of an item that is open already is a problem.
- Rule 4, payloads: walk the dominator tree in preorder with an explicit stack and keep, by place, the case tests that hold on the path: a block S holds `P is .c` when its only reached predecessor ends in `case P .c` with S as `on_match`, and, for `Option` and `Result`, `P is .ok` on the `on_other` edge of `case P .err` (and the reverse, and `.some` from `.none`). A `move` or `transfer?` of `P.c` needs `P is .c` there.
- Rule 6 (resolved only): no `transfer?`, `access?`, `call?`, `aggregate case?`, open field, and no temp or local type that prints `?`.

- [ ] **Step 1: Failing tests** in `FlowVerify`, each on a `Draft` graph that is valid but for one fault, asserting exactly `{Problem{rule, block, ...}}` by rule and block (messages are free text):
  - `AValidGraphHasNoProblem` (the spec's first example, hand-built).
  - Rule 1: `NoBlocks`, `ABlockWithoutTerminator`, `AJumpToAMissingBlock`.
  - Rule 2: `ATemporaryDefinedTwice`, `AUseNotDominatedByItsDefinition` (defined on one arm, used after the join), `AUseBeforeItsDefinitionInOneBlock`, `EndScopeIsNoUse`.
  - Rule 3: `StacksDifferAtAJoin`, `AnEndScopeOutOfOrder`, `AMarkedItemUsedAfterItsEnd`, `ReturnWithAnOpenItem`, `ABeginOfAnOpenItem`.
  - Rule 4: `AnOwnedTemporaryConsumedTwice` (two `init`s of one `%n`), `AUseAfterTheConsumptionThatDoesNotDominateIt`, `APayloadMovedWithoutItsTest`, `APayloadMovedOnTheWrongEdge`, `TheOtherCaseOfResultGuardsTheFailureEdge` (valid: `.ok` moved on the `on_other` edge of `case P .err`).
  - Rule 5: `AnEmptySpan` (one each on a local, a temp, an instruction, a terminator, a block).
  - Rule 6: `OpenMarksPassBuiltAndFailResolved` (a `transfer?`, an `access?`, a `call?`, an `aggregate case?`, an open field, a `?` type: no problem in `built`, six in `resolved`).
  - `UnreachedBlocksAreIgnoredForRulesTwoToFour`: an unreached block with a use of an undefined temp and an edge to a join with another stack: no problem.
  - `LongChainsAreLinear` (in this file, quick): a graph of 100,000 blocks in a chain and 100,000 nested begins verifies with no problem.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowVerify`. Expected: the build fails.
- [ ] **Step 3: Implement** `Dominators` and `verify`.
- [ ] **Step 4: Gate, then commit** `feat(flow): verify graphs before analysis reads them`.

## Task 5: Modes and the graph builder

**Files:**
- Create: `compiler/analysis/flow/modes.hpp`, `modes.cpp`, `builder.hpp`, `builder.cpp`, `tests/unit/flow_builder_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`

**Interfaces:**
- Produces (`modes.hpp`, `nex::analysis::flow::detail`):

```cpp
enum class Copyness : std::uint8_t { yes, no, open };
// Where a value is taken (spec, Values; reference, implicit transfer sites).
enum class Site : std::uint8_t { transfer, read, edit, view_read, view_edit, open };
// transfer: copy / move / transfer? by Copyness. read: copy for yes without a view, else borrow
// read. edit: borrow edit. view_read, view_edit: view read, view edit. open: access?.
[[nodiscard]] constexpr Access access_at(Site site, Copyness copy, bool holds_view) noexcept;

enum class ParamMode : std::uint8_t { read, edit, take };
struct CallModes {
    std::optional<ParamMode> receiver;  // none: a static call or a function
    std::vector<ParamMode> params;
};

// Memoized and iterative. It refers to all four, which must outlive it.
class Modes {
public:
    Modes(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
          const Analysis& analysis);
    [[nodiscard]] Copyness copyness(TypeRef type);
    [[nodiscard]] bool holds_view(TypeRef type);
    // Of a function or a method from its declaration (Symbol::site: FnId, or MemberId of a
    // MethodDecl); print and assert: read (F8); a built-in member: nullopt until Task 13.
    [[nodiscard]] std::optional<CallModes> call_modes(const Target& target) const;
};
```

`copyness` (F11): scalars, `bool`, `void`, `str`, `View`, `AllocError`, `IoError` and the untyped kinds are `yes`; `ViewMut`, arrays, `Buffer`, `String`, `File` and structs `no`; an enum `yes` when no case has a payload, else `no`; `Option` and `Result` `no` if a part is `no`, else `open` if a part is `open`, else `yes`; a generic parameter `yes` when one of its constraints resolves to the built-in `Copy` constraint (the parameter's `Symbol::site` and `index` give the `GenericParam` in the tree; `names::use_at` at the last segment of each constraint path gives the symbol), else `open`; `handed_off` and `error` `open`.

- Produces (`builder.hpp`, `nex::analysis::flow::detail`):

```cpp
// Appends to one graph. Owns the scope stack, statement regions, hoisting and exit chains.
class GraphBuilder {
public:
    GraphBuilder(Graph& graph);
    [[nodiscard]] BlockId new_block(Span span);
    void switch_to(BlockId block);                       // continue appending there
    [[nodiscard]] std::optional<BlockId> current() const noexcept;  // none after a terminator
    [[nodiscard]] TempId temp(TypeRef type, Span span, TempKind kind, bool owned);
    [[nodiscard]] LocalId local(Local local);
    void emit(InstructionData data, Span span);
    void terminate(Terminator terminator, Span span);    // current() becomes none
    // Markers (F3): begin pushes the item, end pops it and must be the top.
    void begin(Item item, Span span);
    void end(Item item, Span span);
    // An owned temporary: begun now, or in the hoist block when a region is open (F5).
    void begin_owned(TempId temp, Span span);
    // A join local: the same rule as begin_owned.
    void begin_join(LocalId local, Span span);
    // Statements (F4): items with statement lifetime end at end_statement, in reverse order.
    void begin_statement();
    void end_statement(Span span);
    // A rejoining fork of the current statement branches from the current block (F5).
    void open_region();
    void close_region();
    // An exit from the current block: jump to chain(top), patched if a region is open (F6).
    void exit(Span span);
};
```

Algorithm notes:
- The scope stack is a persistent trie: node = `(item, parent)`, each with an optional chain block. `exit` jumps to `chain(top)`; a missing chain is made from the nearest ancestor that has one, downward, in a loop. `chain(root)` holds `return`.
- Hoisting: while a region is open, `begin_owned` and `begin_join` append the `begin` to the hoist block's instruction list (its terminator is separate) and record the item in the region's hoisted list. The builder's live stack is a list of segments: the persistent node at the outermost region's opening, then for each open region its hoisted items and the items begun after it. An `exit` taken while a region is open records `(block, the segment list)` and leaves the jump empty; when the outermost region closes, each recorded exit gets the node made by pushing, in order, every region's final hoisted items and the items it recorded, and jumps to that node's chain. Each exit records only the items since the outermost region opened, so the cost is bounded by the statement, never by the bindings outside it.

- [ ] **Step 1: Failing tests** in `FlowBuilder`:
  - `AccessAtEverySite`: the full table of `access_at` (6 sites × 3 copyness × 2 view flags).
  - `Copyness`: `u8` yes; `str` yes; `Buffer<u8>` no; `Option<u8>` yes; `Option<Buffer<u8>>` no; `Result<File, IoError>` no; `Result<u8, IoError>` yes; payload-free enum yes; enum with a payload no; struct no; `T: Copy` yes; `T: Ordered + Copy` yes; `T` open; `Option<T>` open; `handed_off` open. Types come from a type-checked program (`analysis_fixture::type_check`) whose bindings have those types.
  - `HoldsView`: `View<u8>`, `str`, `Option<View<u8>>`, `ViewMut<u8>` yes; `u8`, `Buffer<u8>` no.
  - `CallModesOfFunctionsAndMethods`: `fn f(a: u8, read b: u8, edit c: u8, take d: u8)` gives read, read, edit, take; `edit fn bump()` gives receiver edit; a static method none; `print` read.
  - `ChainsAreSharedAndMadeOnce`: two exits at the same stack and one at a shorter stack give three chain blocks in all, `return` once.
  - `AnExitInARegionIsPatchedWithLaterHoistedItems`: open a region, exit, then `begin_owned` a temp, close: the exit's chain ends that temp; `verify` finds no problem.
  - `StatementItemsEndInReverseOrder`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowBuilder`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(flow): access modes and the graph builder`.

## Task 6: Lowering of straight-line bodies

**Files:**
- Create: `compiler/analysis/flow/lowering.hpp`, `lower.cpp`, `lower_values.cpp`, `tests/unit/flow_lower_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `tests/unit/flow_fixture.hpp`

**Interfaces:**
- Consumes: Tasks 2 to 5.
- Produces (`flow.hpp`):

```cpp
// The graphs of every function and method with a body, test block and field default, in module
// path order, then source order. The analysis must be one of this package with no error
// diagnostic. Generic bodies once, not per instance.
[[nodiscard]] GraphSet build_graphs(const SourceMap& map, const names::Package& package,
                                    const names::Resolution& resolution, const Analysis& analysis);
```

- Produces (`lowering.hpp`, `nex::analysis::flow::detail`): the engine. One stack, no recursion:

```cpp
// What an expression leaves for its parent: nothing (void, or it diverged), a temporary or a place
// that is not read yet.
using Value = std::variant<std::monostate, TempId, Place>;
struct ExprFrame { ExprId expr; std::optional<Site> site; std::uint32_t step{}; };  // nullopt: a place
struct CondFrame { ExprId expr; BlockId on_true; BlockId on_false; std::uint32_t step{}; };
struct StmtFrame { StmtId stmt; std::uint32_t step{}; };
struct BlockFrame { StmtId block; std::uint32_t next{}; };
struct PatternFrame { PatternId pattern; Place place; BlockId on_other; std::uint32_t step{}; };
using Frame = std::variant<ExprFrame, CondFrame, StmtFrame, BlockFrame, PatternFrame>;

class Lowerer {
public:
    Lowerer(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
            const Analysis& analysis);
    [[nodiscard]] Graph function(names::ModuleId module, FnId fn, std::optional<Receiver> receiver);
    [[nodiscard]] Graph test(names::ModuleId module, DeclId test);
    [[nodiscard]] Graph field_default(names::ModuleId module, MemberId field);
private:
    void run();  // pops frames until the stack is empty; a frame re-pushes itself at its next step
    std::vector<Frame> work_;
    std::vector<Value> values_;
    // ...
};
```

A frame that has children pushes itself at its next step and then its children, last child first, as `analysis::detail::Walker` does. Each lowered `ExprId`, `StmtId` and `PatternId` adds one to `work.nodes`.

**Where lowering finds what it needs** (all of it exists; F1 adds the last two rows):

| Need | Source |
|---|---|
| The type of a value | `ModuleTypes::expressions[expr].type`; a view formed there: `.converted` (then the site is `view_read` or `view_edit` by its kind) |
| A name's binding | `ModuleTypes::paths[expr][head].target` with kind `binding`: its symbol; `Symbol::site` is the `StmtId` of a `let`/`var`/`const`/`for`, the `PatternId`, the `ExprId` of a `catch`, or the `FnId` for a parameter; `self_value` is the receiver |
| Fields of a path | the segments after the head: target `field`, `builtin_member` `len` (the `len` instruction), or no target (an open field) |
| Constants and cases in paths | target `constant`, `enum_case` |
| A local's type | `ModuleTypes::bindings[site]`; a parameter `bindings[ParameterSite{fn, index}]` |
| A call | `ModuleTypes::targets[call]` (none: `call?`); kinds `function`, `method`, `builtin_function`, `builtin_member`, `conversion` (the `convert` instruction), `enum_case` (an aggregate) |
| A receiver | the `base` of a `Member` callee, or the path segments before the last of a `PathExpr` callee (a place from `paths`); none for a static method and for `expect` (F9) |
| Parameter modes | `Modes::call_modes` |
| A struct literal's struct | its type (`expressions[expr].type`, a `structure` with its symbol); fields by `Queries::member_of`; omitted defaults from the struct's `members` in declaration order, field symbols by `Queries::declared(module, field, MemberId)` |
| A pattern's case | `ModuleTypes::patterns[pattern]` |
| Unreached arms | `Analysis::unreached_arms` |
| `self` and field types, `$ret` | `Analysis::declared`, `Analysis::returned` |
| Signatures | `Queries::function(module, fn)`: parameter symbols and `self_value` |

In this task: parameters and `self` (take ones begun at entry in parameter order), `$ret`, block statements and their scopes, `let`, `var`, `const` (F12), `_ =`, expression statements, `return` with and without a value, expression bodies, `comptime assert` (F12), literals, names, paths with fields (an open field `.v?`), `self` and bare fields of `self`, parentheses (a bare binding inside is a transfer site) *Superseded 20 December 2026 by the owner's ruling that parentheses are transparent ([ADR 0015](../decisions/0015-control-flow-form.md)).*, unary and non-short-circuit binary operators, conversions, `.len`, calls of functions and methods with their receivers and modes, `call?` with `access?` operands, built-in calls per F8 to F10, the normal end and exit chains (F6), work counts and dependencies.

`flow_fixture.hpp` gains:

```cpp
// The graphs of the modules, which must type check with no diagnostic; every graph verifies in
// built mode (ADD_FAILURE with the problems otherwise).
struct Lowered { analysis_fixture::Typed typed; nex::analysis::flow::GraphSet graphs; };
[[nodiscard]] Lowered lowered(std::vector<names_fixture::Module> modules);
// The printed graph of that name in module "main" ("add", "Counter.bump", "\"name\"" for a test),
// with spans and work off unless asked.
[[nodiscard]] std::string printed(const Lowered& lowered, std::string_view name,
                                  nex::analysis::flow::PrintOptions options = {.spans = false, .work = false});
// The events of the path that the outcomes choose: true takes on_true or on_match. One string per
// event: "call main.f", "write x" (init or store, the place as printed), "consume %4" (each
// consumed temporary, after the event of its instruction), "end x", "fail-test". It stops at
// return or unreachable and fails the test when it runs out of outcomes at a branch.
[[nodiscard]] std::vector<std::string> trace(const Lowered& lowered, std::string_view name,
                                             std::vector<bool> outcomes);
```

- [ ] **Step 1: Failing tests** in `FlowLower`, each golden written in full before the code:
  - `StraightLineCodeIsLeftToRight`, for `fn add(a: u8, take b: Buffer<u8>) -> u8 { let c = a + 1 \n consume(b) \n return c }` and `fn consume(take b: Buffer<u8>) { }`:

```text
fn main.add
  param a: u8
  param take b: Buffer<u8>
  local $ret: u8
  local c: u8
b0:
  begin b
  begin c
  %1: u8 = copy a
  %2: u8 = const 1
  %3: u8 = add %1, %2
  init c = %3
  begin %4
  %4: Buffer<u8> = move b
  call main.consume(take %4)
  end-scope %4
  %5: u8 = copy c
  init $ret = %5
  jump c3
c1:
  return
c2:
  end-scope b
  jump c1
c3:
  end-scope c
  jump c2
```

  - `ReadArgumentsBorrowAndCopyArgumentsCopy`: `peek(b)` for `fn peek(b: Buffer<u8>)` gives `borrow read b`; `peek(make())` gives the call's temp begun, `borrow read %1`, and `end-scope %1` at the statement end; `count(n)` for `u8` gives `copy n`; `(b)` passed to a read parameter gives `move b` (a bare binding in parentheses). *Superseded 20 December 2026 by the owner's ruling that parentheses are transparent ([ADR 0015](../decisions/0015-control-flow-form.md)).*
  - `EditArgumentsAndReceivers`: `fill(b)` with `edit b` gives `borrow edit b`; `c.bump()` with `edit fn bump()` gives `borrow edit c` as the first argument.
  - `ExpressionBodiesWriteTheResult`: `fn pass(take b: Buffer<u8>) -> Buffer<u8> => b` gives `move b`, `init $ret = %1`.
  - `ShadowedNamesAreDistinctLocals` (Review Focus 2) and `MethodsReadFieldsThroughSelf` (Review Focus 3): `struct Counter { n: u8, fn get() -> u8 => n }` gives `copy self.n`; a field of a `Box<T>` value in a generic method is `.v?` with type `?`.
  - `OpenCallsAreMarked`: a generic member call that the tables leave without a target: `call? name(%1)` and `access?` operands.
  - `WorkAndUses`: the `add` graph above with `work` on: `work: nodes <n>, blocks 4, instructions 14, temporaries 5` and `uses: fn main.consume`, where `<n>` is counted by hand from the tree in the test's comment.
  - `TraceOfStraightLineCode`: `trace(add, {})` is `write c`, `consume %3`, `call main.consume`, `consume %4`, `end %4`, `write $ret`, `consume %5`, `end c`, `end b`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowLower`. Expected: the build fails.
- [ ] **Step 3: Implement** `build_graphs`, `Lowerer` and the constructs listed. A construct of a later task leaves a `monostate` value and emits nothing, so no test of this task meets one.
- [ ] **Step 4: Gate, then commit** `feat(flow): lower straight-line bodies`.

## Task 7: Conditions, `if`, loops and code that cannot run

**Files:**
- Create: `compiler/analysis/flow/lower_control.cpp`, `tests/unit/flow_control_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `compiler/analysis/flow/lower.cpp`, `lowering.hpp`

**Interfaces:**
- Consumes: Task 6. Produces no new public name.

Pinned rules: `if` creates its then block, its else block (when written) and its join block, in that order, at the branch; with no `else`, the false edge goes to the join. A value-context condition creates the true block, the false block and the join block first, then lowers the condition into them; the true and false blocks write `const true` / `const false` into a join local (begun before the branches, F5) and the join reads it at the site. `!` swaps the targets. `for i in a..b`: `a`, then `b`, once each; a hidden counter local `$k` (no markers) initialized from `a`; a head block that reads the counter and branches `lt` on it and `b`; the body block begins `i` from the counter, runs the body, ends `i`, adds `const 1` to the counter with `store`, and jumps to the head; the false edge leaves. `for _ in` has no binding. A statement after a terminator goes into a new block with no incoming edge.

- [ ] **Step 1: Failing tests** in `FlowControl`, goldens written in full:
  - `ShortCircuitInAValueWritesAJoinLocal`: `fn both(a: bool, b: bool) -> bool { let c = a && b \n return c }`:

```text
fn main.both
  param a: bool
  param b: bool
  local $ret: bool
  local c: bool
  local $1: bool
b0:
  begin c
  begin $1
  %1: bool = copy a
  branch %1 -> b4, b2
b1:
  %3: bool = const true
  init $1 = %3
  jump b3
b2:
  %4: bool = const false
  init $1 = %4
  jump b3
b3:
  %5: bool = copy $1
  init c = %5
  end-scope $1
  %6: bool = copy c
  init $ret = %6
  jump c2
b4:
  %2: bool = copy b
  branch %2 -> b1, b2
c1:
  return
c2:
  end-scope c
  jump c1
```

  - `ConditionsKeepTheirFacts`: `if x < y && !(y == 0) { ... }` over `u32`: the first branch prints `[%1 < %2]` / `[%1 >= %2]`, the second the equality with its targets swapped.
  - `TheLoopCounterHasItsFactOnTheBodyEdge`: `for i in 0..n { total = total + i }`: the head is `%a: bool = lt %c, %b` and `branch %a -> b2 [%c < %b], b3 [%c >= %b]`; the body begins and ends `i` and stores the counter.
  - `ALoopBoundIsEvaluatedOnce`: `for i in 0..size(p) { }`: `trace` with outcomes `{true, true, false}` holds `call main.size` once.
  - `CodeAfterReturnIsUnreached`: `return 1 \n let x = 2`: a block printed `(unreached)` holding `begin x`, and `verify` finds no problem.
  - Traces: `TracesOfBranches` (both outcomes of an `if` with an `else`: the calls of each side only), `TracesOfShortCircuit` (`f() && g()` with `{false}` holds no `call main.g`).
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowControl`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(flow): lower conditions, if and for`.

## Task 8: Aggregates, defaults and views

**Files:**
- Create: `compiler/analysis/flow/lower_aggregates.cpp`, `tests/unit/flow_aggregate_test.cpp`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `lower.cpp`, `lowering.hpp`

**Interfaces:**
- Consumes: Task 6. Produces no new public name.

Rules: a struct literal evaluates its written fields in written order, each at a transfer site, then each omitted default in declaration order as `default S.field` (its own graph, never inlined); the parts are named by field. An array literal: elements and spreads left to right (a spread is read at a read site and not consumed). An array literal of literals whose value is converted to a view is `static [n]`, with no owner. A case with a payload (`.some(x)`, `E.worse(x)`, `.ok(x)`) is an aggregate of its payloads at transfer sites; a case with none is `aggregate .none`; a case the tables leave open is `aggregate case? .name(...)`. A field default's graph is `default <module>.<Struct>.<field>` with `$ret` of the field's declared type, one statement.

- [ ] **Step 1: Failing tests** in `FlowAggregate`:
  - `OmittedDefaultsComeAfterWrittenFields`, for `struct Holder { n: u8, bytes: [u8; 2] = [1, 2], m: u8 = 3 }` and `let h = Holder { m: 4, n: 1 }`: the order is `const 4`, `const 1`, `default main.Holder.bytes` (owned, begun), then `aggregate main.Holder { m: %1, n: %2, bytes: %3 }`, `init h = %4`, then `end-scope %4`, `end-scope %3`.
  - `TheDefaultHasItsOwnGraph`:

```text
default main.Holder.bytes
  local $ret: [u8; 2]
b0:
  %1: u8 = const 1
  %2: u8 = const 2
  begin %3
  %3: [u8; 2] = aggregate [%1, %2]
  init $ret = %3
  end-scope %3
  jump c1
c1:
  return
```

  - `OwnershipMovesFromADefaultIntoItsStruct` (spec, Testing): `let h = Holder { n: 1 }` makes `%1` (`const 1`), `%2` (`default main.Holder.bytes`), `%3` (`default main.Holder.m`) and `%4` (the aggregate); its trace has `consume %2` at the aggregate and `consume %4` at `write h`, and `end %4`, `end %2` after them, in that order.
  - `ADefaultThatBuildsItsOwnStructDoesNotLoop`: `struct Node { next: Option<u8> = .none }` and a default that constructs another struct whose default constructs the first: two graphs, each with one `default`.
  - `SpreadsAreNotConsumed`: `[..a, 1]` over a `[u8; 2]` binding `a`.
  - `StaticViews`: `peek_view([1, 2, 3])` for `fn peek_view(v: View<u8>)` gives `static [3]`; `peek_view(arr)` for an array binding gives `view read arr`.
  - `CasesWithAndWithoutPayloads`.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowAggregate`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(flow): lower aggregates, field defaults and views`.

## Task 9: Indexing, ranges and assignment; four corpus cases

**Files:**
- Create: `compiler/analysis/flow/lower_index.cpp`, `tests/unit/flow_index_test.cpp`, `tests/conformance/fail/indexed_write_edit_in_value.nex`, `tests/conformance/fail/indexed_write_edit_in_index.nex`, `tests/conformance/fail/indexed_write_move_in_value.nex`, `tests/conformance/pass/indexed_write_reads_root.nex`
- Modify: `compiler/analysis/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `lower.cpp`, `lowering.hpp`, `tests/conformance/coverage.txt`, `tests/e2e/CMakeLists.txt:140-141` (115 cases, 130 files), `tests/unit/corpus_parse_test.cpp:12,345-346`, `tests/e2e/run_corpus_case.cmake:38` (comment)

**Interfaces:**
- Consumes: Task 6. Produces no new public name.

Rules (spec, Indexed access): base, index, bounds check, right side, write. The base is taken first, at an edit site for a write and a read site otherwise, and that loan covers the pending access; the index; `len` of the base temporary; `check-index`; for a compound assignment `copy` (or the read-site access) of the element; the right side; the operator; `store base[index] = value`. A read `a[i]` is the same up to the element read. Ranges: lower then upper, each once; a missing lower is `const 0`, a missing upper is the `len`; a from-end bound is `sub` from the `len`; `check-range lower, upper, len`; `subview`. A place with no index takes no loan: right side, then `store`; a compound one reads the old value first.

- [ ] **Step 1: Failing tests** in `FlowIndex`:
  - `ACompoundIndexedWrite` (the spec's second example) for `fn first(p: Buffer<u8>) -> u8` and `fn bump(edit p: Buffer<u8>) { p[0] += first(p) }`, the graph of `bump` from `b0:` on:

```text
b0:
  %1: Buffer<u8> = borrow edit p
  %2: usize = const 0
  %3: usize = len %1
  check-index %2, %3
  %4: u8 = copy %1[%2]
  %5: Buffer<u8> = borrow read p
  %6: u8 = call main.first(%5)
  %7: u8 = add %4, %6
  store %1[%2] = %7
  jump c1
```

  - `TheBaseLoanPrecedesTheConflictingBorrow` (the owner's cases): in `p[0] = clear_and_byte(p)` and `p[empty_index(p)] = 1`, the `borrow edit p` of the base comes before the argument's `borrow edit p` in the instruction order.
  - `EachIndexIsEvaluatedOnce`: traces of `p[idx(p)] = 1`, `p[idx(p)] += 1` and `v[lo(v)..hi(v)]` hold each call once.
  - `RangeForms`: `v[..]`, `v[1..]`, `v[..^1]` (`sub` of the `len`), `v[^2..^1]`.
  - `PlainAssignmentTakesNoLoan`: `x.f = g()` is the call, then `store x.f = %1`; `x += 1` reads `x` first.
  - Corpus: write the four cases first, each with `//! expect:`, `//! covers:` and a `// Reference: Evaluation order (...)` line, each covered id added to `coverage.txt`:

| File | Body | Expect | Covers |
|---|---|---|---|
| `fail/indexed_write_edit_in_value.nex` | `fn clear_and_byte(edit packet: Buffer<u8>) -> u8 { packet.clear() return 0 }` and `fn store_first(edit p: Buffer<u8>) { p[0] = clear_and_byte(p) }` | NX0204 at the line of the assignment | `rule.indexed-write-edit-in-value` |
| `fail/indexed_write_edit_in_index.nex` | `fn empty_index(edit packet: Buffer<u8>) -> usize`, `p[empty_index(p)] = 1` | NX0204 there | `rule.indexed-write-edit-in-index` |
| `fail/indexed_write_move_in_value.nex` | `fn consume_byte(take packet: Buffer<u8>) -> u8`, `fn f(take p: Buffer<u8>) { p[0] = consume_byte(p) }` | NX0203 there | `rule.indexed-write-move-in-value` |
| `pass/indexed_write_reads_root.nex` | `fn f(edit p: Buffer<usize>) { p[0] = p[1] \n p[0] = p.len }` | `ok` | `rule.indexed-write-reads-root` |

- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R "FlowIndex|corpus_lint|corpus_parse|nex_corpus"`. Expected: the build fails, and the count gates fail until the counts change.
- [ ] **Step 3: Implement**, and change the counts to 115 cases in 130 files.
- [ ] **Step 4: Gate, then commit** `feat(flow): lower indexed access and assignment` and, separately, `test(corpus): four indexed-write cases for slice 8`.

## Task 10: `match`, `?`, `catch`, `throw` and tests

**Files:**
- Create: `tests/unit/flow_handling_test.cpp`
- Modify: `lower_control.cpp`, `lower.cpp`, `lowering.hpp`, `tests/unit/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 6 to 9. Produces no new public name.

Rules: the scrutinee is taken at a read site (a non-`Copy` binding is `borrow read`, a call is its temporary). Arms are tested in source order with `case` on the place, nested payload patterns one level after another through `PatternFrame`; a failed test goes to the next reached arm, and after the last is a block ending in `unreachable`. A binding pattern is begun and initialized from the payload place at a transfer site, and ends at the arm's end. An unreached arm (`Analysis::unreached_arms`) gets no test: its body is lowered into a block with no incoming edge. A `match` used as a value writes a join local in each arm that continues. `?` and `catch`: a bare binding operand is taken at a transfer site first; `case %r .ok`; on the match edge the payload is taken at a transfer site (`move %r.ok` or `copy`), none for `void`; `?`'s other edge reads `.err` and writes `init $ret = .err(%e)` then exits, or in a test runs `fail-test %e` then exits; `catch` binds its capture (marked), evaluates the handler and joins unless it diverged. `return v` in a function that throws writes `.ok(v)`, `throw e` writes `.err(e)`; a written `Result` result is stored as it is.

- [ ] **Step 1: Failing tests** in `FlowHandling`:
  - `QuestionMarkAndEarlyReturn`, for `enum E { bad }`, `fn check(n: usize) -> usize throws(E) { return n }` and `fn run(n: usize) throws(E) { if n == 0 { return } \n let m = check(n)? }`:

```text
fn main.run
  param n: usize
  local $ret: Result<void, E>
  local m: usize
b0:
  %1: usize = copy n
  %2: usize = const 0
  %3: bool = eq %1, %2
  branch %3 -> b1 [%1 == %2], b2 [%1 != %2]
b1:
  init $ret = .ok
  jump c1
b2:
  begin m
  %4: usize = copy n
  %5: Result<usize, E> = call main.check(%4)
  case %5 .ok -> b3, b4
b3:
  %6: usize = copy %5.ok
  init m = %6
  init $ret = .ok
  jump c2
b4:
  %7: E = copy %5.err
  init $ret = .err(%7)
  jump c2
c1:
  return
c2:
  end-scope m
  jump c1
```

  - `OwnershipLeavesAResultPayloadForABinding` (spec, Testing, first half, with a user function): `fn open() -> Holder throws(E)`, `let h = open()?`, `keep(h)` with `take`: the trace on success is `call main.open`, `write h`, `consume %3` (from `move %2.ok`), `end %3`, `end %2`, `call main.keep`, `consume %4`, ...; on failure it ends `%2` and `h` through the chains and nothing more.
  - `MatchArmsInOrder`: three arms over a user enum with a nested `.some(.worse(x))` pattern: the tests are one level after another and the last failure is `unreachable`.
  - `AnUnreachedArmHasNoIncomingEdge` and `AnUnreachedArmWithAnExitVerifies` (Review Focus 4).
  - `CatchJoinsUnlessTheHandlerLeaves`: `f() catch |e| g(e)` joins into `$1`; a handler block that `return`s does not.
  - `AnExitInAnArmSeesTemporariesOfLaterArms` (Review Focus 1): `let x = match k { .a => f()?, .b => make() }` with an owned `make()` result: `verify` finds no problem, and the chain of the `?` exit ends the hoisted temporary.
  - `ATemporaryInOneArmOfAMatchStatementVerifies` (F5): a `match` statement with expression arms `.a => consume(make()), .b => {}` for a `take` `consume`, and the same shape for a `catch` used as a statement: the temporary's `begin` is before the first test, its `end-scope` after the join, and `verify` finds no problem.
  - `ThrowAndReturnAreNormalized`; `AWrittenResultIsStoredAsItIs`.
  - `TestsRecordFailures`: a `test` block with `check(1)?`: no `$ret`; the error edge is `fail-test %e` then the chain.
  - `AQuestionMarkInALoopLeavesThroughItsItems` (Review Focus 5): `for i in 0..n { let b = check(i)? }`: the error edge jumps to the chain that ends `b` and `i`; the trace with outcomes `{true, false}` ends `b`, then `i`, then the parameters' items, and holds no counter `store`.
  - `AFailingQuestionMarkSkipsTheRest`: `p[0] = byte()?` with `edit p`: the trace of the failure edge holds the base loan, the index, the check and `call main.byte`, and no `store`.
  - Traces: `TracesOfAFailingQuestionMark` and `TracesOfAMatch`, each outcome.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R FlowHandling`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, then commit** `feat(flow): lower match, ?, catch, throw and tests`.

## Task 11: The driver, the corpus and scale

**Files:**
- Create: `tests/unit/flow_closure_test.cpp`, `tests/unit/flow_scaling_test.cpp`, `tests/e2e/fixtures/emit/cfg_sample.nex`, `tests/e2e/fixtures/emit/cfg_sample.cfg.txt`
- Modify: `tools/nex/check.cpp`, `tools/nex/check.hpp`, `tools/nex/main.cpp` (use `kInternalStatus` from `check.hpp`), `compiler/analysis/flow/flow.hpp` and `print.cpp` (`emit_cfg`), `tests/unit/check_command_test.cpp`, `tests/unit/CMakeLists.txt`, `tests/e2e/CMakeLists.txt`

**Interfaces:**
- Consumes: everything before.
- Produces:

```cpp
// flow.hpp: verifies every graph in built mode and prints them, or names the first problem, as
// "<graph line>: rule <n> in b<k>: <message>".
[[nodiscard]] std::expected<std::string, std::string>
emit_cfg(const GraphSet& graphs, const SourceMap& map, const names::Resolution& resolution,
         const TypeTable& types);
// check.hpp: the status of an internal failure, EX_SOFTWARE of sysexits.h. main.cpp uses it.
inline constexpr int kInternalStatus = 70;
```

`--emit=cfg` joins `interface` and `deps`: the usage line becomes `--emit=interface|deps|cfg`; it prints only when there is no error and excludes `--json`, as they do. A problem in a built graph gives status 70, nothing on standard output, and `nex: internal error: <message>` on standard error.

- [ ] **Step 1: Failing tests:**
  - `CheckCommand.EmitsTheGraphs`: `--emit=cfg` on a small file prints the text of `print` with spans and work; with a type error it prints the diagnostics instead; with `--json` it is a usage error.
  - `FlowClosure.EmitNamesTheFirstProblem`: a hand-built `GraphSet` with a graph that consumes a temporary twice: `emit_cfg` gives `std::unexpected` with `rule 4` in it.
  - `FlowClosure.EveryAcceptedBodyLowersAndVerifies`: every case of the corpus that `nex check` accepts, read as the driver reads it (as `analysis_closure_test` does), and every program of the unit tests' accepted-program list: `build_graphs`, then `verify(built)` has no problem for any graph, and the count of graphs equals the count of bodies with a body (functions, methods, tests, field defaults).
  - `FlowClosure.PrintingTwiceGivesTheSameBytes` and `FlowClosure.ModuleOrderDoesNotChangeTheGraphs` (the modules given in reverse order print the same bytes).
  - `FlowClosure.WorkAndDependenciesMatchAFixture`: a two-module program whose `work:` and `uses:` lines are written in the test, counted by hand.
  - `FlowScaling` (slow, `TIMEOUT 120`, registered like `analysis_scaling_test`): 10,000 bindings each made with `?` in one function (the chain blocks are at most the bindings plus one); an `else if` chain of 100,000; a 100,000-term `&&` condition; blocks nested to the parser's `kMaxDepth`; each lowers, verifies and prints.
  - e2e `nex_emit_cfg_sample`: `run_nex_emit.cmake` on `cfg_sample.nex` (one function with an `if`, a call and a `?`, no built-in method) against a golden written by hand.
- [ ] **Step 2: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R "CheckCommand|FlowClosure|FlowScaling|nex_emit"`. Expected: the build fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Gate, plus `ctest --preset clang-cl-debug -j 3 -L slow -R FlowScaling`, then commit** `feat(nex): nex check --emit=cfg`.

## Task 12: Documentation

**Files:**
- Create: `docs/decisions/0015-control-flow-form.md` (status proposed)
- Modify: `docs/language/reference.md` (a Draft subsection "Evaluation order" under expressions, linked from the basic-concepts index), `docs/architecture.md`, `docs/roadmap.md`, `docs/backlog.md` (slice tracker, SEM3, INC1: the graph work counts), `.claude/CLAUDE.md` (the command line with `--emit=interface|deps|cfg`, the corpus counts 115 and 130), `tests/conformance/README.md`, `docs/contracts/conformance-corpus.md`, `docs/language/README.md` (the counts)

- [ ] **Step 1:** ADR 0015: the context, option 1 of the spec, decisions F1 to F13, the printed form as "text for people, not a stable format", and the open points of this plan's report.
- [ ] **Step 2:** The reference subsection states, as Draft, what the lowering implements: left to right, the receiver first, a `take` argument moves when evaluated, written fields then omitted defaults, indexed access (base, index, check, right side, write) with the base loan held, ranges once each, plain assignment right side first. Each corpus case of Task 9 cites it.
- [ ] **Step 3:** Check every link: `corpus_lint` and the dangling-link test pass (`ctest --preset clang-cl-debug -j 3 -R "corpus_lint|dangling"`). `.claude/CLAUDE.md` stays under 200 lines.
- [ ] **Step 4: Commit** `docs: slice 7 control-flow form`.

## Task 13: Built-in method modes

**Files:**
- Modify: `compiler/analysis/flow/modes.cpp` (`call_modes` for `builtin_member`), `tests/unit/flow_builder_test.cpp`, `tests/unit/flow_handling_test.cpp`
- Cherry-picked: slice 6's first commit, which adds the receiver and parameter modes to `compiler/names/builtins.{hpp,cpp}`

**Interfaces:**
- Consumes: the fields that slice 6's commit adds to `names::BuiltinMember`; read their names from the commit, do not invent them.
- Produces: `Modes::call_modes` gives a built-in member's modes from `names::find_builtin_member(owner, name)`; the owner is the receiver type's built-in name (`kBuiltinShapes` in `analysis/context.hpp`, `"[T; n]"` for arrays, `"expect"` for the test context).

- [ ] **Step 1: Find the commit.** `git log --format="%h %s" slice-6-generics -- compiler/names/builtins.hpp compiler/names/builtins.cpp`. It must be slice 6's first separate commit and change only `compiler/names/builtins.*` and their test. **If there is no such commit, or it changes anything else: stop, change nothing, and report that Task 13 waits for it. Do not write a local table of modes.** Task 14 waits too. If slice 6 is merged into `main` by then, merge `main` instead and skip Step 2's cherry-pick.
- [ ] **Step 2: Cherry-pick** it with `git cherry-pick -x <sha>` and run `ctest --preset clang-cl-debug -j 3 -R NamesBuiltins`. Expected: PASS.
- [ ] **Step 3: Failing tests:**
  - `FlowBuilder.BuiltInMethodModes`: `Buffer.clear` receiver edit; `Buffer.try_push` receiver edit, parameter take; `File.close` receiver take; `File.open` static, parameter read; `Buffer.get`, `str.bytes`, `expect.error` read.
  - `FlowHandling.TheSpecExamples`: the spec's first and third examples (`save` and `run`) as goldens written in this plan's spelling, with `begin %n` for the owned `Result<File, IoError>` and `take %4` in `call File.close(take %4)`.
  - `FlowHandling.OwnershipLeavesAResultPayloadForCloseOnce` (spec, Testing): the trace of `run` with outcomes `{true, true}`: `call File.open`, `write file`, `consume %3`, `end %3`, `end %2`, `call File.close`, `consume %4`, `end %4`, `write $ret`, `end file`; with `{true, false}` `consume %4` still appears once.
  - `FlowClosure.EveryAcceptedBodyLowersAndVerifies` now also requires that no built-in method call keeps an `access?` operand.
- [ ] **Step 4: Run** the red step, then `ctest --preset clang-cl-debug -j 3 -R "FlowBuilder|FlowHandling|FlowClosure"`. Expected: FAIL.
- [ ] **Step 5: Implement**, then the gate, then commit `feat(flow): built-in method modes from the built-in table`.

## Task 14: The full gate and tidy

- [ ] **Step 1:** `cmake --build --preset clang-cl-debug --target tidy --parallel 3 -- -k 0`. Fix every finding; a NOLINT only with a reason on its line.
- [ ] **Step 2:** The gate, `ctest --preset clang-cl-debug -j 3` (slow tests included), and the same configure, build and `ctest -j 3` on `msvc-debug`.
- [ ] **Step 3:** Record the results (preset, tests passed and skipped, tidy file count) in `docs/backlog.md` under the slice, and commit `chore: slice 7 tidy and gate`.
