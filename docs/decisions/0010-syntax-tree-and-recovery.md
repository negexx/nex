# 0010 · Syntax tree, recovery and bounded diagnostics

**Accepted** · 16 December 2026 · Slice 3, lexer and parser

This record fixes the decisions that slice 3 took inside the approved [spec, revision 5](https://github.com/negexx/nex/blob/765a180/docs/specs/2026-12-14-slice-3-lexer-parser.md) and the [architecture review](https://github.com/negexx/nex/blob/765a180/docs/plans/slice-3-architecture-review.md): the tree, the recovery rules, the depth limit and the diagnostic limit. It amends [ADR 0005](0005-statement-continuation.md) for invalid input (rule R). Every number comes from the slice 3 ledger, [docs/plans/slice-3-lexer-parser.progress.md](https://github.com/negexx/nex/blob/765a180/docs/plans/slice-3-lexer-parser.progress.md), and names its preset or library build where the ledger does. The frontend is a syntax checker: there is no name resolution, no semantic check and no compiler, and no number here is a compiler benchmark.

## Context

The spec fixed the shape of the tree, the recovery granularity and the depth limit, and left the storage and the depth accounting to the plan. The architecture review of 14 December 2026 changed four of those (storage, one depth counter, rule R, and the unclosed-body rule), and the build then found more recovery sync points and the diagnostic limit. This record gathers the decisions and the measurements behind them. Each topic below has its context, its decision and its consequences.

## Decision

### 1. Tree storage: typed arenas and pooled lists behind read-only accessors

**Context.** The first tree gave each list-bearing node its own `std::vector`: 1.0 to 2.5 heap allocations per type node (review, section 1). The review's layout benchmark (orchestrator, type aliases only, one machine) counted 80,082 allocations for the repeated workload with that layout and 138 with pooled lists; retained tree bytes were 4.40 MB and 2.14 MB.

**Decision.** `SyntaxTree` (`compiler/frontend/syntax.hpp`) holds 12 arenas (the five categories and seven out-of-line payloads) and 19 list pools. A list is a typed handle (`ListId<Kind>`) read through `SyntaxTree::list` as a read-only view. The parser gathers a parent's children in scratch stacks and appends each finished list once. One `Mark` covers all 12 arenas and 19 pools, so a failed region rolls back in one step. The checkpoint (step 4a', ledger) measured the pooled layout against the vector layout on clang-cl-release, with allocations from the implementer's count and timings from interleaved runs without the counting allocator (the figures below are working notes of that step, not re-run):

- tree allocations, vector to pooled: single-name types 10,121 to 61; import lists 20,101 to 65; mixed 25,148 to 91; nested 255 levels 558 to 31;
- live bytes: 1.71 to 1.64 MB; 2.61 to 2.16 MB; 2.71 to 2.51 MB; 29 KB to 12 KB, in the same order;
- parser phase 29% to 69% faster; tree destruction 80% to 100% faster;
- the same pooled layout with 16-byte spans instead of 8-byte ranges had the same allocation counts, 8% to 48% more live bytes, and no time gain. The span size is therefore not what made the time difference.

Adjusted allocations on the large workloads were 61 to 91 (0.0028 to 0.0065 per node). The checkpoint met the pass rule as amended on 15 December 2026, and the pooled layout was adopted.

**Consequences.** A new list kind is a tag, an alias, a handle, one entry in the pool tuple and one `add_list` call; a test walks the tuple to check that every pool rolls back. Arenas and pools keep their capacity after a rollback, so the memory of an error-dense file is the high-water mark of the nodes created, not the size of the final tree (ledger, step 10c). The allocation bound on small trees is derived from the growth of the containers; the tight guard is a per-build table (ledger, step 8).

### 2. Spans: an 8-byte local range

**Context.** A `Span` holds a file and two offsets (16 bytes). Every node and name repeated the file. The review proposed an 8-byte range rebuilt with the tree's `FileId` (review, row 17).

**Decision.** Nodes, names and list elements store `LocalSpan`, two 32-bit offsets (8 bytes). `SyntaxTree::span` builds the `Span` with the tree's own `FileId` (index and revision), with no global or thread-local state. The maintainer approved the change on 14 December 2026 as one commit, on the conditions that digests, dumps, diagnostics and allocation rows stay the same (ledger, step 8b-span).

