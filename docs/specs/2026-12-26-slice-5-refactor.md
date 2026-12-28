# Slice 5 refactor: type checking

**Status** · Approved by the owner, 26 December 2026, with the recommended answers to the plan's questions. Mode: critical. Baseline: `main` at 765a180. Plan: [2026-12-26-slice-5-refactor](../plans/2026-12-26-slice-5-refactor.md). Decisions: ADR 0030 and ADR 0031, both proposed.

## Goal

Type checking gets faster and uses less memory, and its code gets clearer owners of state. What the compiler prints does not change.

## Fixed behaviour

These are byte-identical to the baseline for every input:

- text diagnostics, `check --json`, exit codes, `--max-errors`
- `--emit=interface|deps|cfg|instances|ir`
- every table of `Analysis`: `TypeRef` and `ListRef` numbers, expression types and conversions, targets, patterns, paths, bindings, generic uses and types, instances, declared and returned types, origins, storage facts, unreached arms, constants and payloads

Type and list numbers follow first interning and are observable, so no change may reorder an `intern` or `list` call that makes something new. Nothing that reaches output iterates in hash order.

[ADR 0010](../decisions/0010-syntax-tree-and-recovery.md) holds: no recursion over trees. No new dependency and no thread.

## Measured baseline

26 December 2026, clang-cl 23.1.7 Release, Ryzen 5 5600, one pinned CPU. Timings here are noisy (up to 40% apart on the same binary), so only alternating side-by-side runs decide anything.

Whole run of `nex check`, unmodified build:

| Program | Lines | Time | Peak working set |
|---|---:|---:|---:|
| `mixed:808` | 81,608 | 757 to 985 ms (lowest 710) | 49.9 MB |
| `functions:16000` | 208,001 | 1,331 to 2,240 ms | 110.1 MB |
| `types:8000` | 176,002 | 953 to 1,124 ms | 80.9 MB |
| `modules:800` | 89,559 | 939 to 1,054 ms | 69.0 MB |

Type checking alone (`analyze`), instrumented build. "Peak" is the most live heap that `analyze` adds; "retained" is what is left after it returns.

| Program | Time | Allocations for each line | Peak | Retained |
|---|---:|---:|---:|---:|
| `mixed:808` | about 221 ms | 10.5 | 18.9 MB | 10.2 MB |
| `functions:16000` | about 335 ms | 6.5 | 46.6 MB | 30.1 MB |
| `types:8000` | about 298 ms | 9.5 | 22.7 MB | 11.7 MB |
| `modules:800` | about 198 ms | 10.8 | 23.7 MB | 14.2 MB |

On these four programs the live heap of the whole run is highest inside `analyze` (for `mixed:808`, 46.8 MB there against 38.7 MB in ownership), so a lower peak here lowers the peak of the run.

A sampled profile puts 28.7% of a mixed run in `analyze`. Inside it: the checker's own code 43%, heap calls 26%, `std::map` and `std::set` 14%, `nex_names` lookups 11%, memory moves and compares 3%. Scaling is linear on every shape measured.

## Scope

In scope, all under `compiler/analysis/`:

- `analysis.hpp`, `types.cpp`, `analyze.cpp`, `context.*`, `walker.*`, `declarations.*`
- `expressions.cpp`, `calls.cpp`, `statements.cpp`, `sources.cpp`, `aggregates.cpp`, `arrays.cpp`, `patterns.cpp`, `results.cpp`, `handling.*`, `view_headers.*`, `CMakeLists.txt`

Out of scope:

- **Slice 6's files:** `generics.cpp`, `substitution.cpp`, `instances.cpp`, `requirements.cpp`, `needs.*`, `constraints.*`, `conditions.*`, `conformance.*`, `persistent_arrays.*`, `units.cpp`. One exception, if the owner agrees: the call of the copy hook at `conformance.cpp:182` and `constraints.cpp:133`.
- **`nex_names`** (slice 4). Its lookups are called less often, not changed.
- **`flow/`, `ownership/`, `compiler/lower/`.**
- **The unused `open_length`** (`analysis.hpp:98`, "never set since slice 6"). Removing it crosses three owners, so it is a follow-up.

## Audit

| Problem | Where |
|---|---|
| One class holds about 250 functions and 51 data members of slices 5 and 6 | `walker.hpp:616-1468` |
| Three `std::function` hooks from `Context` back to the walker, set after both exist, with null checks at the uses | `context.hpp:135,141,161`, `analyze.cpp:29-34`, `declarations.cpp:159,1031` |
| Catch-all overloads accept any node kind that nobody handles, without an error | `walker.hpp:803,1362` |
| `of(kind)` does a full map lookup each time (4.9%) | `types.cpp:91` |
| The interner is a `std::map` of 40-byte keys (5.3%), with 13 byte vectors beside it | `analysis.hpp:264-285` |
| `list` allocates a vector for even one argument, and `make` allocates another | `types.cpp:97`, `persistent_arrays.cpp:108` |
| Six passes over each new list node, one for each flag | `types.cpp:113-144` |
| A path builds a vector, then copies it into its run | `expressions.cpp:265-320` |
| One segment is looked up in the names table up to three times | `expressions.cpp:147,153,214,269`, `calls.cpp:105-114` |
| `set_binding` looks up a symbol that `bind` looked up | `statements.cpp:86,111` |
| A written type allocates and uses a `std::set` even when it is already typed | `declarations.cpp:909-957` |
| Each body builds a new collector with its vectors, map and set | `handling.cpp:780-842` |
| A shape has two vectors, and interior nodes are shaped twice | `sources.cpp:225-262` |
| View facts allocate before they look in the memo | `view_headers.cpp:160-179` |
| The log of typed expressions grows for the whole package, though only constants and the use under way read it | `walker.cpp:602-606`, `requirements.cpp:416,548`, `generics.cpp:662,985,1591,1628` |
| Marks take 9 bytes for each expression of the package | `walker.hpp:194-208,1393` |
| Every binding is a node of a map keyed by a variant | `analysis.hpp:323,375` |
| One 1,097-line file has written types, declarations and containment | `declarations.cpp` |

