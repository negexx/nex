# Less friction for ADR 0043 and ADR 0045

**Verdict**
- **0043: amend it.** Allow `let` closures that only read, and allow a function-typed parameter inside a closure literal. Keep the bans on returned closures and lazy iterator pipelines.
- **0045: change it before accepting it.** Allow owned data and fixed arrays of borrowed values in a view struct, with one new rule: a view of the struct's own storage never leaves it. Keep one origin set per value, and defer `Buffer<Header>`.

**What this rests on**
- I reasoned from the text. None of this syntax is implemented, so no checker has seen the Nex examples or the wording.
- I ran 11 small probes of today's equivalents with the existing `nex check`. Ten gave a usable result; one (`a6`) was a syntax error of mine. They are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\sol-borrow`.
- Both changes need an independent adversarial review. The 0045 one matters most, because it reopens the area of finding A1.
- The repository is unedited and nothing was built.

---

## ADR 0043

### Replacement wording

**Replace "Where":**
> **Where.** A function type is written only as the type of a parameter, or of a `let` that binds a closure literal. A closure literal is written only as the argument for a function-typed parameter, or as the initializer of a `let`. A top-level, non-generic function may be passed by name as such an argument. The result of a function type contains no view (NX0208). The parameters of a function type have modes and follow the rules of function parameters.

**Add after it:**
> **Bound closures.** `let f = (x: u32) => x + 1` binds a closure. Its parameter types are written, or the binding has a function type. A block body needs the function type. Its captures are reads only: a capture list is rejected.
>
> The binding holds a read loan of each captured local, and of everything that local holds, from the literal to the last use of `f`. A conflicting access is NX0201, as for a view binding.
>
> `f` may only be called, passed to a function-typed parameter of any mode (without a mark, like a named function), or read inside another closure literal, which then holds the same loans. It is not assigned, copied to another name, returned, stored or passed to a type parameter.

**Replace "Using such a parameter":**
> **Using such a parameter.** It may only be called, or passed on to another function-typed parameter: not stored, returned, assigned, replaced or passed to a type parameter. A call is a use in its mode: a read, an exclusive edit or a move. In a call of `op`, `op` counts as the first argument. A `take op` may only be called or passed to a `take` parameter, once in total. An `edit op` may only be passed to an `edit` parameter. A read `op` may be passed to a read parameter.
>
> Inside a closure literal the same uses are captures: a read `op` needs no mark, an `edit op` is captured only as `[edit op]`, and a `take op` only as `[take op]`.
>
> A closure literal has one type for each set of type arguments and function values that it uses, not for each instance of the function around it. A recursion that wraps its own closure at each level reaches the instance limit (NX0605).

**In "Captures are loans"**, after "until the call returns", add: "(for a bound closure, until its last use)".

**Replace "Threads":**
> **Threads.** A function that runs a closure on another thread, scoped or not, accepts only a closure literal or a named function. The literal uses no function-typed parameter and no bound closure. For a thread that can outlive the call, its captures are all `take` and hold no loan.

**In Consequences:**
- Replace the first bullet with: "`let add = x => x + 1` is rejected because `x` has no type; write `(x: i64) => x + 1`. Returned closures, bound closures that change or consume captures, lazy iterator pipelines and key functions that return a view are rejected."
- Remove "local bindings" from "Not decided here".

### What becomes legal

```nex
fn each_if(items: View<u32>, keep: fn(u32) -> bool, edit op: fn(u32)) {
    each(items, [edit op] x => { if keep(x) { op(x) } })
}

fn sum_large(items: View<u32>, limit: u32) -> u32 {
    let large = (x: u32) => x > limit
    var total: u32 = 0
    each_if(items, large, [edit total] x => { total += x })
    return total
}
```

- `each(x => op(x + 1))` works as written for a read `op`. An `edit op` needs `[edit op]`, so the reader sees that something changes.
- This also gives pipelines that push values through nested calls, with no adapter types.

### Why it stays safe

A bound closure is a view binding that can never be reassigned, returned or stored. A captured local cannot change while the closure lives. An outer block cannot receive the closure, so it cannot outlive what it reads. Nested use of `op` is an ordinary capture in `op`'s own mode.