Node sizes, before to after: ExprNode 48 to 36 bytes; StmtNode 52 to 36; DeclNode 52 to 36; PatternNode 40 to 32; TypeNode 36 to 28. Live bytes fell by 15.9% to 25.1% on the declaration workloads and by 12.1% to 24.0% on the commit-1 workloads (error-in-every-item by 2.7% to 8.6%), on each of the three library builds of the ledger (msvc-stl checked, msvc-stl unchecked, libstdc++). The ledger does not name the preset for these byte counts.

**Consequences.** A node no longer holds its file, so `validate_syntax` takes the source's `FileId` and checks the tree's file against it (ledger, step 8b-span). An in-range ID used with the wrong tree is still not detected, as the spec's ID rule says. A lexer timing gap of +5% to +11% seen in the interleaved bench on smaller trees did not reproduce when the conditions agreed (within about 1%, ledger, step 14b); the earlier figure is recorded as an allocator-state artefact, not as a proven cause.

### 3. Recovery rule R: invalid input only, an amendment to ADR 0005

**Context.** An unclosed `(` or `[` at the module level stayed on the lexer's bracket stack, so every later line break was suppressed and every later item was lost (review, D3; ledger, step 3, finding S2).

**Decision.** The ADR 0005 amendment, as built (`Lexer::settle_line_break` and `recover` in `compiler/frontend/lexer.cpp`): when a line break is pending, no brace or match body is open, and the next token is one of `pub fn struct enum interface impl import type const comptime @`, the lexer pops every open `(` and `[`, resets the module-level `match` claim counter and emits the `nl`. `test` is not in the set because it is contextual. `LexStats::recovery_breaks` counts each line break where the rule acted. `LexOptions::recovery` switches the rule off, and only the comparison tests do so.

Evidence (ledger, step 10a; `tests/unit/lexer_recovery_test.cpp`): with the rule on and off, the same tokens, `bracket_operations` and `bytes_examined`, and `recovery_breaks` of 0, on 45 pass-corpus files, the 116 accepted reference rows and 2,000 generated programs, in LF and CRLF form. On 5,000 seeded token soups with no `match` keyword, the stream with the rule is the stream without it plus inserted `nl` tokens.

**Consequences.** A valid program never reaches the rule: the reference has no construct that starts with one of those words inside `(` or `[` at the module level, and the test confirms it. Inside any open brace the rule is off, so an unclosed `(` in an unclosed brace still hides later line breaks; the parser copes with that, and the limit is pinned by a lexer test (ledger, step 10a, ruling 92). A `}` also pops the `(` and `[` left open above the nearest brace (ledger, step 3, ruling 24). Both changes act on invalid input only. Any further amendment of ADR 0005 needs a new ADR, and none is made here.

### 4. One shared depth counter, limit 256, and the measured stack

**Context.** Spec revision 4 (D2) asked for one counter. Per-site counters allow sites times 256 live frames, and the stack bound must cover the total. The default main-thread stack of MSVC Debug is 1 MiB.

**Decision.** `DepthGuard` (`compiler/frontend/parser_depth.hpp`) counts the live guards of every site. The five `DepthSite` names (type, expression, prefix, block, pattern) are for the tests and the inventory only. `kMaxDepth` is 256 live guards. The leaf counts as a level, so 256 pass and the 257th reports NX0104 once, at its first token. One exception: when the token that would start the 257th level is a malformed (`error`) token, no NX0104 is reported. Its NX0101 is the only diagnostic, and a later ill-formed UTF-8 byte has none, since the lexer reports only the first ill-formed sequence of a file (checked with `nex check` on a nest of 255 parentheses). NX0104 is the compiler's limit, not a rule of the language. Thirty-nine functions of `parser.cpp` carry a `misc-no-recursion` suppression; each cycle holds a guarded function, which `depth_inventory_test.cpp` checks.

