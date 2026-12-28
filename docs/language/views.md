# Views: API and borrowing rules

**For slice 12, see the [View and ViewMut draft](../specs/2026-12-27-slice-12-views.md).** It proposes a smaller API, adds overlapping copies and separates the library work from the changes to named and returned writable parts explored here.

**Proposal for discussion. Nothing here is implemented, except the cuts of decisions 32 and 36 named below ([ADR 0022](../decisions/0022-view-cuts.md)).** The owner has decided two points, recorded in [ADR 0021](../decisions/0021-feature-audit-rulings.md) (accepted): a `ViewMut` can be lent as a `View`, and `let p = items[i]` borrows a non-`Copy` element ([decisions 20 and 21](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). It also cut `take` on a view and structs that hold views but stay local (decision 32), made named constant arrays static data and rejected a `ViewMut` parameter without `edit` at the signature (decision 36). The rest is not accepted. A view borrows a contiguous range of elements that something else owns. Forming one copies no element and allocates nothing. The existing rules are in [views and origins](reference.md#views-and-origins).

| Type | Access | Copyable | Typical owner |
|---|---|---|---|
| `View<T>` | Read, shared | Yes, even when `T` is not | Arrays, `Buffer<T>`, literals |
| `ViewMut<T>` | Read and write, exclusive | No | A mutable array or `Buffer<T>` |
| `str` | Read, UTF-8 text | Yes | `String`, literals |

The parameter mode decides how a call borrows. `fn inspect(v: View<u8>)` reads and `fn modify(edit v: ViewMut<u8>)` writes, and the call shows it: `inspect(w)`, `modify(edit w)`. A method receiver takes no marker. A `ViewMut` parameter without `edit` is rejected at the signature (decision 36). A `View` or `str` never grants writing. Ordinary assignment keeps its meaning: `let next = w` moves a `ViewMut` and copies a `View`.

## API

One way per job.

```text
View<T>
    len: usize
    v[i]                               element. Reading it by value needs T: Copy. Traps when i >= len
    v[a..b], v[a..], v[..b], v[..]     -> View<T>. Traps unless a <= b <= len
    fn get(i: usize) -> Option<T>      T is Copy. Never traps
    fn prefix(n: usize) -> Option<View<T>> from self              new. .none when n > len
    fn slice(start: usize, end: usize) -> Option<View<T>> from self
                                       new. .none unless start <= end <= len
    fn find(value: T) -> Option<usize>                            new
    fn equals(other: View<T>) -> bool                             new
    fn lower_bound(value: T) -> usize                             new. T is Ordered

ViewMut<T>
    len: usize
    w[i],  w[i] = x                    Traps when i >= len
    w[a..b], w[a..], w[..b], w[..]     a part, see "Parts of a ViewMut"
    edit fn swap(i: usize, j: usize)   new. No Copy bound. Equal indexes do nothing
    edit fn copy_from(src: View<T>)    new. T is Copy. Traps before writing when the lengths differ
    edit fn fill(value: T)             new. T is Copy
    edit fn sort()                     new. T is Ordered. In place, unstable
```

- The read operations of `View<T>` work on a `ViewMut<T>` through a [shared reborrow](#reading-through-a-viewmut).
- Indexes and lengths are `usize`, and a part starts again at index 0.
- `prefix(0)` and `slice(len, len)` succeed with an empty view. Neither ever shortens a request to fit.
- To exchange an element that owns resources, use the `replace(place, value)` of the allocation proposal: `replace(edit w[i], value)`.
- A non-`Copy` element is lent in place, as in `inspect(files[i])`. It cannot be moved out by index. `let p = v[i]` borrows it, and `let edit p` borrows it for changes; a `Copy` element is copied.
- The search operations need a constraint that permits `==`, which the collections design calls `Key`.

**Left out on purpose.** `suffix`, `window`, `first`, `last` and `is_empty` repeat `v[a..]`, `slice`, `get` and `len`. `as_view` is an annotation, `let s: View<u8> = w`. `try_copy_from` is a length test before `copy_from`. There is no checked writable range: test the bounds, then write `w[a..b]`. `copy_within`, `reverse` and rotation wait for a use.

## Reading through a ViewMut

Decided, but today the checker rejects it (NX0401).

```text
fn total(data: View<u32>) -> u32 { ... }

fn work(edit w: ViewMut<u32>) {
    let a = total(w)          // proposed: accepted
    let b = total(w[1..])     // proposed: accepted, a part is lent for reading
    w[0] = a + b              // both reads ended with their calls
}
```

A `ViewMut`, or a part of one, converts wherever a `View<T>` is expected. While the result is live the `ViewMut` can be read but not written. The result never turns back into a `ViewMut`.

```text
let s: View<u8> = w
let other = s
inspect(s)
w[0] = 1              // rejected: the copy still reads this storage
inspect(other)
```

## Parts of a ViewMut

Today a part can only be an `edit` argument or an immediate element access.

```text
let part = w[a..b]                  // proposed: a named exclusive part
let whole = w[..]                   // proposed: the whole range, w resumes afterwards
let text: View<u8> = w[a..b]        // proposed: a shared part
```

On an array or a `Buffer`, `owner[a..b]` stays a `View` unless a `ViewMut` is expected. A later use never changes the type of an earlier binding.

- While an exclusive part is live, its parent can be neither read nor written, `w.len` included. At first this covers the whole owner. Different named fields of one struct do not conflict within a function (decision 19).
- Protection is inherited. Losing an intermediate name releases nothing:

```text
let child = w[1..]
let grandchild = child[1..]
w[2] = 1                // rejected, even if child is never named again
inspect(grandchild)
```

- A loan ends at the last possible use on each path. A copied view, a returned part, a success payload or a local holder extends it. A copied integer does not. A loop can keep it live.

### Returning a part

```text
fn body(edit p: ViewMut<u8>) -> ViewMut<u8> from p {
    return p[4..]       // proposed: accepted. Traps when p.len < 4
}
```

The caller's `ViewMut` is suspended until the result is done. `return p` stays rejected (NX0211): writing `p[..]` makes the reborrow visible. An exclusive result needs an `edit` origin, and nothing owned by a local, a temporary or a `take` parameter can be returned. With several eligible parameters, `from` names one. The origin follows the value through `Option`, `Result`, `?`, `catch` and `match`.

## Order of evaluation

A receiver and arguments are evaluated once, left to right. An `edit` place is reserved as soon as it is evaluated, so later arguments may read it but not edit, clear or move it. Exclusive access begins at the call.

```text
w.swap(0, w.len - 1)    // accepted: len is read before the edit begins. Still traps on an empty view
copy(edit w, w[..])     // rejected: one argument writes what the other reads
```

## Splitting, later

`split_at(mid)` lends `[0, mid)` and `[mid, len)` together, both writable from a `ViewMut` and both readable from a `View`. It traps unless `mid <= len`, and the parent stays protected until both parts are done. It waits for a way to return two borrowed results. Until then two writable parts cannot exist at once, not even as two arguments of one call (NX0204).

## Structs that hold views

No struct holds a view (decision 32, NX0208). A parser object with methods cannot be written. Returnable view structs need their own design, with origins on types, and wait for a second real workload.

```text
struct Parser { input: View<u8>, pos: usize }    // rejected (NX0208) at the field

fn next(input: View<u8>, edit pos: usize) { ... }   // works today
```

## Cost

A view is a pointer and a length, 16 bytes on 64-bit targets, with no capacity, allocator, counter or lifetime tag. Safe reborrows add nothing at run time. They do cost checking time, and the checker rejects some safe programs it cannot prove.

Bounds checks remain unless proved redundant. A removed check must keep the same failure: `data[8..16][2]` still fails on 11 elements although `data[10]` would succeed. The compiler may promise LLVM that memory is unshared only where the checker proved it.

## Effect on existing work

| Change | Affects |
|---|---|
| `ViewMut` read as `View` | Programs rejected today (NX0401) become legal |
| Named and returned parts | A ruling in [ADR 0017](../decisions/0017-slice-8-rulings.md) (NX0207), which the owner must approve |
| Loans on parts and returns | Needs loans on parts. The checker follows returned views, but only whole owners |

The reference, the diagnostic cases and the checker change together. Build in this order, each step with its rejection cases:

1. Whole-owner conflicts and result origins across modules.
2. Shared reborrows: consecutive reads and edits, live copies, early exits, loop back edges.
3. Exclusive parts: parent suspension, parts of parts, temporary and local returns, use after a move.
4. Splitting: empty halves, out-of-bounds points, cleanup of replaced elements exactly once.

## Limits that remain

- A returned view comes from one parameter. "Either of these two" cannot be written.
- A view cannot be an element of a collection or a generic type argument.

## Sources

The borrowing rules, the evaluation order and the test order come from the Codex design `nex-views.md`, written against commit `24a18c4`. Its companion benchmarks compare hand-written LLVM IR with Rust and C++. They test code generation choices, not these rules, and no Nex compiler took part.