| Program tried | Outcome |
|---|---|
| Second review 3a, re-entry: `op([edit op] () => op(..))` | NX0204, since `op` is the first argument and is also edited. Without `[edit op]` it is an unlisted change. With `take` it is NX0203 |
| Re-entry through a read `op` | Accepted. A read closure changes no capture |
| 3b: `Thread.start([take op] () => op())`, or the same through a bound closure | Rejected by the thread rule |
| Two scoped threads that both call a read `op` | Rejected. Nothing in the signature says `op` may be shared between threads |
| 3c: `count(n - 1, () => op())` | NX0605. The generic twin gives exactly that today (`b1`) |
| `let get = () => b[0]`, then `consume(b)`, then `get()` | NX0201 |
| `let get = () => w[0]` with `w` a `ViewMut`, then a write through `w` or to its owner | NX0201, because the closure holds what `w` holds |
| `[take op]` in a body that may repeat | NX0203 |
| Storing a view through a nested `op` | `op` was already checked where its literal was written, so wrapping adds no new place to store |

**A gap in the accepted text.** The nested-use ban does not fully close 3c. In `fn walk(n: u32, op: fn()) { if n > 0 { walk(n - 1, () => print("x")) } }` the literal never uses `op`. If a literal's type depends on the enclosing instance, this never ends either. The "one type for each set" sentence fixes it.

### Cost to the checker
- **Bound closures:** one new kind of holder in the existing loan graph, with shared loans only. A `Copy` local such as `limit` must be lendable, which captures in a call already need.
- **Nested use:** existing capture rules plus one argument in the conflict check.
- **Specialization:** the instance key lists what a literal uses.
- **Type inference:** none added.

### What stays rejected, and why
- **`let` closures with `[edit x]` or `[take x]`.** `f(5)` would change a local with no mark at the call. Use an `edit` parameter instead: `let bump = (edit n: u32) => { n += 1 }`, then `bump(edit total)`.
- **Returning a closure.** The caller would need the closure's size from the body, or a heap allocation. A struct with a method does the job. If demand appears, start with closures that own everything they use.
- **Lazy pipelines.** An adapter stores a view and a closure in generic fields, so loans would have to flow through type parameters (NX0602 today). `for` and push-style functions cover the need.

**Defer:** function types whose result borrows from their parameter (`o => o.name`), bound closures with `edit` captures, and reporting endless wrapping at the definition instead of through NX0605.

---

## ADR 0045

### Replacement wording

**Replace "It owns nothing that can be viewed":**
> **Fields.** A field is one of:
> - a `View<T>`, a `str`, a view struct, or an `Option` of one of these;
> - any type that holds no view, owners and arrays included, except a `Result` or a type with the `@must_finish` duty;
> - a fixed array whose elements are `View<T>`, `str` or a `Copy` view struct.
>
> A view struct has no `drop` block and cannot be `@must_finish`. It declares and implements no interface. Its owned fields are released as in any struct, which reads none of its views.
>
> **Its own storage stays inside.** The *own storage* of a view struct is what its fields own: every field, or array of views, that is neither `Copy` nor a view. For a `read` or `edit` parameter or receiver that is a view struct, or an `Option` or `Result` of one:
> - A view of its own storage lives only during the call. It cannot be returned, or stored in or through anything that outlives the call (NX0205).
> - No view that reads a value's own storage, directly or through another value, may be stored in that same value (NX0202).
>
> For a local, a view of its own storage is a view of that local, as for any struct.
>
> **Arrays of views.** A local may also be a fixed array of the elements above. It holds every source of every view put into it. Assigning an element adds sources and removes none; assigning the whole array replaces them. It may be lent as a `View`. No `ViewMut` of it is formed (NX0207), and it is not a parameter or result by itself.

**In "Signatures"**, replace the sentence on reading a view with:
> A view held in a view struct borrows what the value borrows, so it may outlive the variable it was read from. This holds for method results too, which cannot view the receiver's own storage.

**In "Changing one through `edit`"**, add:
> A call that may store a view ([ADR 0023](0023-call-loans.md)) into any part of the value counts as such a store. An owned field may be changed freely.

**In "Where it cannot go":**
- Type arguments: "...except of the built-in `Option`, `Result` and `View`".
- Storage: remove "an array" and write "a container such as `Buffer`".

**In "Copying and taking":** "`@derive(Copy)` is allowed when every field is `Copy`."

**Replace the third reason:** "Every view that leaves the value points into its sources, never into the value."

**Add to Consequences:** this also amends NX0208 for array elements ([ADR 0022](0022-view-cuts.md) and the reference).

### What becomes legal

A decoder returns a whole record with no allocation:

```nex
@derive(Copy)
view struct Field { name: View<u8>, value: View<u8> }

view struct Record {
    raw: View<u8>,
    fields: [Field; 16],
    count: usize,
}

fn decode(input: View<u8>, at: usize) -> Record {
    var r = Record { raw: input, fields: [Field { name: [], value: [] }; 16], count: 0 }
    r.fields[0] = Field { name: input[..at], value: input[at..] }
    r.count = 1
    return r
}
```

A parser may likewise hold `rest: View<u8>` beside `stack: Buffer<u32>`.

