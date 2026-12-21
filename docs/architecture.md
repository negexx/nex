# Nex compiler architecture

**Status** · Planned architecture for [Nex Draft 0.2](../Nex.md), with the part that exists marked as such. [ADR 0002](decisions/0002-cpp23-compiler.md) selects C++23. Three libraries (`nex_support`, `nex_frontend`, `nex_names`) and the `nex` driver are built today.

- **Implemented (slices 2 to 4).** Slice 2: the build, the source map, diagnostics and the `nex check` driver shell. Slice 3: the lexer and the parser, so `nex check` reports lexical and syntax errors (NX0101 to NX0105); the tree, recovery and limits are described below and in [ADR 0010](decisions/0010-syntax-tree-and-recovery.md). Slice 4: `nex check` takes a file or a package directory, reads its manifest and source files (NX0001 to NX0003, NX0306), parses them, resolves their names in `nex_names` (NX0301 to NX0305) and can print the interface and the dependency graph of the package (`--emit=interface` and `--emit=deps`) ([ADR 0011](decisions/0011-names-and-modules.md), proposed).
- **Not implemented.** There is no type checker, ownership checker, origin analysis, control-flow graph, lowering, interpreter, native backend or code generation, and no benchmark. `nex check` exits 0 for a program with a type error or an ownership error. Every other stage, target and mode below describes the plan, and the [roadmap](roadmap.md) identifies which slice introduces each one.

The compiler runs on the **host**. It checks Nex source and emits code for a **target**. The first pair is a Windows x86-64 host and target, followed by Linux x86-64. The host's C++ standard library, exceptions and allocator policy are implementation details. Nex has its own ownership checker, error model, layouts and public C interface.

## Pipeline

### Implemented today (slice 4)

```text
path → package loading (nex.toml, source files) → source snapshots → tokens → syntax trees
     → name resolution (declarations, imports and cycles, signatures, bodies)
          ├─ diagnostics (text or JSON)
          └─ with no error, --emit=interface or --emit=deps
```

`nex check` stops at the first stage that reports an error: reading, then parsing, then names. A check with no error found no syntax error and no name error, and nothing more. Names that need a type (a member of a value of unknown type, for example) are recorded as deferred lookups in `Resolution::deferred` and are not reported ([ADR 0011](decisions/0011-names-and-modules.md)).

Reading is adaptive ([ADR 0014](decisions/0014-adaptive-source-loading.md)). A package of fewer than 16 source files is read by the calling thread, one file at a time, and starts no thread. From 16 files, four reader threads read ahead, within a window of 64 files and 16 MiB, and the loader takes the files in path order, so the modules, the file ids, the diagnostics and the exceptions are those of reading one by one. Only `nex_cli` has threads.

### Planned complete pipeline

None of the stages after name resolution exists yet.

```text
Nex files → source snapshots → tokens → syntax trees → declarations and imports
    → typed bodies → control-flow graphs → ownership and origin checks
                                             ├─ nex check ends here
                                             └─ cleanup and lowering → typed Nex IR
                                                                        ├─ test interpreter
                                                                        └─ LLVM IR → objects → linker
```

Planned example, for slices 8 to 10: the checker exports the fact that `payload` returns a view into its input. A caller in another module cannot clear that input before the view's last use. For a valid caller, lowering inserts cleanup on both the success and error paths. Both the interpreter and the native backend consume that explicit behavior. Compare them against independent decoder cases to catch mistakes shared by both paths. Nothing in this paragraph is implemented.

## Language decisions in the pipeline

[ADR 0003](decisions/0003-language-surface.md) sets the call and binding rules. The [language reference](language/reference.md) defines user-facing behavior. The [feature catalogue](language/features.md) separates experiments from the compiler baseline.

The table is the plan for the complete compiler. Of its rows, slice 4 implements the name part of the frontend row, and it prints the declared interface as written (modes and `from` clauses are copied from the source, not checked, inferred or exported as origin summaries). Everything else in the table is not implemented.

