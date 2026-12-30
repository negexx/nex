# Attack on allocator design B, "tied owners"

30 December 2026. Advice for the owner, not a decision. Subject: [design B](../../proposals/api/allocation/allocator-options.md#design-b-tied-owners) and its four-point [lifetime rule](../../proposals/api/allocation/allocator-options.md#lifetime-rule).

**Verdict: keep B, but do not write the ADR from the present text.** The idea holds. The text accepts programs that use a dead arena in eight ways (H1 to H8). `Allocator.of` cannot be built as described (H9). Threads and built-in signatures have further gaps (H10, H11). Replacement text is [below](#replacement-rule). A model of it found no use of a dead arena.

## How claims are marked

| Mark | Meaning |
|---|---|
| **Checked** | Today's `nex check` accepts or rejects the nearest program with `Buffer`. It has no allocators, so this shows only that the program shape is legal |
| **Modelled** | A program in an extended copy of the [model](../../../bench/buffer/allocator_rule_model.py). Accepted with that part of the rule left out, used a dead arena when run, rejected by the replacement rule |
| **Reasoned** | From the text only |

"Accepted" means that the text allows it. Nothing of B is built. The model is kept in [allocator-b-model](allocator-b-model/) (`model3.py`, `attacks.py`).

Some holes depend on how a sentence is read. Where a careful reader could close one, this says so. An ADR should not need that reader.

## Part 1. Holes, by severity

### H1. A provider parameter is confused with what it holds

**Real. Modelled.**

```text
fn make(edit a: Arena) -> Vec<u8> {
    return Vec.new_in(a.allocator())
}

var arena = Arena.new(Allocator.heap())
var v = make(edit arena)        // no `from`, so v has the ties that arena held: none
arena.reset()                   // accepted
v.push(1)?                      // dead block
```

- **Step that fails:** rule 4. "The result and each `edit` owner may hold what any `take` or `edit` owner **held**." `Arena` contains an `Allocator`, so it is an owner by the definition above rule 1. The caller adds what the arena held, not the arena. That `from p` means `p` itself is said only for a written `from`.
- **The model has the same gap.** It uses one name for both, and has no arena parameters.
- **Worst form,** because it is the most natural program:

```text
struct Doc {
    arena: Arena,
    nodes: Vec<Node>,
    edit fn init() { nodes = Vec.new_in(arena.allocator()) }
}
var d = Doc { arena: Arena.new(Allocator.heap()), nodes: Vec.new() }
d.init()
let e = d                       // the arena moves, and the handle in e.nodes points at the old place
```

`self` is tied to itself and the exit check allows what `self` held, so `init` passes. The caller learns nothing. The proposal says that such structs are rejected, but no rule rejects this one. The same happens with `edit out` in place of a result.

### H2. A tied value and its provider in one call

**Real for a handle. For a `take` owner it depends on the reading. Modelled. Shape checked.**

```text
fn f(mem: Allocator, edit a: Arena) {
    var v: Vec<u8> = Vec.new_in(mem)
    a.reset()                   // nothing here says that v is on a
}
f(arena.allocator(), edit arena)

fn g(take v: Vec<u8>, edit a: Arena) { a.reset() }
g(v, edit arena)                // v has already moved when `edit arena` is reached
```

- **Step that fails:** rule 2. In the caller the handle is used for the last time in this very call, and `v` is already moved. In the callee the parameters look unrelated.
- The [argument table](../../reference.md#edit-exclusivity) compares root bindings, and these roots differ. `nex check` accepts the shape.
- For `g`, a literal rule 4 ties the arena to itself. An implementer who treats that as an error reports a wrong place. One who ignores self-ties has a hole.

### H3. A write through a loan does not reach the owner

**Real. Modelled. Shapes checked.**

```text
fn put(edit w: ViewMut<Vec<u8>>, take v: Vec<u8>) { w[0] = v }

put(edit list, on_arena)        // list lives longer than the arena
```

- **Step that fails:** rules 1 and 4. A `ViewMut` is not in the list of owners, so it gains nothing and `list` gains nothing.
- **Inside one function too:** `let edit p = list[0]`, `match edit slot { .some(x) => { x = v } }` and `let w: ViewMut<Vec<u8>> = list`. "Assigning a whole variable replaces its ties" even gives the wrong answer for `p = v`: `p` is a name for a part of `list`.
- **Reading has the same gap.** `fn first(v: View<Allocator>) -> Allocator { return v[0] }` needs no `from`: a view is neither an `Allocator` parameter nor an owner.

### H4. Closures and function-typed parameters

**Real. Modelled.**

```text
fn with_temp(edit op: fn(take Vec<u8>)) {
    var arena = Arena.new(Allocator.heap())
    op(Vec.new_in(arena.allocator()))
}
var keep: Vec<Vec<u8>> = Vec.new()
with_temp([edit keep] x => { keep.push(x) catch { } })   // keep now holds a dead block
```

- **Step that fails:** rule 4 does not say what a call of `op` does. A function-typed parameter is not in the list of owners.
- [ADR 0043](../../decisions/0043-first-version-of-closures.md) covers this for **views** only. It has no word on owners.
- **Other direction:** `op: fn(edit Vec<u8>)`, where the closure pushes a captured arena value into its argument.
- **Repeated or skipped bodies:** `[edit keep] () => { keep = Vec.new() }` may run zero times. Rule 1 lets the assignment remove ties. ADR 0043 says for views that a call removes nothing, and ties need the same.

### H5. Values that can be reached through two handles

**Real as soon as `Channel`, `Shared` or `Mutex` exists. Modelled for one thread.**

```text
let t = s.share()               // s and t name one shared cell
{
    var arena = Arena.new(Allocator.heap())
    let u = s.share()
    u.put(Vec.new_in(arena.allocator()))    // the ties go to u only
}                               // u ends, then the arena. t still reaches the block
```

- **Step that fails:** rule 1 puts ties on the variable that was written through. The other handles do not have them.
- **It also moves a tied value to a started thread:** `Thread.start` takes the receiver, which holds no tie. Later `sender.send(on_arena)` passes. The thread section looks only at captures.
- The [thread design](../../proposals/api/system/threads.md) lists all three types for its first release.

### H6. Temporaries and operands that wait

**Real by the text. Modelled.**

```text
var v: Vec<u8> = Vec.new_in(Arena.new(Allocator.heap()).allocator())    // the arena ends with this statement
use(Vec.new_in(mem), reset_and_count(edit arena))                 // mem is from arena
```

- **Step that fails:** a provider binding is "a local, field or parameter", so a temporary arena is not one. "Ties belong to the variable", so an unnamed vector that waits for its call has no state.
- [ADR 0020](../../decisions/0020-loan-checking.md) already handles both cases for views. A careful implementer would follow it.

### H7. `Arena.over` protects nothing

**Real. Reasoned.**

```text
var bytes: [u8; 4096] = [0; 4096]
var arena = Arena.over(edit bytes)
var names: Vec<Vec<u8>> = Vec.new_in(arena.allocator())
names.push(Vec.new())?          // the header of the inner vector is now in `bytes`
bytes[0] = 255                  // last use of arena and names was above
}                               // cleanup of names reads the header
```

- **Step that fails:** rules 2 and 3 speak of provider bindings, and `bytes` is not one. An implementer who uses the ordinary view loan ends it at the last **use** ([ADR 0020](../../decisions/0020-loan-checking.md)), and cleanup is not a use for views.
- What `from storage` means for a view is not said either.
- **Lesser point:** when the arena has ended, safe code can read `bytes` again. Padding and never-written bytes may be undefined for LLVM.

### H8. Exits other than the last line

**A gap in the text. The rule as an idea covers it. Modelled with one program.**

```text
var v: Vec<u8> = Vec.new()
{
    var arena = Arena.new(Allocator.heap())
    v = Vec.new_in(arena.allocator())
    check()?                    // here the arena ends first, then v
    v = Vec.new()
}
```

- Rule 3 must hold at every `?`, `throw` and `return`. So must the check of `edit` parameters. The present model has neither.
- **A `drop` block has no signature,** so no exit check covers it. It could store a vector from a local arena in a field, and the fields are cleaned up after the block.

### H9. `Allocator.of` has nowhere to put its descriptor

**The API cannot be built as described. Reasoned.**

- `Allocator` is one pointer and `Vec` is 32 bytes. The [layout](../../proposals/api/allocation/allocator.md#choice) is a pointer to a descriptor with a context, `max_bytes` and three functions. The C++ stand-in does the same, with a static descriptor for each strategy.
- `of(edit counting)` does "no work", yet someone must store the descriptor, and the thread that scoped providers remember. `Counting { up, live }` has no room for either. In the frame of the function that calls `of`, it dangles as soon as that function returns the handle, which the signature allows.
- Two-word handles would work and make every `Vec` 40 bytes.
- **The text also contradicts itself.** The section on `of` says that nobody else can touch the provider. Rule 2 forbids moving, resetting and editing it, not reading.

### H10. Threads

| Program | Result |
|---|---|
| One scoped thread reads `arena.used` while the home thread pushes to a vector on it | **Data race.** Rule 2 allows reading the arena. Only requests check the thread. Reasoned |
| An untied `Arena` is moved into a started thread | Every request there traps, if the arena remembers the thread that made it. When it learns its thread is not said. Reasoned |
| `edit` capture of an arena vector in a scoped thread | Traps at the first growth or element cleanup, though a compiler could see it. Not unsound |

### H11. Built-in and generic signatures lose ties

**Real for the built-ins as listed. Reasoned.**

- `Vec<Allocator>.clone(mem)` has one `Allocator` parameter, so its result is tied to `mem` alone. The copied elements are handles to an arena.
- `get`, `copy_of` and `extend` copy handles out of something that was only read, and their listed signatures have no `from`. NX0602 is proposed for a **user's** generics only.
- **Type parameters.** The definition of an owner does not list a bare `T`. In a generic body, `x.allocator()` with `x: T` may be called on an `Arena`, so `from x` has to include `x` itself.
- **Conformance.** Nothing compares the new clauses. If an implementation may add `from static` to a `take` parameter that the interface leaves open, a generic caller can send an arena vector to a thread. [ADR 0038](../../decisions/0038-static-origin-and-receiver-borrows.md) allows adding `from static` for **results**, so copying that rule gives this hole. A parameter needs the opposite direction.

## Attacks that failed

| Attack | Why it fails |
|---|---|
| A `read` parameter `a: Arena` copied into the callee | It is lowered as a reference (checked with `--emit=ir`). [ADR 0028](../../decisions/0028-native-code.md) does not use `noalias`. Both must stay true for types that hold a provider |
| Views into arena storage, kept over a reset | The view lends the vector, and the vector blocks the arena |
| Recursion | Signatures alone decide |
| `pop`, `replace`, `match take`, moving a field out | The part has all ties of the whole. Safe, and imprecise |
| `take fn finish()` of a `@must_finish` type | Ordinary flow from `self` |
| A resource vector in an arena, `drop` blocks that read | Cleanup counts as a use |
| Constants | They cannot call functions, and module values are `const` only |
| A failed `push` with a tied value | The target keeps the tie. Safe |

## Where two implementers would differ

1. **When a handle stops counting.** Rule 2 says "may still be held", so until the end of its scope. The table and the model say until its last use.
2. **A struct that holds only an `Allocator`.** It is an "owner", but it has no cleanup.
3. **Ties for each field or for each variable.** Rule 1 says variable, the definition says field.
4. **A container of providers.** `arenas.push(Arena.new(mem))` can move the first arena in memory. An element is not in the list "local, field or parameter".
5. **Assigning the arena,** `arena = Arena.new(mem)`. An edit, a move, or neither. Modelled: it must count.
6. **`from` on an `edit` parameter.** Does it add to the default flow, or replace it?
7. **A view result and an error with an owner:** `-> View<u8> from text throws(ParseError)` with a `String` in the error. `from` has one name, and it is not said which half it covers. The shape is accepted today (checked).
8. **What counts as "exactly one `Allocator` parameter":** `Option<Allocator>`, or a receiver that stores one.
9. **`from self`** on `Vec.allocator()` and on `Arena.allocator()` is one spelling with two meanings.

## Safe programs that are rejected

The proposal lists three. These are missing:

| Program | Why it matters |
|---|---|
| `encode(edit out, edit scratch)` with `scratch` on a short arena | `out` gains the ties of `scratch`, so a long-lived `out` is NX0202. **Likely the most common one:** scratch space is what arenas are for. Modelled |
| `take jobs: Receiver<Job>` handed to a thread | Needs `from static`, in the [thread page's own example](../../proposals/api/system/threads.md#nex) |
| Popping a heap value from a list that also held arena values | One set of ties for the whole list |
| `arena.reserve(n)` while a vector is alive | It frees nothing. It is refused only because it is an `edit fn` |

**One claim is too strong.** "Nothing already written breaks" if step 3 comes later. Slice 12 would accept `Vec<Allocator>`, an `Allocator` in a `T: Copy`, two `Allocator` parameters with an owner result, and a sibling built from a read vector. The tie rule then rejects them. Heap-only programs that never name `Allocator` are safe, apart from thread hand-off.

## Part 2. Improvements

### Replacement rule

This replaces the definitions and the four points. It closes H1 to H8, H10 and H11.

> **Provider.** An `Arena`, a `BlockPool`, a `TestAllocator` or a `Custom<P>`. A place *holds a provider* if its type has one by value, in a field, payload, element or container. A type parameter counts as holding one. Locals, parameters and temporaries are all places.
>
> **Held.** A value with cleanup is held from its initialization until every path has moved it or cleaned it up. Any other value is held until its last use. Temporaries, operands that wait for the rest of their statement, and closure captures are held too.
>
> **1. Ties follow values.** `x.allocator()` on a provider is tied to `x`. A value made with a handle, or taken, copied or borrowed out of another value, has the ties of that handle or value. Putting a value in a place adds its ties to that place. If the place is reached through a loan, the ties are added to everything the loan may be of. Where paths meet, ties add up. Only assigning a whole local or parameter by its own name replaces its ties, and never inside a closure that captured it.
>
> **2. A provider waits.** While a value tied to it is held, a provider, and any place that holds it, cannot be moved, assigned or edited (NX0203, NX0201). One call cannot take a provider by `edit` or `take` together with another argument, receiver or capture that is tied to it (NX0204). Reading it is allowed. The storage given to `Arena.over` is lent exclusively for as long as the arena or anything tied to it is held, so it cannot be read either (NX0209).
>
> **3. Nothing outlives its provider.** This holds on every exit, `?`, `throw` and `return` included. No value may be tied to a provider inside itself. (NX0202)
>
> **4. A signature says what flows.** With no clause, a result, an error and each `edit` argument may gain what the `take` and `edit` arguments held on entry. If there is exactly one parameter of type `Allocator`, the result and the error are also from it. **A written `from` is the whole list and replaces this default.** `from static` means nothing is gained. `from p` means what `p` held on entry and, if `p` holds a provider, that provider. A parameter's own provider never flows without `from p`, and never out of a `take` parameter. The mode decides, not the type: a `T`, a view and a `ViewMut` follow the same rule. A function-typed parameter counts as an `edit` argument: it may keep what it is given, and may give what its captures held. The body is checked against this at every exit (NX0205). A `drop` block is checked as an `edit fn` that gains nothing.
>
> **5. What is shared is untied.** A value put into a channel, a `Mutex`, a `Shared` or a started thread has no ties (NX0202). So values of these types never have ties, and a parameter of such a type needs no clause.
>
> **6. Conformance.** An implementation has the same clauses as its interface. It may gain less, never more. It may not ask for `from static` on a `take` parameter unless the interface does. A function passed by name for a function type must fit the default.

**Cost.** It is longer than the four points, and has two more points. Most of the length replaces cases that were left open. Points 5 and 6 matter only when threads and interfaces meet allocators. Exact lists sometimes need two names, so [ADR 0046](../../decisions/0046-several-origins-in-from.md) becomes a real prerequisite. **Recommended.**

**One simplification inside it.** A handle is tied to its own arena only, not also to what a nested arena is tied to. The inner arena waits for its values and the outer one waits for the inner. Leaving that part out never failed in the model, but the random programs exercise it rarely. The main support is the argument.

### What the model showed

An extended copy added arena parameters, moved, assigned and nested arenas, a struct with an arena and a vector, writes through a loan, `replace`, early exits, a function-typed parameter that keeps its argument, shared cells, waiting operands and temporary arenas. It uses exact `from` lists.

| Part left out | Programs that used a dead arena, of 15,000 |
|---|---:|
| Nothing: the replacement rule | 0 (and 0 of 60,000 with another seed) |
| H1: a provider parameter apart from what it held | 32 |
| H2: provider and tied value in one call | 24 |
| H3: writes through a loan | 4 |
| H4: function-typed parameter | 0. Shown by a program written by hand |
| H5: shared cells | 1 |
| H6: waiting operand | 639 |
| H6: temporary arena | 1,618 |
| H8: early exits | 0. Shown by a program written by hand |
| Assigning an arena | 25 |
| Ties of an outer arena | 0. See the simplification above |
| Self-contained struct: reset allowed | 834 |
| Self-contained struct: taken value not tied | 18 |
| Control: cleanup is not a use | 596 |

Every hole marked "modelled" also has a fixed program in `attacks.py`. **Limits:** no views, threads, generics, interfaces, `over`, real closure bodies or per-field ties. The low counts mean weak evidence for those parts. It is evidence, not a proof.

### Fewer false rejections

| Change | What it buys | Cost | Advice |
|---|---|---|---|
| **`from` is the whole list,** in point 4 | `fn encode(edit out: Vec<u8> from static, edit scratch: Vec<u8>)` accepts arena scratch. No new syntax beyond `from` on `edit` | The author of the function must write it. On `edit`, `from static` says what is *gained*, on `take` what is *held*. The reference must say so | **Yes** |
| **Shared types are never tied,** in point 5 | No `from static` for channels and receivers | None beyond the check at `send` | **Yes** |
| **Say how to end an owner early** | `_ = list`, then `arena.reset()`. The language has it, and it needs no `var` | A better message only | **Yes** |
| **`reserve` with a read receiver** | Allowed while owners are alive. A push through a handle changes the arena in the same way | `edit` no longer marks it | Yes |
| **Values without cleanup end at their last use,** in "Held" | Structs that store only a handle do not block `reset` | None | **Yes** |
| **Self-contained struct,** next section | Parsed documents and syntax trees | One allocation and new checker work | Later |
| **Ties for each field** | A struct with one heap field and one arena field | More state in the checker | Later, if programs ask |
| **`arena.frame()`,** a nested scope that rolls back | No explicit `reset` | It must borrow the arena exclusively, or an outer vector that grows is cut off. Another type | No |

#### A struct that owns its arena

```text
struct Doc {
    arena: Unique<Arena>,
    nodes: Vec<Node> from arena,
}
```

- `Unique` keeps the arena at one address, so `Doc` can move. One visible allocation.
- `from arena` on a field says that this field may be tied to that sibling. It is the one exception to "no value may be tied to a provider inside itself".
- The provider must be declared before the field, so it is cleaned up after it.
- While the struct exists, nobody can edit, assign, move out or reset `arena`.
- What is taken out of `nodes` is tied to the `Doc`.

**Modelled:** filling, moving and returning one, taking nodes out, and random programs that mix the nodes of two. No dead arena. **Cost:** a third place for `from`, and `Unique` first. **Recommended as a later stage,** with its own decision. It removes the largest loss that the proposal names. Until then, pass the arena in from outside.

### API

| Now | Proposed | Why | Cost |
|---|---|---|---|
| `Allocator.of(edit provider)` | `Custom<P: Provider>` with `Custom.new(take state)`, `allocator() from self` and the field `state` | Fixes H9: descriptor and thread are stored beside the state. Every provider then has one shape, `x.allocator()` | A wrapper type. `counting.state.live` for `counting.live` |
| | Reading `state` while a tied value is held is NX0209 | A handle changes it unseen | A test reads its counters after the block, as in the present example |
| `Arena.over(edit storage)` | Keep, but not in the first version. Name it `Arena.fixed` | Needs its own exclusive loan (H7) | A fixed budget waits |
| | Its memory counts as written when the arena ends | Safe code reads it again | The library or the lowering must guarantee it |
| `Allocator` as a type argument | Rejected everywhere except in `Option` and `Result`, also inside a `Copy` type, `View` included | Closes the built-in half of H11 with one line. NX0602 | No `Vec<Allocator>`. Put it in a struct that is not `Copy` |
| `used` | `used_bytes` | It is a count of bytes, like `live_bytes` | None |

`Vec.new_in(arena.allocator())` is long. Accepting the arena itself would hide a conversion. **Keep it.**

### Threads

- **A provider is never sent or shared.** `Arena`, `BlockPool`, `TestAllocator` and `Custom` are `@thread_bound`, and so is a type that holds one. A thread closure cannot capture one, in any mode. This closes the race on `used` and the trap after a move, while compiling. Cost: make the arena inside the thread that uses it.
- **A scoped thread closure captures tied values only to read.** An `edit` capture is an error instead of a later trap. Lend elements as a `ViewMut` to change them.
- **Keep the check at run time.** `fn f(v: Vec<u8>)` can build from `v.allocator()`, and no signature shows that.
- The provider remembers the thread that made it, and never changes that.
- The heap and the process-wide test provider of slice 12 must accept any thread.

**Recommended, all five.**

### Diagnostics

Most conflicts come from a cleanup that nobody wrote, so the message must name it. Proposed:

```text
error[NX0201]: `arena` cannot be reset while `list` may still hold its memory
  12 |     list.push(name)?      `list` got it here: `name` was made with `arena.allocator()` on line 9
  20 |     arena.reset()         ^^^^^
  24 | }                         `list` is cleaned up here
help: end it first with `_ = list`, or put it in an inner block
```

- Always show the step that made the tie, not only the two ends.
- For NX0205 on an `edit` parameter, print the clause to add.
- For NX0202 after a call, name the default flow, and suggest `from static` if the caller owns that function.
- Order among the codes: as in [ADR 0019](../../decisions/0019-loan-rulings.md). A tie adds no new code.

### Order of delivery

1. **Slice 12 also gets the header rules.** `from` is accepted on a result that holds an owner. Two `Allocator` parameters with none named is NX0206. `Allocator` as a type argument is NX0602. These read signatures only and need no flow analysis. Then the later rule breaks far less code. A body that breaks its signature would still be found only in step 3.
2. **The decision record,** with the replacement rule. It also amends [ADR 0043](../../decisions/0043-first-version-of-closures.md) (owners in closures), [ADR 0023](../../decisions/0023-call-loans.md) (conformance) and [ADR 0042](../../decisions/0042-must-finish-types-and-the-drop-block.md) (the exit of a `drop` block).
3. **The tie rule, with no clause on parameters.** `TestAllocator` first. A function that wants to add from a handle uses `names.allocator()`. This agrees with the proposal's open question 2. `encode` with arena scratch is rejected until step 4.
4. **`Arena` on a parent, together with `from` on `edit` parameters.** Arenas make the scratch pattern common, so they should not come without the clause.
5. **`Custom<P>`, `Arena.fixed`, `BlockPool`,** each when a program needs it.
6. **`from` on a field.**

Threads, `Channel`, `Shared` and `Mutex` must not ship before points 5 and 6 of the rule. If they come first, their values must be untied from the start.

### Acceptance tests to add

| Case | Required observation |
|---|---|
| Each program of H1 to H8, H10 and H11 | Its code, at its line. Beside it, a corrected program that is accepted |
| `Doc.init` | NX0205 or NX0202 inside `init`, never at a caller |
| Handle and `edit` arena in one call, in both orders, as a capture, and with a `take` owner | NX0204 |
| Writes through `ViewMut`, `let edit`, `match edit`, `for .. in edit` and an `edit` capture | The lent owner has the tie afterwards |
| Every exit | One test each for `return`, `throw`, `?`, a `catch` block that leaves, and the end of a `drop` block |
| `clone`, `get`, `extend`, `copy_of`, `replace` and `pop` | The ties of the result, for each built-in signature |
| Interfaces | An implementation that gains more is NX0603, and so is one that adds `from static` to a `take` parameter |
| `encode` with arena scratch | Accepted with `from static`, NX0202 without |
| `_ = list`, then `reset` | Accepted, one cleanup |
| Address of a provider | The same in a `read` parameter, an `edit` parameter and the caller, at O0 and O2 |
| Random programs | Add the parts of the extended model. Fail the run if any left-out part is never caught |

## Decisions for the owner

1. Accept the replacement rule as the text of the ADR. **Recommended.**
2. A written `from` is the whole list, on results and on `edit` parameters. **Recommended.**
3. `Custom<P>` in place of `Allocator.of`. **Recommended.** The alternative is a 40-byte `Vec`.
4. Header rules already in slice 12. **Recommended.**
5. `from` on a struct field for self-contained documents. **Recommended for later.** This is the point that decides whether B serves parsers and compilers well.

**What would change the verdict:** real programs that need two or more names in most `from` clauses, or arena code where the default flow between `edit` arguments is often refused. Neither has been counted.