Stack at 256 levels, worst construct (struct-literal field), step 11. These are working notes: the probe is not committed, so they cannot be re-run from the repository (method: a Debug build of the nest of each site, the test thread's stack cut by a linker `/STACK` reservation, bisected to the smallest size that does not crash, one run each):

| Build | Bytes | Share of 1 MiB |
|---|---|---|
| msvc-debug | 819,200 (3,136 per level; a 768 KiB reservation crashes) | 78.1% |
| gcc-debug | 585,728 | 55.9% |
| clang-cl-debug | 573,440 | 54.7% |
| msvc-release | 565,248 | 53.9% |
| clang-cl-release | 286,720 | 27.3% |

The worst mixed nest of 120 levels used 55.1% on msvc-debug and 39.1% on clang-cl-debug. The user ruled (ledger, ruling 12) that the limit stays at 256 and that frame reduction (msvc-debug frames such as `parse_binary` at 776 bytes) is a separate task, not part of slice 3. The 256-level depth tests run on the default stack, so a frame regression crashes them.

**Consequences.** The counter bounds the number of guarded frames, not their size. On msvc-debug, 22% of the default stack is the remaining margin at the limit. The re-measurement that ruling 12 asked for at step 14b is not in the tree: `tests/unit/measure_frontend.cpp` has no stack mode, so the table above is the step 11 result. The 36 depth tests of step 11 cover every site, mixed nests and the inventory; the nest tests are labelled `slow` (ledger, step 11).

**Amendment, 16 December 2026: smaller frames.** The frame reduction is in slice 3 (commit 357b4c4, `parser.cpp` only): each hot recursive function keeps only what lives across its recursive call, and the rest is in non-recursive helpers. The worst pure nest of 256 levels, on the same base without and with the change, as a share of 1 MiB:

| Build | Before | After |
|---|---|---|
| msvc-debug | 772 KiB, 75.4% (struct literal) | 452 KiB, 44.1% (subscript) |
| clang-cl-debug | 576 KiB, 56.2% | 388 KiB, 37.9% |
| gcc-debug | 580 KiB, 56.6% | 388 KiB, 37.9% |
| msvc-release | 452 KiB, 44.1% | 388 KiB, 37.9% |
| clang-cl-release | 260 KiB or less | 260 KiB or less (below what the probe resolves) |

These supersede the step 11 table and the margin above. They are working notes too: the probe is not committed. The limit stays at 256.

### 5. Splitting `>=` after type arguments

**Context.** In `Option<u8>= x` the `>=` closes a type argument list. The reference says the parser reads it as `>` followed by `=`.

**Decision.** `Cursor::split_greater_equal` consumes the `>` and leaves an `=` that starts one byte later. The token array is unchanged, so the tree holds no synthetic token. The validator accepts an endpoint one byte into a split `>=` only as the end of a type that has type arguments, or as the start of an error node (spec revision 4). Begin and end are checked against separate token-edge sets, so a span may not start or end in whitespace, a comment or a line break (ledger, step 4b).

**Consequences.** The split is a fact the validator must know, and an error node can start inside a token. Negative controls exist for each rejected position: inside an identifier, inside `==`, `<=` or `=>`, at an unsplit `a >= b`, and at the start of a node that is not an error (ledger, step 4b).

### 6. Expressions: precedence climbing with an explicit operator stack

**Context.** The approved spec's Parser section says "precedence climbing with an explicit operator stack". The review's row 18 said to keep Pratt and reject an iterative stack. The step 5 implementation has the stack.

**Decision.** `parse_binary` keeps at most one waiting operator for each of the six binary levels, and the levels strictly rise on the stack. A chain of any length takes constant stack, and no self-recursive cycle exists without a guard. A `catch` with a block handler closes at once: `x catch { f() } + 1` is NX0102 and `(x catch { f() }) + 1` is accepted (ledger, steps 5 and 7). A precedence oracle checks 5,000 random cases per run against expressions printed with minimal parentheses (ledger, step 5).

**Consequences.** The ledger's ruling 50 judged this the same tree as a classic Pratt parse and not a material deviation. The review's row 18 said to reject it, so the maintainer should confirm this structure when accepting this record.

### 7. Attributes on items: `AttributedDecl`

**Context.** The reference's item grammar is `{ attribute [ NL ] } item`. An attributed declaration needs its attributes without copying the declaration.

**Decision.** An item with attributes is one `AttributedDecl{attributes, inner}`. Its span begins at the first attribute and ends where the inner declaration ends. The inner declaration keeps the span of its own tokens. Wrappers never nest, so all attributes of an item are in one list. A declaration without attributes has no wrapper. `SyntaxTree::declaration_of` and `attributes_of` unwrap. Struct members carry their attribute list inline. Attributes on enum cases, interface signatures and impl methods are NX0102. Any attribute name parses: an unknown name is left to name resolution (ledger, step 8).

**Consequences.** A consumer that reads an item's kind unwraps first. The wrapper is one extra node for each attributed item, measured in the declaration workloads (ledger, step 8).

### 8. Recovery: regions, sync points and the unclosed-body rule

**Context.** The spec asked for recovery at items and statements, synchronising on `NL` tokens and braces, with at most one diagnostic per region and no synthetic token. The build needed more sync points so that a broken body does not swallow the next declaration (ledger, step 10b).

**Decision.**
- A region is one item or one statement. A failure gives the region at most one syntax diagnostic (NX0102, or NX0103 or NX0104 by their own rules), rolls the tree back to the region's `Mark` and puts one `ErrorDecl` or `ErrorStmt` over the skipped tokens. The error node runs from its first token to the last token that is not a line break; the line break that ends the region is taken and not covered.
- A malformed (`error`) token gives no syntax diagnostic of its own: its NX0101 is the one diagnostic. A region that fails at a malformed token, or at an end of file already reported, has none.
- The words that start an item are `pub fn struct enum interface impl import type const comptime @`, and `test` before a string. At the start of a line such a word counts as an item only with what its item needs after it: a name after `fn`, `type`, `struct`, `enum`, `interface`, `const`, `import` and `@`; a name or `<` after `impl`; after `pub`, one of `fn struct enum interface type const import` and a name, or a method (`static`, `read`, `edit` or `take`, then `fn` and a name); `assert` after `comptime`; a string after `test`. Otherwise it is a name that is wrong, as in `type: u8`, `const,` or `fn,` (slice 3, step 20).
- The item scan stops, past the failing token and at any depth, at `struct enum interface impl import type` and at `test` before a string (ruling 97), unless that token starts a line and is no item there. It also stops at a line break before a word that starts an item: with no brace, `(` or `[` open, the word alone is enough; with a `(` or `[` open (a line break of rule R), the word needs the shape of an item. An item that failed inside a brace of the module (an import list, or a struct literal or a match of a constant) also stops at such a line break inside any brace, with the shape of an item; inside a block of a match arm or a `catch` (a `{` after `=>`, `catch` or the `|` of a capture) only before a function-body ender. The depth is counted from the item's first token (D5).
- The statement scan stops before the line break at the block's own depth, before the block's `}` (which is not consumed), and at a function-body ender (ruling 97), under the same rule for a word at the start of a line.
- Unclosed body (ruling 95, extended in step 20): a word that ends the body gives one NX0102 and inserts nothing. Function bodies end at nine kinds, `struct enum interface impl import type fn pub @`, and at `test` before a string (`kFunctionBodyEnderKinds`). Struct, enum, interface and impl bodies end at eight kinds, `struct enum interface impl import type const comptime`, and at `test` (`kTypeBodyEnderKinds`). A brace of the module ends as a function body does, and also at a `const` or `comptime` that starts a line with the shape of an item. Where an operand is wanted (an expression, a type or a pattern), the word ends the body whatever follows it. At the start of a statement, member, field or arm, it ends the body in the middle of a line, and at the start of a line only with the shape of an item. Where a name or punctuation is wanted, only a word that starts a line with the shape of an item ends it. Outside every body, `test` before a string at the start of a line is an item where an operand is wanted.
- Assignment targets (ruling 20): a place is a name, a member or an index. A slice (a subscript with a range) is not one.
- A broken member of a struct, enum, interface or impl makes the whole declaration one `ErrorDecl`. There is no member-level recovery and no `ErrorArm`; a broken match arm fails its statement, or the constant that holds it (ruling 98).
- After an item that held a region, no line break is needed before the next item, and a bad separator after such an item or statement is silent (ruling 96). `ParseStats::silent_regions` counts those regions.

**Consequences.** Recovery is tested for termination, forward progress, at most one diagnostic per region, and an inverse check: every error node holds a malformed token, has a syntax diagnostic, or is a counted silent region (`validate_recovery`, ledger, step 10b). A fuzz of 20,000 inputs runs in four parts of 5,000 (ledger, step 10c). Recorded costs (ledger, step 10b): a `fn` after a method with a missing `}` ends the impl, so one missing brace gives two diagnostics (probe c); a valid item on the same line after a broken item can be swallowed into a silent region (probes d and o); a valid member of a broken declaration is lost. Two more limits (step 20, ruling 23): in a constant, a wrong token before the end of a line inside an open `(` (`.a => g(1 2`) leaves no line break to stop at, so a later `const` or `fn` is part of the one `ErrorDecl`; and a block after a mistyped introducer (`.a -> {`, `.a = {`, `catch |e {`) is not seen as a block, so a `const` on a later line of it ends the constant early and gives a second diagnostic. A keyword used as a name on its own line still gives more than one diagnostic in three places, with the following declarations kept: the second and later such lines of a parameter list outside every brace (the scan forgets the open `(` at the first line break, so the word alone ends a region); at the start of a match arm (`type => 2`, where an operand is wanted); and wherever else an operand is wanted (`g(a,` then `type)`). In a struct, enum, interface or impl body that is not closed, a following `const` that is no item (`const self = 1`) does not end the body, so the declarations after it are part of the one `ErrorDecl`. The limits up to the mistyped introducer are pinned by tests; the ones about keyword names are not. The `error`-token rule (no NX0102 at an `error` token, and a silent error where a keyword is required) is not stated by the reference; a note was added to the reference (ruling 7).

A `match` whose head fails inside a brace keeps its claim on the lexer. Rule R clears the claims of the module level only, so the claim takes the next `{` at that depth, which becomes a match body, where rule 5 is off, and one mistake can give several diagnostics. `nex check` on this file gives NX0102 at the line break after `match`, NX0103 at `total` and NX0102 at `+=`:

```
fn f() {
    let x = match
    if a {
        total
            .count += 1
    }
}
```

With an identifier in place of `match`, the same file gives no diagnostic.

### 9. Unbounded tree height

**Context.** Binary, postfix and `catch` chains are loops, so they build left-deep trees of any height. So does a chain of `else if`: `parse_if` reads the chain in a loop and makes each If the else branch of the one before it, so the tree is as high as the chain is long. The depth guard bounds recursion, not height (review, row 29).

**Decision.** Accepted. Every walker (the dump, the validator and the digest) is iterative with an explicit stack. The tree's copy and destruction are flat vector operations. Chains and lists of 100,000 elements are parsed, validated and digested (ledger, steps 5 and 11). The indented dump is not run on them: `parse_checked` compares the indented dump only for trees of up to 2,000 nodes and always compares the digest (ledger, step 4b; `tests/unit/parse_fixture.hpp`).

**Consequences.** Every later pass over the tree must be iterative or bounded. The depth guard is not a bound on height. Chains are checked by digest, not by a dump.

### 10. Ordering of diagnostics: O(d log d)

**Context.** Lexical and syntax diagnostics are not produced in offset order: an NX0103 is reported after the errors inside its statement, and an unterminated comment is reported after what it holds (review, row 7; `lexer.hpp`).

**Decision.** `parse` merges the two lists and sorts them stably by begin offset, with a lexical diagnostic before a syntax one at the same offset (`parser.hpp`). Scanning and parsing are linear in the text. Ordering is O(d log d) in the number d of diagnostics found. With the limit, the kept list is a heap of at most N places and ordering is O(d log N) (topic 12).

**Consequences.** The linear counters of `LexStats` and `ParseStats` do not cover the sort. The scaling gate says so (spec revision 4).

### 11. Rescanning on nested failures

**Context.** A failing region is rescanned by each enclosing region that also fails. The depth guard caps the nesting, not the rescans.

**Decision.** Accepted as measured, with no change to the recovery.
- Nested `if`/`else` with statement failures, 2,000 inner lines (step 10c): 5.89 steps per token at depth 1, 20.84 at 16, 68.19 at 64, 122.52 at 120, 247.63 at 255 and 248.96 at 1,000. The guard saturates the cost at about 249. The model is about 5 + 0.99 D steps per token, one rescan per failing level.
- At depth 256 (step 14a, 2,000 lines): match-arm blocks 125.20; mixed levels 83.83; call arguments that hold a catch block 85.51; call arguments that hold a match 84.80; `else $` at every level 247.12. Shapes with no failing level inside a failing statement cost 2.1 to 2.5.
- At depth 64 the cost does not depend on the file length: 68.19, 68.71 and 68.84 steps per token at 2,000, 8,000 and 32,000 lines (step 10c).

The bound asserted is 1.15 times (5 + 0.99 min(D, 256)), capped at 256 (step 10c). The scaling gate (step 14a) also checks the slope between consecutive sizes.

**Consequences.** The cost is linear in the file at a fixed depth, with a constant of up to about 250 steps per token at the cap. A nested failure at depth 256 ran at 1.7 MiB/s in clang-cl-release (ledger, step 19 record). Three bounds are not implemented: skipping balanced groups with a matching-bracket index, memoising failed regions, and a per-file recovery budget that degrades to one coarse region (ledger, rulings 8 and 14b).

### 12. Bounded diagnostics (D6)

**Context.** Error-dense input kept every diagnostic. The review deferred the policy until it was measured (review, row 9 and D6). Steps 14b and 14c measured it.

**Decision.** `lex` and `parse` keep the first 1,000 diagnostics in ascending offset order (`kDefaultMaxDiagnostics`) and count the rest. A diagnostic rejected on arrival is never built. The list ends with one `NX0105` note (severity `note`, the `kErrorsNotReported` constant), placed at the first diagnostic left out and stating the count. `nex check --max-errors=<n>` overrides the limit, where 0 means none, for testing and debugging. The JSON format is unchanged ([diagnostic limit](../contracts.md#diagnostic-limit)). Tokens, tree and both stats are the same at every limit. With no limit, a list longer than 65,536 keeps its spare capacity, because trimming it would hold it twice: the `$` peak was 3,498 MiB against 2,778 MiB (ledger, ruling 15). The maintainer ruled on 16 December 2026 (ledger, ruling 13).

Peak working set of one parse, clang-cl-release, MiB, median of 7 processes (ledger, step 19 record, which has the msvc and gcc rows; "before" is a build of commit 4c80afa).

| Input | Before | Limit 1,000 | No limit |
|---|---|---|---|
| error in every item, 1,000,000 | 626.7 | 207.8 | 489.2 |
| error in every statement, 1,000,000 | 628.6 | 216.8 | 491.2 |
| error in every member, 1,000,000 | 571.2 | 212.1 | 433.8 |
| unclosed bracket in every item, 1,000,000 | 735.2 | 330.9 | 598.1 |
| 10 MiB of `$` | 2,777.2 | 198.4 | 2,777.1 |

With no limit (clang-cl-release, the four error families), the parse result holds 217 to 493 live bytes per region; at 1,000,000 errors in every item it holds 321 MiB, 64% of it diagnostics. Rendering a million diagnostics takes 0.75 to 1.2 times as long as parsing them.

**Consequences.** With the limit, a million errors still use about 200 to 330 MiB, because tokens and the tree grow with the input and rolled-back arenas keep their capacity. The limit does not bound time: nested failures still rescan (topic 11). A bound on the tree's own memory for error-dense input is not decided; the ruling chose the diagnostic limit and asked for the memory measurement, which is recorded here.

### 13. Expression statements: NX0103 and `match`

**Context.** An expression statement must be a call, a call followed by `?` or `catch`, or a `match` ([statements](../language/reference.md#statements)). The words do not say what a `match` followed by another operator is.

**Decision.** A bare `match` with its arms is accepted. A `match` followed by `?`, `.len`, `[0]` or `catch`, or written in parentheses, is no longer a bare `match` and is NX0103, like `load() + 1` (ledger, step 7 rulings; pinned by `ABareMatchIsAnExpressionStatementAndNothingAfterItIs`, `tests/unit/control_flow_test.cpp`).

**Consequences.** This agrees with the registry row, the reference and ADR 0007. No document changes.

## Consequences

- Stack: at 256 levels the worst construct uses about 44% of the 1 MiB default stack on msvc-debug (a working note, topic 4, amendment).
- Not built: member-level recovery, an `ErrorArm`, a bound on the tree's memory for error-dense input, and the three rescan bounds of topic 11.
- For the maintainer to confirm: the operator stack (topic 6) and the recorded limits of topic 8.
- Not claimed: a working compiler, a semantic check, a benchmark of a compiler, or any measurement on Linux. The ledger's figures come from the presets and library builds named in each topic. The six-preset verification of plan step 15 is not part of this record.