| Stage | Required information and checks |
|---|---|
| Frontend | Parse a single dot for member access. Resolve the base as a type (`File.open`), value (`file.close`) or module (`records.payload`). Infer leading-dot cases from context. Resolve implicit fields after lexical bindings. Record explicit imports and package-root re-exports |
| Typed interface | Export receiver and parameter modes, `void` defaults, error type, view origin, constant dependencies and interface implementations. Recheck clients after any contract change |
| Analysis | Default to shared access, infer call effects from declarations and record implicit moves at source ranges. Check `var` access, `const` evaluation, ignored results and contextual literal storage |
| Control flow | Normalize `throws(E)` into one result representation. Expand `?` into success and failure edges. Evaluate arguments and initializers left to right. End caller ownership before either outcome of a consuming call |
| IR and backend | Represent result destinations directly. Distinguish direct construction from relocation. Lower cleanup on ordinary exits, propagate errors as values and keep traps separate. No Nex exception personality is required |
| Driver and tests | Generate a hosted entry adapter for fallible main, mapping success to 0 and failures to 1 after cleanup. Record expectations at the caller. Exclude test bodies from production output. Keep C exports separate from Nex visibility |

The [language documentation](language/README.md) is maintained directly in Markdown.

### Planned safety analysis

Starting in slice 7, `nex_analysis` will attach facts from guards to control-flow edges. Ownership analysis invalidates facts about changed values. The checker will record each operation's required condition, source range and reason for proving it or retaining a runtime check. `nex_lower` will consume those decisions and preserve the original trap path whenever a proof is missing.

For the [checked guarantees and explanation prototype](plans/safety-and-effects.md), analysis must account for implicit cleanup before `nex check` returns. Share the description of cleanup actions between checking and lowering. The checker can then summarize allocation attempts and possible traps without constructing LLVM IR. The driver will render `nex explain` from the same records. The interpreter and native tests check the decisions independently.

## CMake targets and data flow

