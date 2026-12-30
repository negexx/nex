# Evaluation: cleanup

## 1. Feature, date, commit

- **Feature:** cleanup: automatic release, order, moves, partial moves, traps, explicit `close`, the `drop` block, and unclosed written files (ADR 0021 ruling 34).
- **Date:** 29 December 2026. **Commit:** a0de373, plus the uncommitted ADRs 0035-0039.
- **Method:** read the documents, then ran the existing `clang-cl-release` `nex.exe` (`check` and `--emit=ir`) on about 35 probes.
- **Limits:** I built nothing and ran no Nex program or repository test. "IR" means I read the printed drops by hand. That `nex.exe` has no native backend available, so nothing below is at level Built or Measured.
- **Where the probes are:** `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\cleanup` (subfolders `p2`, `p3`).

## 2. Verdict

**Revise.** Automatic release is sound and should stay as it is. The two planned parts need changes before they are built:

1. The unclosed-written-file rule cannot be decided from signatures as worded, and it misses the cases that lose the most data.
2. A type that has both a `drop` block and a `File` field has no direct way to close that file and report the failure.

| Part | Verdict |
|---|---|
| Automatic release, order, moves, early exits | Keep, once the unknowns in section 3 are closed |
| Partial moves (ruling 13) | Keep and build early. No wrapper struct can close its own file without it |
| `drop` block (rulings 17, 40) | Revise: settle self access, field extraction and partly built values |
| Unclosed written files (ruling 34) | Revise: attach the duty to a type, not to "was written to" |

## 3. Gates

| Gate | Automatic release | `drop` block | Evidence |
|---|---|---|---|
| Safety | Pass | Unknown | Checked: use after close is NX0203, a view across a replacement is NX0201, a view of a temporary is NX0202. `drop` is not built |
| Cleanup exactly once | Pass on the paths probed | **Unknown** | IR, below. For `drop`, exactly-once release of the *resource* depends on the author marking it released |
| Visible cost | Pass, with a caveat | Unknown | Nothing at a closing `}` or an assignment says a release happens. The type says it, and `--emit=ir` shows it. A `drop` block may block or allocate with no sign in the signature |
| No mandatory runtime | Pass | Pass by design | ADR 0029: a small static library, no collector or scheduler |
| Frontend independence | Pass | Pass by design | `nex check` and the IR work here without LLVM |

**IR paths read by hand; all matched the reference:**
- Reverse order of bindings.
- A failing second `open`.
- A value moved on one branch, which gets a runtime flag.
- Replacement: the new value is made, then the old one dropped, then the new one stored.
- A failed replacement in a loop after a conditional move.
- A field replacement.
- An argument temporary when a later argument fails.
- A new file on each loop pass.
- `_ = a`.

**Not covered:** generic functions. `--emit=ir` stops with NX1001, so cleanup inside generic bodies has no evidence below the checker.

## 4. Answers

### Core questions

**1. Need.** Strong. Every owner needs release on `?`, `throw` and `return` (Specified, `Nex.md` "Mutation, cleanup and failure"). The first use case, a zero-copy decoder, owns almost nothing, so `drop` and ruling 34 are not needed for it. They matter for files, buffered writers and threads. (Judgment)

**2. Reading.**
- Who releases is clear: the current owner. One reverse order covers bindings, fields, elements and payloads (Specified, ADR 0026).
- Not visible: `x = new` releases the old value, and a bare `File.open("c.bin")?` opens and closes at once. Both are accepted. (Checked)

**3. Writing.**
- The common case needs no ceremony.
- Reporting a close failure on both exits is wordier, but works today (Checked, accepted):

```nex
var f = File.open("a.bin")?
work(f) catch |e| {
    _ = f.close()
    throw e
}
f.close()?
```

- Closing two files and keeping the first error took two result bindings and two `match` blocks. (Checked)

**4. Diagnostics.**
- NX0501 on an ignored `close()` is clear and suggests `_ =`.
- NX0210 on closing a field says only "a field cannot be moved out of its value" and offers no way forward.

**5. Cost.**
- A flag and a test appear even where each path is statically known, because exits share cleanup blocks. A function that opens two files and moves neither has two flags in its IR.
- An optimizer may remove them. Nothing is measured.
- Compiler complexity is real but contained: one plan and one event scanner (ADR 0024).

**6. Interaction.** This is the weakest area.
- **Wrappers cannot close their own file today** (Checked). See `field2.nex` in section 5.
- Ruling 13 fixes that for plain structs, but not for types with `drop` or for container elements.
- ADR 0036 `replace` gives `drop` types a route, only if the field is an `Option<File>`: `replace(edit file, .none)`. Every other method must then handle `.none`.
- ADR 0035 `from` cases make `file.close()?` usable in functions with their own error type, which lowers the cost of explicit close.
- `drop` is allowed "in a struct". Enums, which gain methods in ADR 0039, are not mentioned.