### Why it stays safe

A1 happened because one sentence treated views of the struct's own bytes as views of its sources. The new rule separates the two: own storage cannot leave a call, so the caller's assumption (results borrow only the sources) is true again. Owned fields hold no view and there is no `drop` block, so releasing them never reads a dead source.

| Program tried | Outcome |
|---|---|
| A1: `fn scratch() -> View<u8> { return buf[..] }` | NX0205 in the method. Today's twin, returning receiver storage outside the declared origin, is NX0205 (`a2`) |
| A1 hidden behind `pick(raw, buf)`, a helper taking the whole value, `buf`'s own methods, or a returned `Field` | NX0205, since each result still holds own storage |
| `out[0] = m.buf[..]` through another parameter | NX0205. Plain owners allow this today (`b3`) because the caller is told; here it is not told, so it must be refused |
| Self-reference: `rest = buf[..]`, or two locals that view each other | NX0202 |
| A recursive `view struct Node { next: View<Node> }` that views its own array | NX0202 |
| A3: source consumed, then the value goes out of scope | Safe. Only owned fields are released |
| `let v = m.buf[..]`, then moving `m` or clearing `buf` | Rejected, as for any owner |
| A dead inner local stored in an array element, then read | NX0202, since the array holds every source |
| A4: a store hidden in a call, `fill(edit h.part, v)` | Counts as a store, so rejected |
| `ViewMut<ViewMut<Field>>` aliasing, or a named `ViewMut` of the array | Cannot be formed |
| Closure captures: `[take m, edit slot] () => { slot = m.buf[..] }` | NX0202 by 0043's Views rule |

### Cost to the checker
- **The main new work:** a local that is both an owner and a view holder. Both exist today, but not in one local.
- **Parameters:** two roots for a view struct parameter, its own storage and its sources, as view parameters nearly have already.
- **Element stores:** they add sources, exactly like field stores.
- **Moves and release:** view structs that are not `Copy` now move and need release code.
- **Overall:** no new solver and no new signature syntax. It is clearly more than 0045 as written. Arrays can be built as a second step.

### What stays rejected
- **A method returning a view of its own array or buffer.** The caller can write `r.fields[..r.count]` directly, or a method can return one `Field`.
- **`edit fn push(f: Field)` with outside data.** The caller would not learn what the value now borrows. Build the record in the function that returns it.
- **One array reused across loop passes while the input buffer is refilled.** The old sources stay held. Declare it inside the loop or assign the whole array.
- **`take` parameters, `ViewMut` fields and generic view structs.**

### Keep one origin set per value
[ADR 0046](../../docs/decisions/0046-several-origins-in-from.md) already lets a function build a value from two buffers. The remaining cost is that both stay borrowed. Separate origins per field need lifetime-like names in signatures, which Nex avoids. They can be added later without breaking code.

### Defer, in this order
1. **Lending an array of views for `edit`**, so a caller supplies the storage. It needs what the callee stored to flow back to the caller's array, and it changes ADR 0019's assumption that no local owns such storage.
2. **`Buffer<Header>`.** Sources must flow through a type argument.
3. **Origins per field.**

---

## Other languages

| | Closures | Structs that borrow |
|---|---|---|
| Rust (from memory) | Bind, store and return them. Returning needs `impl Fn` or a box; endless wrapping hits a recursion limit | Lifetime parameters allow several origins, owned fields and `Vec<Header<'a>>` |
| Swift | Marks escaping closures, which may allocate (from memory) | `~Escapable` types. Lifetime annotations are [still experimental in the pitch I read](https://forums.swift.org/t/pitch-3-compile-time-lifetime-dependency-annotations/84968). A [separate pitch](https://forums.swift.org/t/pitch-allow-nonescapable-elements-in-span-and-ref/86835) covers such elements in `Span` and leaves mutable containers out (search summary only) |
| Mojo | [Explicit capture lists](https://mojolang.org/docs/manual/values/closures/) (search summary only) | [Origin parameters and unions](https://mojolang.org/docs/manual/values/lifetimes) such as `origin_of(a, b)` |
| Hylo | [Bind, pass and return](https://docs.hylo-lang.org/language-tour/functions-and-methods); `sink` captures must be listed | Not checked in current documentation |

- Rust's `httparse` [fills a fixed header array supplied by the caller](https://docs.rs/httparse/latest/httparse/struct.Request.html). That supports fixed arrays as the first container, and lending them for `edit` as the first deferred item.
- Rust accepts more in both areas and pays with lifetime names and three closure traits. These proposals add neither.

**Suggested order:** amend 0043 first, since it is accepted and the change is small. Then revise 0045 and have a fresh reviewer attack the "own storage" rule before it is accepted.
