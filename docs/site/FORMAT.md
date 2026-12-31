# Reference source format

One file per type or topic in `src/`, built by `python -I docs/site/build.py`. Validate one file with
`python -I docs/site/build.py --check docs/site/src/<file>.md`.

## A page

````markdown
---
title: View<T>
module: Views
status: partly
summary: A shared, read-only range of elements that another value owns.
order: 10
---
Two to five paragraphs: what it is, when to use it, how it relates to other types.

## Guarantees
Any `## Heading` without `{...}` is a prose section: layout, borrowing rules, choosing, costs.

## get {status=checks group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when `i` is past the end. More sentences on behaviour.

### Parameters
- `i`: zero-based position.

### Returns
What comes back in each case.

### Traps
Or `### Errors`. Leave the heading out when neither can happen, and say so in the description.

### Cost
Time, allocation, what is copied, what loan the result holds.

### Example
```nex check
fn main() {
    let a: [u8; 3] = [1, 2, 3]
    let x = a[..].get(9)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `slice::get(i).copied()` | `i < s.size() ? std::optional(s[i]) : std::nullopt` | One sentence |
````

- `module` is one of: Language, Primitive types, Core, Views, Collections, Allocation, Text, Numbers and time, Files and threads.
- `status` is `checks`, `partly`, `decided`, `proposed` or `later`, on the page and on every member.
- A member heading is `## name {status=... group="..."}`. A signature starting `fn`, `edit fn`, `take fn` or `static fn` fills the Receiver column.
- The first sentence after the signature is the member's line in the table. It must stand alone.

## Code blocks

- ` ```nex check `: a complete program that `nex check` accepts with no output. The build runs it.
- ` ```nex fails=NX0201 `: a complete program it rejects with that code. The page shows the real diagnostic. No hidden lines.
- ` ```nex `: proposed code, not run. The page says it is not checked.
- In a `check` block, a line starting `# ` is compiled but not shown (declarations the reader does not need).

## What `nex check` knows today

Only these, from `compiler/names/builtins.cpp`; anything else is at best `decided` or `proposed`:
`bool`, the integer and float types, `void`, `str` (`len`, `bytes()`), `String` (no members), `View<T>` (`len`, `get`),
`ViewMut<T>` (`len`), `Vec<T>` (`new`, `new_in`, `allocator`, `len`, `get`, `clear`, `reserve`, `push_reserved`, `push`,
`insert`, `remove`, `extend`, `pop`, `clone`), `Allocator` (`heap`),
`[T; n]` (`len`, `get`), `Option`, `Result`, `AllocError`, `print`, `assert`, `expect.equal`, `expect.error`,
`std.fs.{File, IoError}` (`File.open`, `close`), indexing and range forms.

## Truth and voice

- Every behaviour statement comes from `docs/reference.md`, `docs/proposals/`, `Nex.md` or an accepted ADR. Where they are silent, say it is not specified. Never invent a method, rule, cost or measurement.
- Plain, short sentences in the present tense. No marketing words, no "simply", "powerful", "seamless", "robust". No rhetorical set-ups.