## Design

The engine stays: one iterative walk with one stack of work ([ADR 0010](../decisions/0010-syntax-tree-and-recovery.md), [ADR 0012](../decisions/0012-type-checking.md)).

**Data (ADR 0031)**

- `TypeTable` finds a type through an open table of type numbers, as `PersistentArrays` finds its nodes. It keeps one byte of flags for each type and each list node, and the number of each plain kind once that kind is made, at the same point as today. A call of `of(error)` that looks unused can give `error` its number, so none is removed. The public functions and the numbering stay. References from `get` stay valid.
- `BindingTable` replaces `ModuleTypes::bindings`:

  ```cpp
  [[nodiscard]] TypeRef at(BindingSite site) const;
  [[nodiscard]] std::optional<TypeRef> find(BindingSite site) const;
  void set(StmtId stmt, TypeRef type);                          // one overload for each of a
  void set(PatternId pattern, TypeRef type);                    // statement, a pattern and a
  void set(ExprId caught, TypeRef type);                        // catch
  void set_parameters(FnId fn, std::span<const TypeRef> types);
  [[nodiscard]] std::vector<std::pair<BindingSite, TypeRef>> entries() const;  // in site order
  ```

- `DeclaredTypes::functions` becomes an `FnTable`, a vector sorted by `SymbolId` (ADR 0031). Its elements do not move, so the spans that calls hold stay valid. `interface_methods` stays a map, because slice 6's files read it.
- A source mark takes at most 2 bytes. The log of typed expressions is emptied before each body.

**Structure (ADR 0030)**

- `work.hpp` holds `ViewSite`, `may_form`, `parameter_site`, `ExprRef`, `ExprWork`, `StmtWork`, `LengthWork`, `CallForm` and `Callee`, unchanged. Slice 6 builds on it.
- One interface replaces the three hooks. The walker implements it and registers itself in its constructor, so it is `final`, and neither copied nor moved. A `Context` without a walker stays valid, as unit tests make one. The interface declares all its special members, so that `tidy` and `/w14265` accept it.

  ```cpp
  class LengthsAndCopies {
  public:
      virtual std::expected<std::uint64_t, TypeKind> array_length(names::ModuleId, ExprId, Placement) = 0;
      virtual void resolve_lengths() = 0;
      virtual bool copyable(TypeRef type) = 0;
  protected:
      ~LengthsAndCopies() = default;
  };
  ```

- Rules that need no walk become classes with their own memos: `BlockEndings` (does a block complete), `CopyTypes` (is a type `Copy`, does an enum have no payload), `MemberTables` (built-in signatures, methods from constraints). The walker keeps functions of the old names where slice 6 calls them.
- `declarations.cpp` splits into written types, declarations and containment.
- Every node kind of an expression and a statement is named by an overload, so a new kind does not compile until it is handled.

## Success

Measured against 765a180 by contract M of the plan. "Checking" is `analyze` alone.

| Measure | Baseline | Goal |
|---|---:|---:|
| Checking time, `mixed:808` | about 221 ms | 12% less |
| Checking time, `functions:16000`, `types:8000`, `modules:800` | 335, 298, 198 ms | 8% less each |
| Checking allocations for each line, `mixed` | 10.5 | 7.5 or less |
| Peak live bytes that checking adds, `mixed` | 18.9 MB | 15.5 MB or less |
| Retained bytes after checking, `mixed` | 10.2 MB | 8.5 MB or less |
| Peak working set, `mixed` | 49.9 MB | lower, with no shape higher |
| Any other shape | | no more than 5% worse |

The goals are to be measured and are not forecasts. A goal that is missed is reported with its number, and the accepted steps stay.

What this can do for the targets of the [performance review](../reviews/nex-check-performance.md):

- **Moves, does not reach:** 50 ms for 10,000 lines (checking is 28.7% of the run), 5 MB for 10,000 lines (last at 6.1), 20 allocations for each line (last at 31.2, of which checking is 10.5).
- **May move:** 9 MB for one large function.
- **Must hold:** scaling exponents of at most 1.10.

## Not done, and why

- **A recursive or parallel checker.** ADR 0010 forbids the first. The second risks the order of numbers and diagnostics.
- **An arena for all of checking.** Lifetimes are mixed, and no measurement asks for it.
- **Every `std::map` replaced.** Many are cold, or slice 6's.
- **A smaller `Work` variant.** It is 80 bytes, but all memory moves are 3.4% of checking.
- **A smaller `ExprInfo`.** It could save 4 bytes for each expression, but changes readers in slice 6, `flow/` and `lower/`. Reconsider if the memory goal is missed.
- **`const Context& context = context_;` removed everywhere.** It touches every file, slice 6's too, for no gain.
- **`generic_signature` (6.0%).** Slice 6 does it.