**7. Change.** Adding a `drop` block to a public struct removes `Copy` and field moves, so it breaks callers. The page and reference do not say this is an API change.

**8. Rejected programs.** Closing a file held in a struct, an `Option` payload or a `Buffer` element (NX0210, NX0210, NX0211; all Checked). There is no workaround today that reports the error. Letting the owner drop works but hides it.

**9. Rejection test.** See section 7.

### Feature-specific questions

**A. Can "written to and not closed" be decided one function at a time?** Not as worded.
- In the proposed API, `read` and `seek` are `edit fn`, just like `write` (`docs/proposals/api/system/files.md`). So `fn helper(edit f: File)` may read or write, and the caller cannot tell from the signature.
- The rule must therefore either report read-only helpers or miss writing helpers.
- "Passed on" is undefined: it could mean moved, or also lent.

| Program | What ruling 34 says |
|---|---|
| Direct `file.write(..)?`, no close | Error, as intended |
| Writes happen in `helper(edit file)` | Unclear |
| Written, then moved to `done(take f: File)`, which drops it | Not reported, as "passed on" |
| Written, then stored in a struct that is dropped | Not reported, as "stored" |
| Caller wrote; callee takes the file and only drops it | Callee did not write, so not reported |
| Write fails, handler does `return false` | It is a `return`, not `?` or `throw`, so it may be reported although it is a failure path |
| Written `var` replaced by another file, or `_ = file` | Not stated |
| Opened with `.truncate`, never written | Not reported, though the file was emptied |
| Written and `sync()?` succeeded, not closed | Reported, although the data was already synced |

**B. Does the rule cover the real loss?** Only a small part.
- `File` has no hidden buffer, so there is no flush for its cleanup to lose. The page's "cannot report a flush failure" (`cleanup.md`:135) fits `BufWriter`, not `File`.
- Linux `close(2)` can report earlier write errors, notably on NFS and with disk quotas, and success does not mean the data is on disk (checked, man7.org).
- Microsoft's `CloseHandle` page says nothing about reporting deferred write errors (checked).
- The large loss is an unfinished `BufWriter`. Its must-finish rule is only in the proposal; no ADR decides it.

**C. Is `drop` plus `close` exactly once?** The block runs once, but the compiler does not check the release.
- In the proposal's guard, `active = false` comes before `unregister_checked(id)?`. Reversing those two lines releases twice on the error path, and nothing would report it.
- Assigning a field inside a `take fn` is accepted today, so the marking pattern is at least expressible. (Checked)

**D. What happens at a trap?**
- No cleanup runs, and the process ends (Specified, reference "Cleanup order", ADR 0029). A trap inside `drop` therefore cannot unwind into a second failure.
- Still open in ADR 0021: how "always runs, exactly once" reads with a trap and with a partly built value. Suggested wording: "exactly once for every fully built value, unless the process traps". The ownership proposal already recommends skipping the hook for a partly built struct.

## 5. Surprising results, with source

**A struct cannot close its own file.** Rejected, NX0210 at `file.close()?`. `self.file.close()?` gives the same.

```nex
import std.fs.{File, IoError}

struct Log {
    file: File,
    lines: usize,

    take fn finish() throws(IoError) {
        file.close()?
    }
}
```

The reference's grammar example (`struct File: Closable`, about line 3508) has this same shape, `handle.close()?` on a field. If `Handle` is not `Copy`, today's checker would reject it too. (Judgment; I did not run that example.)

**An `Option` does not help.** Rejected, NX0210 at `f`.

```nex
struct Log {
    file: Option<File>,
    take fn close() throws(IoError) {
        match file {
            .some(f) => { f.close()? }
            .none => { }
        }
    }
}
```

**A file given to a writer and then hidden in a generic is accepted.** Ruling 34 would still not report it, as the file is passed on and then stored. `work` stands in for writing, since `File` has no `write` yet.

```nex
fn work(edit f: File) throws(IoError) { }
struct Holder<T> { value: T }
fn stash<T>(take t: T) { let h = Holder { value: t } }
fn save() throws(IoError) {
    var f = File.open("a")?
    work(f)?
    stash(f)
}
```

For comparison, `drops(f.close())` with `fn drops<T>(take t: T) { }` **is** rejected, NX0501. The checker already tracks an unmet duty through generics, but only for `Result`.

**Partly built structs follow the unaccepted recommendation.** With fields declared `a, b, c`, this drops `a` then `b` when `c` fails: reverse actual initialization order (IR). `cleanup.md`:121 says no accepted record decides this.

```nex
struct Three { a: File, b: File, c: File }
fn build() -> Three throws(IoError) {
    return Three {
        b: File.open("b.bin")?,
        a: File.open("a.bin")?,
        c: File.open("c.bin")?,
    }
}
```

**`drop` is an ordinary name today.** A field, a method and a function called `drop` are all accepted, including `g.drop()`. The block itself is NX0102, as documented. The proposal's contextual word would keep such programs valid; reserving `drop` would break them.