Each library exposes a small C++ interface. Directory names below are proposed source locations. Add a target with its first tested behavior. Today the CMake project builds `nex_support`, `nex_frontend`, `nex_names` and `nex` (and `nex_cli`, the driver's library, from the `nex` row): `nex_analysis`, `nex_ir`, `nex_lower`, `nex_ir_eval` and `nex_llvm` are planned and have no directory yet. The order of rows describes the stages, while the dependency column describes which libraries each target may use.

| Target and location | Direct project dependencies | Input and output |
|---|---|---|
| `nex_support` in `compiler/support/` | None | Own UTF-8 snapshots, file IDs, byte ranges, line maps and diagnostics. Render text or versioned JSON |
| `nex_frontend` in `compiler/frontend/` | `nex_support` | Tokenize one file and parse it into a syntax tree of typed IDs, source ranges and syntax diagnostics (slice 3) |
| `nex_names` in `compiler/names/` | `nex_frontend`, `nex_support` | Read a manifest from text. Resolve the parsed modules of a package into symbols, the outcome of each name use, deferred lookups, dependency edges and diagnostics (slice 4). Print the interface and the dependency graph. No file system access: the driver finds and reads the files |
| `nex_analysis` in `compiler/analysis/` | `nex_frontend`, `nex_support` | Check types, constraints and patterns. Build control-flow graphs, track moves and borrows, validate every return and export checked origin summaries |
| `nex_ir` in `compiler/ir/` | `nex_support` | Define typed instructions, blocks, target facts and source spans. Verify and print the representation |
| `nex_lower` in `compiler/lower/` | `nex_analysis`, `nex_ir` | Convert checked bodies into Nex IR with cleanup edges, traps and concrete operations. Later emit reachable generic instances |
| `nex_ir_eval` in `tests/ir/` | `nex_ir` | Interpret the supported subset in tests, recording results, traps and cleanup events |
| `nex_llvm` in `compiler/llvm/` | `nex_ir` and private LLVM libraries | Translate verified Nex IR with LLVM's C++ API, generate debug locations, verify LLVM IR, optimize and emit target objects or assembly |
| `nex` in `tools/nex/` | Available compiler stages, optionally `nex_llvm` | Select commands, read target settings, coordinate diagnostics and caches, invoke the platform link driver and report exit status |

Keep LLVM headers, compile definitions, handles and library version checks in `nex_llvm`. Pass Nex types, target descriptions, byte buffers and diagnostics across its boundary. The checker uses explicit target facts for integer widths and alignment. Never infer a Nex target layout from the host's `sizeof`. Test the target description against LLVM's data layout and a C compiler once the native backend is enabled.

## Host implementation rules

- **Ownership.** Use RAII for files, resources and phase storage. Keep source snapshots immutable. Use distinct IDs for files, nodes, symbols, types and blocks. Qualify cached IDs by revision or rebuild the affected tables. A vector reallocation must never invalidate a saved compiler reference.
- **Views.** Treat `std::string_view` and `std::span` as temporary borrows. Store an owning snapshot and a byte range for persistent diagnostics. Keep arena-backed objects within their resource lifetime. Destroy nontrivial objects before releasing a `std::pmr::monotonic_buffer_resource`.
- **Syntax.** Begin with a handwritten lexer, recursive descent for declarations and statements, and, for expressions, precedence climbing with an explicit operator stack (at most one waiting operator for each of the six binary levels), which builds the same tree as a classic Pratt parse and takes constant stack for a chain of any length. Use typed variant alternatives and explicit visitors. Missing cases should fail compilation where practical. Recover at a declaration or block boundary.
- **Failures.** Use `std::expected` for operations that can return a value or a diagnostic ID. A separate diagnostic collection allows multiple errors. Convert LLVM errors inside the adapter. Keep C++ exceptions out of the C interface and model Nex traps, overflow and `Result` explicitly.
- **Optimization.** Attach LLVM attributes only when justified by the exact Nex operation. Preserve source ranges during lowering. Test aliasing, arithmetic edges, cleanup after moves and early returns in debug and release.

## Syntax tree and recovery

Slice 3 built the tree and the parser. The decisions and the measurements behind this section are in [ADR 0010](decisions/0010-syntax-tree-and-recovery.md).

**Files** (of `compiler/frontend/`; [ADR 0013](decisions/0013-front-end-file-layout.md), proposed). `syntax.hpp` is the tree and the header that users of the tree include; it takes the IDs, the nodes and the declaration payloads from `detail/syntax_ids.hpp`, `detail/syntax_nodes.hpp` and `detail/syntax_declarations.hpp`. `lexer.cpp` is the lexer, with its one table of words in `detail/lexer_words.hpp`. `parser.hpp` is the parse entry point. The parser is one translation unit, `parser.cpp`, which holds the driver, the diagnostics and the region bookkeeping; its class is declared in `detail/parser.hpp`, what the class works with is in `detail/parser_state.hpp`, and the grammar is defined in `detail/parser_{items,members,types,expressions,patterns,statements}.hpp`, which `parser.cpp` alone includes. The class and its state have internal linkage: with external linkage the parser was slower. `parser_depth.hpp` and `parser_recovery.hpp` and `.cpp` are as before.

**Tokens.** `lex(map, file)` makes one eager pass over the file and returns a `std::vector<Token>`. A `Token` is a kind and two 32-bit offsets, 12 bytes, and holds no text; the last token is `eof`. A malformed run is one `error` token with at most one NX0101 of its own. An `nl` token spans the first line break of its run, so it sits on the line it ends. The lexer keeps a stack of the open `(`, `[`, `{` and match bodies and applies the newline rules of [ADR 0005](decisions/0005-statement-continuation.md), with recovery rule R for invalid input. `LexStats` counts the scan steps (`bytes_examined`), the bracket operations and the recovery breaks. The lexer has no recursion.

**Tree.** One `SyntaxTree` per parsed file revision holds twelve arenas (vectors of nodes) and one pool for each of the 19 kinds of list. Five arenas are the categories: declarations, statements, expressions, types and patterns. The other seven hold the payloads that a declaration keeps out of line, so that it stays small: functions, structs, enums, interfaces, impls, the members of a struct or an impl, and the method signatures of an interface. A node is the range of its tokens and a `std::variant` of small structs, with an `Error` alternative for a skipped region. The range is a `LocalSpan`, the two 32-bit offsets (8 bytes where a `Span` has 16), and so is every name that a payload holds: nothing in a tree stores its file, and `SyntaxTree::span(local)` builds the `Span` with the tree's own `FileId` (index and revision). Children are typed IDs (`DeclId`, `StmtId`, `ExprId`, `TypeId`, `PatternId`, each a plain 32-bit index and each an alias of one `Id<Tag>`), never pointers, so a vector that grows invalidates nothing. Nodes are added children first, so inside one arena a child's ID is lower than its parent's (each category numbers its own nodes, so there is no order across arenas). `items()` lists the top-level declarations in source order. A name is the `LocalSpan` of its identifier token, or of the malformed (`error`) token that stands for it; nothing in the node says which, so a consumer must refuse a tree whose file has a diagnostic or re-check the spelling (`syntax.hpp`). A list (the segments of a path, the arguments of a type, the items of an import list) is a typed handle (`SegmentListId`, `TypeListId`, `ImportItemListId`) that `SyntaxTree::list(handle)` reads, so a node holds no container and every node is trivially copyable. The tree owns the storage of the lists: one contiguous pool for each kind of element, and a handle is where its list starts in the pool and how many elements it has, so a parse makes no allocation for a list of its own (the pools and arenas double when they are full). The tree knows its file, so a pool of spans holds the two offsets of each (8 bytes where a `Span` has 16), and `list()` gives a read-only view (`frontend/list_view.hpp`) that builds the `Span`, with the tree's file, as an element is read. The view is a `std::ranges::subrange` of those iterators, a borrowed range: an iterator holds its position and the file by value, so it outlives a temporary view, and only a change to the tree invalidates it. A list of IDs is a `std::span`. A kind of list is a `ListKind<Tag, Codec>` (`frontend/tree_storage.hpp`): a tag that names it and the codec of its elements. `ListId<Kind>` is the handle type of a kind and `ListPool<Kind>` its pool, so two kinds have different handle types and different pools even when they hold the same element type, and a handle of one kind does not convert to another. A handle does not say which tree it came from: it is checked against the tree at hand by `contains()`, and a handle of another tree of the same shape is not detected. A new kind is a tag, a kind alias, a handle alias and one entry in the tree's tuple of pools: `Mark`, `mark()`, `rollback()` and `add_list()` are written over that tuple and need no change, and a test walks the tuple to check that every pool is rolled back. Step 4a' measured this against one vector for each list: `tests/unit/alloc_count_test.cpp` holds the workloads, the structural digests and the pass rule, and `bench/parse_storage_bench.cpp` the times. `contains(id)` says whether an ID is in range for that tree and category, and the accessors require it.

**ID locality.** An ID means something only with the tree that made it. The tree exposes the `FileId` of the revision it was parsed from. Anything that keeps an ID beyond the tree, or across a tree, cache or revision, pairs it with that `FileId`, and `SourceMap` reports an old revision as `stale_id`. An in-range ID used with the wrong tree cannot be detected.

**Parsing.** `parse(map, file)` lexes the file, parses the tokens by recursive descent (for expressions, from step 5, precedence climbing with an explicit operator stack: at most one waiting operator for each of the six binary levels, the same tree as a classic Pratt parse, and constant stack for a chain of any length; a recursive Pratt loop would be a self-recursive cycle without a depth guard, which the depth convention forbids) and returns the tree, the lexical and syntax diagnostics together, stably sorted by begin offset and bounded as below, and the counts `LexStats` and `ParseStats`. The parser reads tokens through one cursor (`peek`, `advance`, `split_greater_equal`): a `>=` that closes a type argument list is read as `>` and `=`, with the tokens unchanged. A syntax error ends only its own item or statement (see Recovery below): it gets at most one syntax diagnostic (NX0102, NX0103 or NX0104) and one error node. The nodes and lists that the failed item made are rolled back out of the arenas and the list storage first (post-order creation makes that a truncation), so the tree holds only nodes that `items()` reaches. `ParseStats::nodes_created` still counts them: it is the work done.

**Bounded diagnostics.** (Step 14c, `compiler/frontend/diagnostic_list.hpp`.) `lex` and `parse` take the most diagnostics to keep: `kDefaultMaxDiagnostics`, 1,000, unless the caller says otherwise, and `kNoDiagnosticLimit`, 0, for all. The kept ones are the first in ascending order of begin offset, a lexical one before a syntax one at the same offset. The others are only counted. One rejected on arrival is never built and has no message formatted, so error-dense input costs the tokens and the tree and no more for the rejected ones; one displaced by an earlier one was already built, and is dropped. When some are left out, one `NX0105` note follows the kept ones, with the span of the first one left out ([the contract](contracts/diagnostics-json.md#diagnostic-limit)). The lexer and the parser offer theirs to one `DiagnosticList`. Both can find a diagnostic after one at a later offset (an unterminated string or comment after the ill-formed byte inside it, an `NX0103` after the errors inside its statement), so the list takes an earlier one in place of the last one kept. The limit changes nothing else: tokens, tree, `LexStats` and `ParseStats` are the same at every limit. Without it, `lex` gives its diagnostics in the order it found them.

**Recovery.** (Step 10b: the parser, with the token tables and the scanner in `parser_recovery.hpp` and `parser_recovery.cpp`.) A syntax error ends a region, not the parse. A region is an item or a statement. When one fails, the parser makes one NX0102 for it (none at a malformed token, whose NX0101 is the diagnostic, and none at an end of file that already has one), rolls the tree back to the `Mark` taken when the item or statement began (the 12 arenas and 19 pools; the scratch stacks of lists that were being gathered are released by their own scope and recovery never clears or resizes them), skips tokens with an iterative scan, and puts one `ErrorDecl` among the items, or one `ErrorStmt` in the block, over exactly the tokens it skipped: from the first token of the region to the last one that is not a line break, and the line break that ends the region is taken and not covered. The cursor always moves, because a region holds its first token. `ParseStats::tokens_skipped` counts those tokens (line breaks inside a node included), `error_regions` the regions entered, and `silent_regions` the regions that have no diagnostic because they are the rest of a mistake that the region before them reported (a token that cannot follow an item or a statement that held a region, as the `garbage` of `fn a() { let = 1 }  garbage`).
- **Words that start an item.** `pub fn struct enum interface impl import type const comptime @`, and `test` before a string. At the start of a line such a word counts as an item only with what its item needs after it: a name after `fn`, `type`, `struct`, `enum`, `interface`, `const`, `import` and `@`; a name or `<` after `impl`; after `pub`, one of `fn struct enum interface type const import` and a name, or a method (`static`, `read`, `edit` or `take`, then `fn` and a name); `assert` after `comptime`; a string after `test`. Without it (`type: u8`, `const,`, `fn,`, a lone `type` before `}`) it is a name that is wrong, and it is meant to end no region and no body; the known limits below say where that does not hold.
- **Where a region ends.** The scan mirrors the lexer's stack of brackets. An item region ends at a boundary token (`struct enum interface impl import type`, or `test` before a string) past the token where the parser failed, at any depth, unless that token starts a line and is no item there. It also ends at a line break before a word that starts an item: with no brace, `(` or `[` open, the word alone is enough; with a `(` or `[` open at that break (where recovery rule R made it), the word needs the shape of an item. An item that failed inside a brace of the module (an import list, or a struct literal or a match of a constant) also ends at such a line break inside any brace, again with the shape of an item; inside a block of a match arm or a `catch` (a `{` after `=>`, `catch` or the `|` of a capture) only the words that end a function body do that, because `const` and `comptime` are statements there. An item start in the middle of a line that is not a boundary token (`fn`, `const`) does not end a region. The token where the parser failed ends a region only as a line break or a closing brace, so `let type = 1` and `import a.type` have one diagnostic. A statement region ends before the line break at the block's own depth, before the closing brace of the block (which it does not consume), or at a word that ends a function body, under the same rule for a word at the start of a line. After a region at the item level the next item needs no line break before it (the lexer emits none inside an open brace).
- **A body that is not closed.** One NX0102 at the word that ends the body; the declaration becomes an `ErrorDecl`, no token is inserted, and the next item parses from that word. A function body ends at `struct enum interface impl import type fn pub @` or `test` before a string; a struct, enum, interface or impl body ends at `struct enum interface impl import type const comptime` or `test` before a string (the tables are `kFunctionBodyEnderKinds` and `kTypeBodyEnderKinds`); a brace of the module ends as a function body does, and also at a `const` or `comptime` that starts a line with the shape of an item. Where an expression, a type or a pattern is wanted (inside a `(` or `[` that the lexer left open, or in a literal or an arm), such a word ends the body whatever follows it. At the start of a statement, member, field or arm, such a word ends the body in the middle of a line, and at the start of a line only with the shape of an item. Anywhere else, where a name or punctuation is wanted (a `)`, `]` or `,` after `g(1`), only a word that starts a line with the shape of an item ends it: on the line of the statement it is a wrong statement. Outside every body, `test` before a string at the start of a line is an item where an operand is wanted (`const x =`, then `test "ok" {}`): recovery rule R makes no line break before it. The lexer does not repair a `(` left open inside an unclosed brace (its rule R is off inside any brace), so the parser does not need a line break between a region and the item after it.
- **Known limits.** In a constant, a wrong token before the end of a line inside an open `(` (`.a => g(1 2`, then `const y = 2` and `fn f() {}` on later lines) leaves no line break to stop at, so those items are part of the one `ErrorDecl`. A block after a mistyped introducer (`.a -> {`, `.a = {`, `catch |e {`) is not seen as a block, so a `const` on a later line of it ends the constant early and gives a second diagnostic. A keyword used as a name on its own line still gives more than one diagnostic in three places, with the following declarations kept: the second and later such lines of a parameter list outside every brace (the scan forgets the open `(` at the first line break, so the word alone ends a region); at the start of a match arm (`type => 2`, where an operand is wanted); and wherever else an operand is wanted (`g(a,` then `type)`). In a struct, enum, interface or impl body that is not closed, a following `const` that is no item (`const self = 1`) does not end the body, so the declarations after it are part of the one `ErrorDecl`.
- **Assignment targets.** A place is a name, a member or an index. A slice (a subscript with a range, `a[..]`) is not one and is NX0102 at the assignment operator; `a[..][0]` and `a[..].len` are places.
- **Malformed tokens.** An `error` token stands for one operand (`ErrorExpr`), one type (`ErrorType`), one pattern (`ErrorPattern`) or a name, with no syntax diagnostic. Where a keyword or punctuation is required it is a silent syntax error, which starts a region.
- **Nesting too deep (NX0104)** is recovered like any error: the statement becomes an `ErrorStmt` in the enclosing block, or the item an `ErrorDecl` when its expression is too deep.
- **Not done.** There is no recovery inside a member list and no `ErrorArm`: a broken struct, enum, interface or impl member, or a broken match arm, makes the whole declaration one `ErrorDecl`, up to the sync point of the item scan. A method that is not closed ends its impl at the next `fn` (the enders above), and the `}` that was the impl's is then a region of its own. A token can be scanned again for each nesting level of failing statements, up to about one step per token per level: 249 steps per token were measured at the 256-level cap for nested `if`/`else` (statement-level failures), so the cost is bounded by the depth guard and linear in the file at a fixed depth, and only a crafted input makes it costly (`tests/unit/recovery_scaling_test.cpp`). Match-arm blocks, call arguments that hold a catch block or a match, and mixed nests also rescan, at about 125, 85, 85 and 84 steps per token at the cap (step 14a, `tests/unit/scaling_test.cpp`).

**Depth limit.** One counter is shared by every guarded parsing function. A function takes a `DepthGuard` where a level of nesting opens, and names a `DepthSite` (the name is for tests and the inventory: the counter does not tell sites apart). Not every recursive function takes a guard, but every recursive cycle contains one; the convention is written once in `compiler/frontend/parser_depth.hpp`. The depth of a position is the number of live guards of any site, its own included, and a leaf is a level. The limit is 256: 256 live guards are fine, and the 257th reports NX0104 once, at its first token, and the construct that holds it fails and is recovered like any other error (see Recovery above), so the parse goes on. One exception: a malformed (`error`) token that would start the 257th level gives no NX0104. Its own NX0101 is the only diagnostic, and a later ill-formed UTF-8 byte gives none, since the lexer reports only the first ill-formed sequence of a file. This bounds the guarded frames on the stack at once, whichever functions they are in, and not the tree's own height or the stack use of one frame. At 256 levels of the worst construct, MSVC Debug used about 44% of its 1 MiB default stack when last probed (16 December 2026); the probe is not in the tree, so the figure is a working note ([ADR 0010](decisions/0010-syntax-tree-and-recovery.md), topic 4). The limit is a limit of this compiler and not a rule of the language ([NX0104](contracts/diagnostic-codes.md)). The tree's destructor and copy are flat vector operations and do not recurse.

**`misc-no-recursion`.** `.clang-tidy` enables `misc-*`, which includes `misc-no-recursion`. Recursive descent is the architecture, so each recursive function of the parser's grammar headers carries `// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard` on the line before it, and the row is listed in [cpp-style](contracts/cpp-style.md#nolint-in-use). The check reports every function of a recursive cycle at its definition, and nowhere else, so every function of a cycle needs the comment, whether or not it takes a guard itself. The test walkers are iterative.

The decisions behind this section (the tree storage and its numbers, the 8-byte spans, rule R, the shared depth counter and the stack margin, the recovery rules, the rescan costs and the diagnostic limit) are recorded in [ADR 0010](decisions/0010-syntax-tree-and-recovery.md), which the maintainer accepted on 16 December 2026.

## Toolchain

| Area | Baseline | When needed |
|---|---|---|
| Compiler build | CMake, Ninja, CTest and a C++23 standard library | Slice 2. Prefer Clang or clang-cl where available. MSVC is the local Windows fallback |
| Test infrastructure | Register unit and integration programs with CTest. Use GoogleTest for suites that benefit from fixtures | From slice 2. Keep the initial probe small. Consider LLVM lit and FileCheck for native IR regression cases |
| Dependencies | Prefer target-local CMake configuration. Use a pinned vcpkg manifest for third-party test libraries when introduced | Isolate LLVM as a separately versioned development package. No automatic LLVM download in the checker configuration |
| Quality tools | clang-format, clang-tidy and supported sanitizer builds ([C++ coding standard](contracts/cpp-style.md)) | Check host code, especially invalidated views, source revisions and allocation failures |
| Native output | LLVM C++ API and platform driver with LLD preferred where verified, otherwise the platform linker | Slice 10. Record the SDK, runtime and linker used by each target |
| Measurement | CTest correctness fixtures and optional Google Benchmark for C++ components | Keep compiler measurements separate from the common C, C++, Rust and Nex application harness |

The commands below are the build interface. Slice 2 implements the checker build; the native build is slice 10. Run them from the repository root in an initialized developer shell. The project uses `target_compile_features` with `cxx_std_23`, disables compiler extensions and probes required library features. CMake's host build type controls the compiler binary. Nex's own build profiles control the code that binary emits.

### Checker build

From slice 2, the default `NEX_ENABLE_LLVM=OFF` configuration must skip LLVM discovery entirely. Planned: from slice 8, `nex check` performs ownership checking (today it checks syntax and names only). A checker-only driver should explain how to enable native output when asked to build an executable.

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug
ctest --preset clang-cl-debug
```

The presets use vcpkg for the test libraries (`VCPKG_ROOT` must be set) and set `NEX_ENABLE_LLVM=OFF`. Without vcpkg, `cmake -S . -B build/lib -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNEX_BUILD_TESTS=OFF` builds only `nex_support`, `nex_frontend`, `nex_names` and the `nex` driver, with no test libraries. The full set of presets, `format-check` and `tidy` is in [the project instructions](../.claude/CLAUDE.md#commands).

On Windows, verify that the active compiler, standard library headers and x64 libraries come from the same MSVC toolset version. If the debug database service fails with C1902, try `-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded` in a fresh configuration using CMake 3.25 or newer with policy CMP0141 set to NEW.

**Local probe, 12 December 2026.** A standalone CMake project using MSVC 19.52, CMake 4.3.3 and Ninja 1.13.2 compiled and ran a CTest case exercising `std::expected`, `std::variant`, `std::span` and PMR storage. The temporary developer shell needed matching MSVC header and library paths and embedded debug information. CMake selected MSVC's latest language mode for `cxx_std_23`, which is the C++26 draft; the repository overrides it to `/std:c++23preview` and a test asserts `__cplusplus == 202302`. Keep source within C++23 and verify portability with a second compiler. At that time CMake did not discover an LLVM package. See the verified toolchain below.

### Verified local toolchain

Recorded 12 December 2026 on Windows 11 x86-64. A throwaway probe outside the repository built a checked 32-bit addition with LLVM's C++ API, passed the LLVM verifier, emitted an x86-64 COFF object (`addl`, `jo`, `ud2`) and linked it into a separately compiled C host. The input `2 + 3` printed `5`. The input `2147483647 + 1` terminated with `0xC000001D` (illegal instruction), the trap. The result held with `clang-cl` 23.1.7 in Release and with MSVC `cl` 19.51 in Debug. Slice 2 later ran the repository's tests on this setup with the presets above.

| Component | Version | Notes |
|---|---|---|
| LLVM development package | 23.1.7, the official `clang+llvm-23.1.7-x86_64-pc-windows-msvc` archive. Its SHA-256 matched the digest published with the release | The standard Windows installer ships only the C API and tools, so it cannot serve `nex_llvm`. The package is a Release build with assertions, RTTI and exceptions off, static libraries and the dynamic release CRT |
| Clang, `clang-cl`, LLD, clang-tidy, clang-format | 23.1.7 | From the official installer |
| MSVC | 19.51 (toolset 14.51), with 14.52 also present. Windows SDK 10.0.26100 | Visual Studio Build Tools 2026 18.9 with the C++ workload. The first install had no C++ tools component or `vcvarsall.bat`, which also stopped vcpkg |
| CMake and Ninja | 4.3.3 and 1.13.2 | |
| vcpkg | 2026-07-13 | zlib 1.3.2, zstd 1.5.7 and libxml2 2.15.3 for the `x64-windows-static-md` triplet |
| MinGW `g++` | 15.2.0 | Compiles a C++23 check using `std::expected`, `std::variant`, `std::span` and `std::pmr`. It cannot link the MSVC-built LLVM libraries, so use it only as a third compiler for the LLVM-free checker |

`cl`, `clang-cl` and `g++` all compiled and ran that C++23 check.

The native-backend CMake must handle these findings:

- **Dependencies.** LLVM's exported targets require `ZLIB::ZLIB`, `zstd::libzstd_static`, `LibXml2::LibXml2` and `DIASDK::Diaguids`. Provide the first three from vcpkg. The vcpkg static zlib is named `zs.lib`, which CMake's `FindZLIB` does not search for, so pass `ZLIB_LIBRARY` and `ZLIB_INCLUDE_DIR`. vcpkg names its zstd target `zstd::libzstd`, so define an interface target called `zstd::libzstd_static` before `find_package(LLVM)`. Pass `DIASDK_INCLUDE_DIR` and `DIASDK_LIBRARIES` from the Build Tools `DIA SDK` folder (`diaguids.lib`).
- **C runtime.** Set `CMAKE_MSVC_RUNTIME_LIBRARY` to `MultiThreadedDLL` in every configuration that links the LLVM libraries, Debug included.
- **RTTI and exceptions.** The package was built without them. Do not derive from LLVM polymorphic classes in `nex_llvm` with RTTI enabled.
- **Assertions.** They are off, so misuse of the LLVM API can fail silently in this package. Slice 10 decides whether to add an assertion-enabled LLVM build for Debug.
- **Data layout.** For `x86_64-pc-windows-msvc` LLVM reports `e-m:w-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128`. Test the Nex target description against it.

Keep machine-specific paths out of tracked files. Express the setup as a vcpkg manifest and CMake presets.

### Native build

From slice 10, use a separate build tree. Resolve [LLVM's CMake package](https://llvm.org/docs/CMake.html) with `find_package(LLVM REQUIRED CONFIG)` only when native support is on. If necessary, pass `-DLLVM_DIR=<directory-containing-LLVMConfig.cmake>` to the configure command. Check the selected release, host ABI, runtime library, debug settings and available targets before linking.

```sh
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release -DNEX_ENABLE_LLVM=ON
cmake --build build/native
ctest --test-dir build/native --output-on-failure --no-tests=error
```

First emit a checked addition function, run the LLVM verifier, produce a Windows COFF object and call it from an independently compiled C program. Run a successful input and a trapping overflow in separate processes. Then test the decoder with generated C headers, including the zero-length input contract. Validate pointer identity and length inside Nex as well as the C return status. Linux adds ELF and System V calling-convention tests.

## Nex modes and cache boundaries

The table is the plan. The only driver command today is `nex check [--json] [--max-errors=<n>] [--emit=interface|deps] <path>`, and it runs the first three stages of the check below it: reading, parsing and names. `build`, `run`, `test`, `fmt` and `bench` do not exist, and neither do the `debug`, `release` and `size` modes. Nothing is cached: every run reads and checks the whole package again.

| Mode | Planned work | Today |
|---|---|---|
| `check` | Analyze through ownership and report diagnostics. Skip code generation and linking | Reads, parses and resolves names. No type or ownership analysis. `--emit=interface` and `--emit=deps` print the declared interface and the import graph |
| `debug` | Emit debuggable native code with the specified arithmetic, trap and cleanup behavior | Not implemented |
| `release` | Optimize under those same semantics. Compare outputs and cleanup events against debug and interpreter results | Not implemented |
| `size`, later | Optimize for deployment size and report the resulting throughput cost | Not implemented |

Planned caching: cache parsed snapshots, exported interfaces, checked functions, specialized bodies and objects separately. Private edits invalidate affected bodies. Changes to exported types, layouts or origin summaries invalidate consumers. Inlined and generic body changes also invalidate their generated callers. Include target, compiler, backend version and relevant flags in artifact keys. Validate incremental results against clean builds before parallelizing.

CTest runs the compiler's own tests. The future `nex test` command and `nex.lock` file, and the dependencies of `nex.toml`, belong to Nex packages. (Since slice 4 `nex check` reads a minimal `nex.toml`: the [package manifest contract](contracts/package-manifest.md).) They remain independent of CMake and the compiler's third-party dependencies.
