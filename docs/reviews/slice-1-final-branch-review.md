# Slice 1 final branch review

**Recommendation — Hold the merge.** The corpus expectations are consistent, but the ownership rules still have soundness holes that should be resolved before they become implementation requirements.

| Review scope | Details |
|---|---|
| Date | 13 December 2026 |
| Branch | `ultraflow/slice-1` |
| Reviewed commit | `c710b19571a8d91580050b0a516f123d48a5f97c` |
| Merge base with `main` | `f4865567dc0cca52b9ae5bce56083777a79f2d24` |
| Scope | 256 changed files, reviewed by path group against the [six acceptance criteria](../specs/2026-12-12-nex-master-plan.md#L64) and [project constraints](../../.claude/CLAUDE.md) |
| Findings | [5 blockers](#blockers), [6 major](#major), [11 minor](#minor) |

The starting directory was on `main`, so the review used the existing `.claude/worktrees/slice-1` worktree. The review was read-only. Line numbers refer to the reviewed commit. The examples below illustrate implications of the written rules. No Nex compiler exists.

## Blockers

### 1. `catch` can conceal the actual origin of a returned view

[reference.md:1469](../language/reference.md#L1469), lines 1414 and 1728.

The origin rule assigns `x catch fallback` the origin of `x`. The fallback rule requires a compatible type but never rejects a fallback borrowing a different owner.

```nex
fn choose(a: View<u8>, b: View<u8>) -> View<u8> from a {
    return payload(a) catch b
}

fn example(edit packet: Buffer<u8>) {
    let v = choose([], packet)
    packet.clear()
    print(v[0])
}
```

The empty input forces the fallback. The declared origin points to static data, while the returned view actually reads `packet`. The caller can invalidate it.

Require a fallback to have the same origin or static storage, or track both possible origins and reject the incompatible return.

### 2. Explicit `Result` permits untracked error-side views

[reference.md:1286](../language/reference.md#L1286), lines 1400, 1469 and 1583.

The prohibition on borrowed error types applies to `throws(E)`. Explicit `Result<T, E>` is exempt from the general enum-payload restriction, but its origin rules cover only the success payload. The reference additionally assumes `.err` holds no view.

```nex
fn leak() -> Result<u8, View<u8>> {
    let local: [u8; 1] = [42]
    let r: Result<u8, View<u8>> = .err(local[..])
    let value = r?
    return .ok(value)
}
```

Propagation has an identical error type and implicitly returns the borrowed error. The stated success-origin checks cannot establish its lifetime.

Apply the error-side prohibition recursively to explicit `Result` types too, including propagation.

### 3. Later arguments can invalidate an already evaluated edit place

[reference.md:943](../language/reference.md#L943), lines 797 and 1194.

Arguments evaluate left to right, but exclusive access begins only after all arguments have been evaluated. No reservation protects an earlier edit place against a nested operation in a later argument.

```nex
fn write(edit cell: u8, ignored: usize) {
    cell = 1
}

fn empty(edit p: Buffer<u8>) -> usize {
    p.clear()
    return 0
}

fn example(edit p: Buffer<u8>) {
    write(p[0], empty(p))
}
```

For an initially nonempty buffer, the first argument identifies a valid element. The nested call then invalidates it before `write` receives access. A nested reserve could also relocate the allocation.

Protect evaluated edit places against invalidation while preserving the intended acceptance of `resize(p, p.len)`.

### 4. A read-only `ViewMut` parameter can grant exclusive access

[reference.md:726](../language/reference.md#L726), lines 720, 943–956 and 1557.

The reference permits a `ViewMut` binding **of any kind** to be passed to an edit parameter. It also permits two read arguments sharing one binding.

```nex
fn write(edit a: ViewMut<u8>, edit b: ViewMut<u8>) {
    a[0] = 1
    b[0] = 2
}

fn relay(a: ViewMut<u8>, b: ViewMut<u8>) {
    write(a, b)
}

fn example(edit packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
    relay(w, w)
}
```

The outer call is read/read. Inside `relay`, `a` and `b` have different root bindings, and the unrestricted reborrow rule permits both edit arguments. They alias the same storage.

A read parameter must never grant mutable reborrowing authority. The mutable-place rule also needs an explicit exclusion for elements reached through a mutable binding of shared `View<T>`.

### 5. Consuming a stored non-`Copy` result leaves its move state undefined

[reference.md:785](../language/reference.md#L785), lines 795, 801, 1583 and 1681.

The exhaustive transfer-site list omits the operand of `?` and explicit discard. Yet `?` extracts owning payloads and `_ =` explicitly destroys them.

```nex
import std.fs.{File, IoError}

fn example() throws(IoError) {
    let r = File.open("records.bin")
    let a = r?
    let b = r?
    a.close()?
    b.close()?
}
```

There is no stated transition marking `r` moved after the first extraction. The same issue arises with `_ = r` followed by `let a = r?`.

Define consuming behavior for non-`Copy` result extraction and discard, including rejection of extraction from borrowed results and cancellation of the old cleanup.

## Major

### 6. The same-call ownership table contradicts `Copy` semantics

[reference.md:947](../language/reference.md#L947), lines 722, 753 and 797.

```nex
fn pair(take a: u32, b: u32) { }

fn example(n: u32) {
    pair(n, n)
}
```

The `Copy` rules preserve `n`. The argument table unconditionally assigns NX0203 to a `take` followed by any mention of the root. Both outcomes are specified for this program.

Restrict the move-related rows to genuinely consuming, non-`Copy` arguments.

### 7. Origin rules disagree about signatures with no eligible origin

[reference.md:1384](../language/reference.md#L1384), lines 1291–1294 and 1430.

```nex
fn make() -> ViewMut<u8> {
    var bytes: [u8; 1] = [0]
    return bytes
}
```

Rule 4 requires an edit origin. Rule 7 categorically accepts a signature with zero eligible parameters and reports NX0202 at the return. The signature-error suppression rule makes this distinction observable.

A related contradiction occurs at line 1145, where an eligible receiver supposedly removes the need for a clause even when a method has another eligible parameter. Line 1318 requires one in that situation.

Specify which rule takes precedence.

### 8. `corpus_lint` accepts symbolic links at the case boundary

[corpus_lint.cpp:294](../../tests/conformance/tools/corpus_lint.cpp#L294), lines 253, 304 and 594. [Contract:34](../contracts/conformance-corpus.md#L34).

The nested directory walker rejects symlinks. `load_case` uses `is_directory` and `is_regular_file` directly, which follow symlinks.

For example, `pass/alias.nex` pointing to an otherwise valid `.nex` file is accepted and counted. A symlinked case directory can likewise cause files outside the corpus to be scanned.

Check the entry's own status before following it. There is no fixture covering this boundary.

### 9. An interrupted read can be accepted as a complete input

[corpus_lint.cpp:200–210](../../tests/conformance/tools/corpus_lint.cpp#L200-L210). [Contract:86](../contracts/conformance-corpus.md#L86).

`read_file` checks only whether opening succeeded. It subsequently reads through `istreambuf_iterator` without establishing successful completion.

I checked the installed MSVC 14.51 file-buffer implementation. Its character-reading path can return the EOF sentinel for a failed underlying read.

An I/O error after two valid header lines can therefore leave a truncated pass case that the checker accepts. The contract requires an unreadable input to fail on stderr.

### 10. Directory-case paths are not portable across the supported targets

[corpus_lint.cpp:238](../../tests/conformance/tools/corpus_lint.cpp#L238), lines 391–416, 467 and 573. [Contract:39–59](../contracts/conformance-corpus.md#L39-L59).

Two valid path forms fail.

- `//! expect: NX0201 src/my file.nex:3` is split into three words and rejected as `bad-expect`.
- `//! expect: NX0201 src/café.nex:3` uses UTF-8 bytes in the header. MSVC `generic_string()` converts through the filesystem code page, so on Windows with a non-UTF-8 code page it can produce different bytes or fail conversion.

I verified the latter conversion path in the installed MSVC filesystem header. It also affects deterministic byte ordering.

The contract imposes no ASCII-only or whitespace-free filename restriction.

### 11. The ambiguity acceptance checkbox overstates ADR coverage

[Master plan:71](../specs/2026-12-12-nex-master-plan.md#L71), [progress ledger:40](../plans/slice-1-language-reference.progress.md#L40), [ADR 0007:28–35](../decisions/0007-grammar-judgment-calls.md#L28-L35).

The ledger records substantive ownership decisions that no accepted ADR records, including the prohibition on generic view arguments, the view-bearing edit-parameter restriction and the timing of exclusive access.

For example, `id(input[..])` is rejected with NX0602 exclusively because of the ruling at [reference line 2139](../language/reference.md#L2139). Neither ADR 0006 nor 0007 records that decision. The master plan explicitly requires ambiguities to be recorded as ADRs.

## Minor

### 12. Accepted grammar examples contain forbidden expression statements

[reference.md:2783](../language/reference.md#L2783), lines 2744 and 2879.

```nex
match x catch { 0 } {
    .a => 1
}
```

The fallback block contains a bare literal statement, which the expression-statement restriction rejects with NX0103. The suggested correction `(x catch { 0 }) + 1` retains the same defect. [ADR 0005](../decisions/0005-statement-continuation.md#verification) also uses this example for future verification.

### 13. The generic-closing newline rule contradicts bracket suppression

[reference.md:2432](../language/reference.md#L2432), lines 2437 and 2706.

```nex
fn f(x: View<u8
>) { }
```

The innermost open bracket is `(`, so rule 2 suppresses the newline. The type production consequently accepts the declaration, while the prose categorically forbids a closing `>` on its own line.

### 14. Feature status and exclusions are inconsistent

[reference.md:2889](../language/reference.md#L2889), lines 2519 and 2950. [features.md:67](../language/features.md#L67) and [140–141](../language/features.md#L140-L141).

- The reference says list patterns have no documented spelling. The catalogue explicitly gives `[first, ..rest]`.
- The exclusion list calls `comptime if` Later. The catalogue labels it Prototype.
- The catalogue commits to compile-time assertions with messages. The sole production rejects `comptime assert(true, "ok")`, and the exclusion has no corresponding ADR decision.

Raw multiline strings have a separately documented exception in ADR 0007, so I have not counted that known discrepancy again.

### 15. Two coverage headers overstate coverage of the `display_code` example

[display_code_non_exhaustive.nex:2](../../tests/conformance/fail/display_code_non_exhaustive.nex#L2), [user_id_where_order_id_expected.nex:2](../../tests/conformance/fail/user_id_where_order_id_expected.nex#L2), [coverage.txt:14](../../tests/conformance/coverage.txt#L14).

Both claim `ex.display-code`. The first deliberately omits an arm. The second contains neither `Lookup` nor `display_code`.

The checker reports three covering programs. Removing the [actual exhaustive example](../../tests/conformance/pass/lookup_display_code.nex) would still leave the manifest entry covered.

### 16. The failing-call ownership test exercises only the successful continuation

[use_after_try_push.nex:10–11](../../tests/conformance/fail/use_after_try_push.nex#L10-L11), [coverage.txt:79](../../tests/conformance/coverage.txt#L79).

```nex
files.try_push(file)?
touch(file)
```

The expected NX0203 on line 11 is correct. However, `?` exits on failure, so this test cannot distinguish consumption on success alone from consumption on both outcomes.

A raw-result match with `touch(file)` in the `.err(_)` arm would exercise the missing distinction.

### 17. The incremental generic example cannot expose stale output

[rev1/src/pick.nex:2](../../tests/conformance/pass/row7_generic_body_change/rev1/src/pick.nex#L2), [rev2/src/pick.nex:2](../../tests/conformance/pass/row7_generic_body_change/rev2/src/pick.nex#L2).

Both revisions compute the maximum. With the provided inputs `3` and `9`, both would print `9`. Reusing the stale specialization therefore produces the same observable result as a clean rebuild.

The future runner would need independent rebuild instrumentation to detect the stale instance. A behavior-changing revision would provide an additional direct check.

### 18. Problem ordering violates the file-order contract

[corpus_lint.cpp:545–563](../../tests/conformance/tools/corpus_lint.cpp#L545-L563), [contract:88](../contracts/conformance-corpus.md#L88).

For a directory case with a malformed `expect:` in `src/a.nex` and a late header in `src/b.nex`, `check_case` prints the `b.nex` problem before validating the `a.nex` expectation.

The contract requires diagnostics in byte-wise relative-file order. No fixture combines those two errors.

### 19. The test requires a writable source checkout

[corpus_lint_test.cpp:148–149](../../tests/conformance/tools/corpus_lint_test.cpp#L148-L149).

The test creates `tools/fixtures/layout-cases/pass/empty` in the source tree and leaves it there. A fresh read-only checkout cannot run the test successfully even when its build directory is writable.

The empty-case test needs writable scratch storage separate from tracked fixtures.

### 20. The documented MSVC test commands omit required library hardening

[README.md:24](../../tests/conformance/README.md#L24) and [31](../../tests/conformance/README.md#L31), [cpp-style.md:219–223](../contracts/cpp-style.md#L219-L223).

Both `/MD` commands omit `/D_MSVC_STL_HARDENING=1`. The installed MSVC 14.51 `yvals.h` defaults that macro to zero.

Running the documented test commands therefore omits the hardening that the contract says test builds enable.

### 21. Project memory still describes the repository as documentation-only

[.claude/CLAUDE.md:28](../../.claude/CLAUDE.md#L28).

The branch contains a standalone C++ checker, its test and 30 fixture directories. The statement is now false. The root CMake project remains future work.

### 22. The ledger attributes verification to a review it says did not run

[Progress ledger:68–72](../plans/slice-1-language-reference.progress.md#L68-L72).

Line 68 records that the final reviewer invocation produced no review output. Line 72 nevertheless credits the branch reviewer with matching all ten program blocks. I independently confirmed those mappings, but the recorded attribution is unsupported by the ledger itself.

## Verification summary

| Check | Result |
|---|---|
| All 31 pass and 49 fail expectations | No incorrect verdict, diagnostic code, reported line or independent second error found |
| Manifest and registry | All 80 IDs covered, all expected codes registered |
| [Prediction notes](slice-1-corpus-prediction.md) | All 80 second-round entries match their headers |
| [Nex.md](../../Nex.md) program examples | All ten present |
| Formal grammar | 115 unique productions, no undefined productions or left-recursive cycles found |
| Existing `corpus_lint` executable | Real corpus and all 30 fixture directories produced expected outcomes |
| `clang-format --dry-run --Werror` | Clean |
| `.claude/CLAUDE.md` | 63 lines |
| Compiler and benchmark claims | No unsupported Nex compiler or performance-result claim found |

Three broken links remain in [docs/backlog.md:8](../backlog.md#L8) and [26](../backlog.md#L26), all pointing to `../architecture.md` instead of `architecture.md`. I verified that all three predate the branch and excluded them from the findings count.

I used the existing checker executable without rebuilding it. I did not run the test executable because of its source-directory creation. No Nex compiler was used, and the worktree remained clean during the review.

Findings: 5 blocker, 6 major, 11 minor