**Documentation problems found:**
- `cleanup.md`:10 says "nothing runs today". The reference and `file.md` say `nex build` compiles `File` programs for Windows.
- `cleanup.md`:10 and the Core rule in the reference say cleanup never makes a program rejected. Ruling 34 would.
- The example under "Unclosed written files" calls `write_header(file)`. If that function changes the file, ruling 1 requires `write_header(edit file)`. It also relies on a helper, the exact case ruling 34 leaves unclear. A direct `file.write(data)?` would be better.
- The reference still marks replacement and part order as Draft; ADR 0026 (accepted) decides the part order and a reassigned `var`'s place in the order.

## 6. Scores

Scores are Judgment. Cost is left out because nothing is measured (2 of 13 points unknown, within the limit).

| Criterion | Weight | Cleanup as a whole | Unclosed-file rule alone |
|---|---|---|---|
| Need | 3 | 4 | 3 |
| Clarity for the reader | 3 | 3 | 2 |
| Cost | 2 | unknown | unknown |
| Interaction | 2 | 2 | 2 |
| Ease of use and diagnostics | 2 | 3 | 2 |
| Expressiveness | 1 | 2 | 3 |
| **Total** (over 11) | | **3.0** | **2.4** |

## 7. Alternatives compared

**For cleanup in general**

| Alternative | Comparison |
|---|---|
| Manual close or `defer` | Fails when ownership moves: the scheduled close stays behind. The proposal's case against `defer` holds |
| Rust `Drop` | Same model. `File` ignores close errors on drop and points to `sync_all` (checked, std docs). Nex's consuming `close` is better here |
| Swift `~Copyable` with `deinit` | Closest to `drop`. It has `discard self`, which ends a value without running `deinit`, in a consuming method. Every path must then discard or consume (checked, SE-0390). It gives compiler help where ruling 40 relies on a marker field |
| C++ destructors | Same shape; no static check of use after move (not checked) |

**For unclosed files**

| Alternative | Strength | Weakness |
|---|---|---|
| Do nothing | Simplest; Rust's position for both `File` and `BufWriter` (checked) | Silent loss, worst for `BufWriter` |
| Ruling 34 as written | No new syntax | Gaps in question A; special to one type |
| Every `File` must be closed | Easy to predict | Noise for read-only use |
| Separate read and write file types | "Written to" becomes a fact of the type, visible through helpers | Gives up one `File` type and a run-time mode |
| **A type-level duty** ("must be consumed on a normal exit") | One rule for `BufWriter`, thread handles, transactions and a write file. Matches the NX0501 path rule | New declaration; spreads to containing types; generics need it in `Discard` |
| Full linear types, as in Austral | Strongest | Handles must be threaded through calls (checked, austral-lang.org) |

**Recommended change.** Replace write detection with a duty declared on the type:
- A value with the duty may not reach automatic release on a path that leaves normally. It must be moved, returned, consumed by a `take fn`, or discarded with `_ =`.
- Exits by `?` and `throw` stay exempt, as NX0501 already works.
- Extend ruling 24's `Discard` to exclude these types, which closes the generic gap.
- Apply it first to `BufWriter` and the thread handle. Both proposals already say "on every normal path".
- For `File`, either split off a write type or drop the rule.

## 8. Top risks and the rejection test

**Risks**
1. Ruling 34 ships with gaps, and people trust it. A helper or a wrapper silences it.
2. A `drop` type that owns a `File` cannot report close errors without `Option` and `replace`, so authors let `drop` swallow them.
3. The mark-as-released convention is forgotten on an error path, giving a double release in foreign-handle code.
4. Cleanup order in generic code is specified but has no IR evidence yet.

**Stated bars**
- *Automatic release:* redesign if any accepted program leaks or releases twice in the interpreter or in native code.
- *`drop`:* add a `discard self` form if, in the first ten resource types written, more than two need a field only to mark release, or one double release gets through review.
- *Unclosed files:* remove the rule if, in real file-writing code, more than a third of reports are answered with `_ = file.close()`, or if more than a third of seeded missing closes go unreported.

## 9. Open questions for the owner

1. Should the duty to finish belong to a type (`BufWriter`, thread handle, a write file) instead of being inferred from writes to a `File`?
2. If ruling 34 stays: does lending with `edit` count as writing, as "passed on", or neither? What about `return` from an error handler, replacement, and `_ = file`?
3. Is one `File` type worth more than knowing from the type that a file is written?
4. May a `take fn` on a type with `drop` move a field out if it gives up the hook, as Swift's `discard self` does, or is `Option` plus `replace` the intended pattern?
5. May the `drop` block change `self`? The proposal's guard does; ADR 0021 does not say.
6. Accept two readings: the hook is skipped for partly built values, and those clean up in reverse actual initialization order, as the compiler already does?
7. May an enum have a `drop` block, now that enums get methods?
8. Should ruling 13 (field moves) be scheduled before any library type that wraps a `File`?
