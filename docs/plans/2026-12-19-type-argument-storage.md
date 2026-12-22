# Type-argument storage: design and plan

> **For agentic workers:** use superpowers:subagent-driven-development or superpowers:executing-plans. Steps use checkbox (`- [ ]`) syntax.

**Goal:** `nex check` costs O(N log² N) time and memory for N calls that each give another instance of a type with many arguments, so that 100,000 calls of a function with 100,000 type parameters check in seconds, not hours. Slice 6 builds on the type table, so its read interface is designed here for slices 6 and 7.

**Constraints:** the [slice 5 plan's global constraints](2026-12-18-slice-5-types.md#global-constraints) hold (no recursion on input depth, no output that depends on an unordered container's order, test first, `tidy` once in the last step, at most 6 parallel jobs). No diagnostic, no diagnostic order and nothing that `nex check --emit` prints changes (`--emit` prints names and is not touched). Types stay interned: two types are equal exactly when their `TypeRef`s are. Style: [cpp-style](../contracts/cpp-style.md). Background: `.superpowers/sdd/2026-12-18-slice-5-types/codex-fix-b-report.md` (I12b).

## 1. Diagnosis

`TypeData::arguments` (`compiler/analysis/analysis.hpp:75`) is a flat `std::vector<TypeRef>`, and the interner keeps a second copy as the key of `refs_` (`analysis.hpp:114`). `make<A1, ..., An>(x: A1) -> Many<A1, ..., An>` called with n different `x` gives n different types `Many<[u8; i], <handed off> x (n-1)>`, so the table holds 2n² `TypeRef`s. Each call also does O(n log n) work: `substitute` (`generics.cpp:350`) walks all n arguments with a `std::map` of n entries and copies the vector, `intern` copies it and runs `openness_of` over it (`types.cpp:46`, `:62`), and `generic_result` scans `in_result` (`generics.cpp:623`). Where a call binds n parameters (its result is passed to another generic call, or it is assigned to a variable of such a type), `bind` adds n entries to `Inference::added`, `commit` makes n `BindingVersions` path copies and n `result_states_` entries (`generics.cpp:231`), and `unify` keeps a `seen` set of n pairs (`generics.cpp:312`).

Measured with `build\clang-cl-debug\tools\nex\nex.exe check --json` at 894395f. These are single runs on a machine that other work shared. Generators: `wide` from `codex-fix-b.md`, and the rest are listed in section 4.

| n params = n calls | 250 | 500 | 1,000 | peak at 1,000 |
|---|---|---|---|---|
| `wide`: `_ = make(x)`, A1 bound | 0.37 s | 1.27 s | 5.27 s | 24 MB |
| `A{n/2}` bound | 0.36 s | 1.25 s | 5.30 s | 23 MB |
| `_ = make(x).f` | 0.39 s | 1.33 s | 5.71 s | 24 MB |
| `match make(x) { .a(v) => v.len, .b => 0 }` | 0.45 s | 1.51 s | 5.95 s | 26 MB |
| `var m = make(y)` then `m = make(x)` | 1.27 s | 4.35 s | 19.6 s | 272 MB |
| `_ = take(make(x))`, `take<B..>(m: Many<B..>) -> Many<B..>` | 1.46 s | 5.82 s | 26.9 s | 481 MB |

`wide` at 2,000 takes 23.5 s (55 MB). With 100,000 type parameters, one call takes 9.6 s (246 MB, most of it the three 100,000-element lists) and 20 calls take 29.1 s (261 MB): about 1 s and 0.8 MB for each call. So 100,000 calls would take about 28 hours, and their arguments alone would need 100,000 × 100,000 × 2 × 4 bytes = 80 GB. For comparison, two shapes that are linear today take, at 100,000 functions and calls: plain calls, 11.2 s and 333 MB; the I12b shape `make<A.., B>(x: B) -> Many<A..>`, 27.2 s and 716 MB.

## 2. Design

### 2.1 Argument lists are hash-consed tries

A new class `PersistentArrays` (`compiler/analysis/persistent_arrays.hpp` and `.cpp`, namespace `nex::analysis`) stores arrays of `std::uint32_t` as tries with a fan-out of `kFanout = 16`, interned node by node:

- **Shape by length alone.** An array of length s ≤ 16 is one node of height 0 that holds its elements. A longer one has the least height h with s ≤ 16^(h+1). Its children are the arrays of its first 16^h elements, of the next 16^h, and so on, with the last child holding the rest. Each child is itself in this canonical form. Equal arrays therefore have equal shapes, and since every node is interned, equal arrays have equal `ArrayRef`s. `ArrayRef{0}` is the empty array.
- **Node:** `size` (elements in the whole array), `nonzero` (elements that are not 0), `height`, `count` (items in use) and `std::array<std::uint32_t, 16> items`. At height 0 the items are elements, and above it they are the indexes of the children. Nodes live in a `std::vector<Node>` held by a `std::unique_ptr`. The interner was a `std::unordered_set<std::uint32_t>` of node numbers; it is now an open-addressing table of node numbers (4 bytes a slot, at most half full, linear probing, grown by doubling, mixing as in `FlatMap`) that reads the nodes through that pointer, so moving the store breaks nothing and each node is stored once (slice 6, to cut the memory of the scaling tests). Numbers are given in creation order, and the set is only looked up, never iterated.
- **Operations**, each iterative over the height (8 at most for 32-bit sizes):
  - `make(elements)`, O(k) for k elements.
  - `filled(size, element)`, O(height), cached by (size, element). Its full children are all the same node.
  - `at(array, i)`, O(height).
  - `set(array, i, element)`, a path copy, O(16 · height).
  - `node(array)`, valid until the next call that adds a node.
  - `merge(arrays, combine)`, a k-way merge of arrays of one length. Where one array alone has a nonzero element, the result takes it. Where several do, it takes `combine(earlier, later)`. A subtree where all but one array are entirely 0 is taken as it is, with no new node. Only one pass is made, so no intermediate result is ever interned.
  - `restrict(array, mask)`, which keeps the elements where the mask is nonzero. It stops at once where either node is all 0 (giving `filled(size, 0)`) and where the mask's node is all nonzero (giving the array's node).

`TypeTable` keeps one store for argument lists, with `TypeRef.index` as the element, and per-node aggregates in two vectors indexed by node number: `closed` (every element's openness is `closed`) and `generic` (some element mentions a generic parameter). They are computed for each new node right after the call that made it. Children always come before parents.

### 2.2 The public `TypeTable` interface (`analysis.hpp`)

```cpp
struct ListRef { std::uint32_t index{}; friend auto operator<=>(const ListRef&, const ListRef&) = default; };  // {} is the empty list

struct TypeData {                          // the name stays; each use as a vector stops compiling
    TypeKind kind{TypeKind::error};
    ListRef arguments;                     // element; success then error; generic arguments
    std::optional<std::uint64_t> length;
    std::optional<names::SymbolId> symbol;
    bool open_length{};
    friend auto operator<=>(const TypeData&, const TypeData&) = default;  // O(1) now
};

// One node of an argument list: values at height 0, children above it.
struct ListNode {
    std::uint32_t size{};
    std::uint8_t height{};
    std::uint8_t count{};
    std::array<std::uint32_t, kFanout> items{};
    [[nodiscard]] TypeRef value(std::size_t at) const noexcept;  // height 0
    [[nodiscard]] ListRef child(std::size_t at) const noexcept;  // height > 0
};

class TypeTable {
public:
    TypeRef intern(TypeData data);                         // O(log types)
    TypeRef of(TypeKind kind);
    ListRef list(std::span<const TypeRef> arguments);      // O(k), hash-consed
    // A node of the shape of `like` with other items, for a walk that rebuilds a list node by node.
    ListRef rebuilt(const ListNode& like, std::span<const std::uint32_t> items);

    [[nodiscard]] const TypeData& get(TypeRef type) const noexcept;   // stays valid
    [[nodiscard]] std::size_t size() const noexcept;                  // types
    [[nodiscard]] std::size_t lists() const noexcept;                 // list nodes
    [[nodiscard]] std::size_t arity(TypeRef type) const noexcept;     // O(1)
    [[nodiscard]] TypeRef argument(TypeRef type, std::size_t at) const noexcept;  // O(log arity)
    // All of them: O(arity). For declared types, the dump and tests, never per instance.
    [[nodiscard]] std::vector<TypeRef> arguments(TypeRef type) const;
    // For work over many instances: memoize it by ListRef, and shared parts cost once.
    [[nodiscard]] ListNode list_node(ListRef list) const noexcept;
    [[nodiscard]] Openness openness(TypeRef type) const noexcept;
    [[nodiscard]] bool is_untyped(TypeRef type) const noexcept;
    [[nodiscard]] bool mentions_generic(TypeRef type) const noexcept;  // moved from Walker
    [[nodiscard]] bool mentions_generic(ListRef list) const noexcept;
    [[nodiscard]] std::string spell(TypeRef type, const names::Resolution& resolution) const;
};
```

Slice 7 reads `get`, `arity` and `argument`. Slice 6 lists instances and checks constraints per argument, and for this shape it must memoize by `ListRef` (through `list_node`) to stay linear. This plan's own walks do exactly that, so the interface is not speculative. `CaseUse::payload` of `some`, `ok` and `err` (`aggregates.cpp:316`) can no longer be a span into `TypeData`. It points instead into a `std::map<std::pair<TypeRef, bool>, TypeRef>` of the `Walker`, whose nodes do not move.

Numbering stays deterministic: types and list nodes are numbered in the order they are first interned, and every walk has a fixed order. Numbering may change from today's, because substitution interns parts in another order. The dump's `type N` lines can differ for that reason, while its module tables, which print types by structure, must not.

### 2.3 Inference over shared parts (`generics.cpp`, `walker.hpp`)

A **part** is a type or a list node: `struct Part { bool list{}; std::uint32_t index{}; <=> }`. Every walk below uses an explicit stack over parts, so its depth is the input depth plus a list height, with no recursion.

- **Positions.** A parameter's position is its index in the declaration's `<...>`. `GenericSignature` gains `std::vector<std::uint32_t> index`, parallel to the sorted `own`. Positions follow the written order, so `Many<A1, ..., An>` lines up with the bindings whichever parameter is mentioned first.
- **Binding states.** The `Walker` owns a second `PersistentArrays`, `bindings_`, whose arrays have length m = `own.size()`. Element 0 means unbound, and element 1 + k is `bounds_[k]`, where `Bound` (now with `<=>`) is interned in `std::map<Bound, std::uint32_t>`. A state is an `ArrayRef`: equal bindings are one state, so `matched_`, `asked_` and `solutions_` share across calls with no `states_` vector. A state therefore no longer says which function it belongs to (today `commit` makes a new state for each solution, which does). Every cache keyed by a state must also key by the signature's symbol and by `substituted`: `matched_` is (signature, `substituted`, state, parameter, value, site) and `asked_` is (signature, `substituted`, state, parameter). `solutions_` has both in `SolutionKey` already. Without this, `self.join(.ok(1))` inside `struct Box<T>` and `b.join(.ok(1))` on a `Box<u8>` outside it share an entry, and the one NX0401 that the first gives is lost or given to both, by their order. Test both declaration orders. `BindingVersions`, `BindingState`, `Bindings`, `Inference::added`, `commit`, `result_states_`, `results_` and `substituted_` go. `fixed` (bounds that are neither `handed_off` nor open) and `failed` (a bound to `error`) are counted by a memo per node of `bindings_`, `std::vector<std::optional<...>>`. A new state adds only O(height) nodes, so this costs O(height).
- **Mention sets.** `mentions_`, keyed by (signature, part), gives `Mentions{ArrayRef positions; bool linear}` for the parts of the signature's declared types. `positions` is 1 where the part mentions an own parameter. It is made bottom-up as a `merge` of the children whose `combine` marks an overlap, and `linear` is false where one parameter occurs twice. That is computed once per signature, O(declared size · height).
- **Substitution** (`substitute`, `with_bound`, `asked_of`, `generic_result`) is memoized in `substitutions_`, keyed by (signature, `substituted`, `Unbound`, part, R), where R = `restrict(state, positions(part))`. Equal relevant bindings give one key, so a part whose relevant bindings repeat across calls is a lookup. For a list node, each child gets `restrict(R, positions(child))`. A child that mentions no generic parameter stays as it is, and a parameter child reads `R.at(position)` and applies today's rule (`generics.cpp:362-368`). A node is rebuilt with `rebuilt` only when an item changed. `asked_of`'s `fixed` becomes `nonzero(restrict(state, M)) == nonzero(M)`. `generic_result`'s `failed` becomes the `failed` memo of `restrict(state, positions(declared))`, and the result is the substitution itself. That keeps I12b's sharing: bindings that the result does not mention restrict to the all-0 array.
- **Matching** (`unify`). For a pattern whose `Mentions::linear` holds, `fragment(P, V, side)` is memoized in `fragments_`, keyed by (signature, `substituted`, `Side`, P part, V part), and gives `Fragment{ArrayRef bound; bool fits}`. In a linear pattern each parameter is bound at most once, so the fragment is the bindings that matching P against V alone would add. The cases follow today's walk (`generics.cpp:318-345`):
  - an own parameter: `set(filled(m, 0), position, bound(V, side))`;
  - a parameter of the receiver while `substituted`: nothing;
  - an unknown V (today's `bind_mentioned`): `restrict(filled(m, bound(V, side)), positions(P))`;
  - a kind, symbol, length or arity that differs: nothing, with `fits = is_unknown(P.kind)`;
  - otherwise the pair of argument lists, which have one shape, and per child pair a `merge` of the children's fragments, which are disjoint.

  The state then takes the fragment with `merge({state, fragment}, combine)`, where `combine` is today's `bind` rule (`generics.cpp:259-279`) applied to (existing bound, new bound) and gives `fits`.

  **The merge is memoized.** Skipping a subtree that only one side has is not enough: in `var m = first(x)` then `m = take(m)`, `take` binds all n parameters from its argument and again from the expected type, so both sides are dense and a plain merge visits n elements for each call. `combine` is a pure function of the two elements and of the side of the new fragment, so `merge` takes a memo keyed by the ordered pair of node numbers, one memo for each side, which holds the result node and whether everything under the pair fits. A pair that was merged before costs one lookup, even where both nodes are the same (do not shortcut equal nodes without the memo: `bind` need not give an element back unchanged). `restrict` is memoized the same way, by (array node, mask node), so that dense bindings under a partial mask are walked once for each distinct pair. `solve` does this for each argument in today's order, then for the expected result. `continue_generic_call` does it for each pending argument. This equals today's sequential binding, because the only interactions, between arguments and between them and the result, happen in `combine` in the same order. A non-linear pattern (one that names a parameter twice, such as `Pair<T, T>`) keeps today's leaf-by-leaf walk with its `seen` set, binding into the array with `at`/`set`. Its cost is the pattern's written size per call, as today.
- **`compatible`** (`types.cpp:130`) walks pairs of parts and skips equal ones, so two instances that differ in one argument cost O(16 · height). Skipping is not enough where the two differ almost everywhere and are still compatible: `<handed off>` goes with any argument, so `let v = first(x)` then `let w: W = v`, with `type W = Many<u8, ..., u8>`, compares n distinct pairs for each call. The answer for a pair of list nodes is pure and permanent (types never change), so the table keeps it, keyed by the ordered pair, and a pair is walked once.
- **`spell`** walks list nodes with a cursor and stops at `kMaxSpelledLength`, so it costs O(200 + 16 · height) instead of first pushing all n arguments (`types.cpp:114`).

**Cost.** For a call that binds k parameters through its arguments (k is written at the call) and whose types line up with their positions, the new nodes and memo entries number O(k · h²) and the time is O(16 · k · h²), where h ≤ 5 is the height at 100,000 (log base 16). That holds for a parameter in any position, several parameters, nested ones (`Option<A1>`, `[A2; 3]`), results passed to another generic call, assigned or compared, member access, `match`, and `Many<...>` annotations, whose own cost is their written size. In total that is O(N log² N), with a log² factor of at most 25 at this size; a strict N log N would need restriction by subtree, which is not needed here. Two shapes stay costly, both bounded by the declaration's text per call and both recorded as known gaps:

1. a non-linear pattern;
2. a type that interleaves the parameters across their declared order, such as `Many<A1, A50001, A2, A50002, ...>`, where `restrict` and `merge` touch up to O(n) nodes the first time. The memos above share that work between calls whose states share nodes, which may close this shape; measure it in step 7 (n = 1,000, 2,000, 4,000) and record what it does. Do not claim it closed unmeasured.

### 2.4 Alternatives considered

- **Flat vectors shared by hash:** each call's vector differs, so nothing is shared.
- **An instance as template plus sparse bindings:** equality across templates (`make`'s `Many<A..>`, `take`'s `Many<B..>`, a written `Many<u8, ...>`) needs a canonical form, which is the full substitution again. Slice 6 would also have to evaluate the bindings for every argument it reads.
- **Persistent trees without hash-consing:** sharing, but comparing two types costs O(n), so `TypeRef` equality is lost.
- **Concatenation trees (ropes):** equal sequences can have different trees, so interning needs canonical rebalancing. A shape fixed by length is the simplest canonical form.
- **Fan-out 2, as `BindingVersions` has:** 17 levels instead of 5 at 100,000, so about 3× the nodes and memo entries per call and log² = 289 instead of 25.
- **Not binding parameters to `handed_off`:** this changes `with_bound`'s spelling (`A2` for `<handed off>`) and `asked_of`'s `fixed`, so diagnostics change.
- **A language limit on type arguments:** this rejects programs that are valid today.

### 2.5 The test-only dump

`tests/unit/analysis_dump.hpp:142` prints every type in full, and that is O(sum of arities), which is quadratic for this shape. Leave it as it is: it serves determinism tests on small programs. Change its reader to `types.arguments(t)`, and add a comment that it is not for scaling inputs. The scaling tests never call it.

## 3. Site by site

Today's line → what it becomes. Lines marked † are O(arity) by nature and are read only for declared types, or for kinds of arity 1 or 2.

| Site | Becomes |
|---|---|
| `analysis.hpp:73-117` `TypeData`, `TypeTable` | section 2.2 |
| `types.cpp:46-58` `openness_of` | uses the list's `closed` aggregate, O(1) |
| `types.cpp:62-76` `intern` | O(log types) key; `untyped` from `argument(t, 0)` |
| `types.cpp:84-126` `spell` | list cursor, stops at the cap |
| `types.cpp:130-159` `compatible` | pairs of parts, equal ones skipped |
| `types.cpp:161-177` `view_elements`; `:201-240` `typed_as` | `argument(t, 0)`; `list({typed})` † |
| `generics.cpp:67-88` `mentioned` | kept, only for `generic_signature` and `depends` (declared types); iterates `arguments()` † |
| `generics.cpp:90-159` `generic_signature` | adds `index`, and `mentions_` for its declared types |
| `generics.cpp:184-215` `BindingVersions` | removed (`PersistentArrays`) |
| `generics.cpp:217-228` `bound_to` | `bindings_.at(state, position)` |
| `generics.cpp:231-255` `commit` | removed: `merge(state, fragment)` |
| `generics.cpp:259-279` `bind` | the `combine` rule, also used by the non-linear walk |
| `generics.cpp:302-310` `bind_mentioned` | `restrict(filled(m, bound), positions(P))` |
| `generics.cpp:312-348` `unify` | `fragment` and `merge`; leaf walk for non-linear patterns |
| `generics.cpp:350-390` `substitute` | the memo over parts keyed by restriction |
| `generics.cpp:504-540` `solve` | the state is an `ArrayRef`; same order |
| `generics.cpp:545-568` `asked_of` | `fixed` by nonzero counts |
| `generics.cpp:570-576` `with_bound` | `substitute(kept)`; `substituted_` removed |
| `generics.cpp:585-606` `finish_generic_call` | `fixed` memo instead of `states_[...].fixed` |
| `generics.cpp:610-631` `generic_result` | `failed` memo; no `results_` |
| `walker.hpp:238-309`, `:863-875` | `Bound` `<=>`; state `ArrayRef`; new maps of 2.3; removed members above |
| `aggregates.cpp:65`, `:385`, `:569`, `:626`; `calls.cpp:284`; `expressions.cpp:234` | `arity(t) == 0` |
| `aggregates.cpp:69-103` `Walker::mentions_generic`, `generic_mentions_` | `TypeTable::mentions_generic` |
| `aggregates.cpp:105-120` `depends` | unchanged, once per symbol † |
| `aggregates.cpp:134-150` `builtin_signature` | `argument(t, 0)` |
| `aggregates.cpp:302-323` `case_of` | payload span into the `Walker` map (2.2) |
| `aggregates.cpp:433-440`, `arrays.cpp:157`, `:303`, `calls.cpp:554`, `declarations.cpp:206`, `patterns.cpp:84`, `results.cpp:203`, `walker.cpp:300` | `types.list({...})` |
| `arrays.cpp:75`, `:223`, `:265`, `:277`, `:326`, `:332`, `:387`, `:394`, `:529`; `constants.cpp:306-319`; `patterns.cpp:82` | `argument(t, 0)` |
| `calls.cpp:381`, `:398`; `results.cpp:240-241`, `:291`; `walker.cpp:126` | `argument(t, 0)` / `argument(t, 1)` (Result) |
| `arrays.cpp:508` `is_copy` (Option, Result) | `argument(t, i)`, i < arity ≤ 2 † |
| `declarations.cpp:106-139` `type_of_written`, `:391-398` `own_type` | `types.list(arguments)` (written text) |
| `declarations.cpp:484`, `:551`, `:594`, `:664-674` held parameters, containment | `arguments(t)` / `argument(t, i)`, declaration time † |
| `walker.cpp:239-258` `goes_with`, `report_mismatch` | unchanged (faster `compatible`, bounded `spell`) |
| `tests/unit/analysis_dump.hpp:159-170`, `analysis_closure_test.cpp:475` | `types.arguments(t)` † |

Not type arguments, and unchanged: the `arguments` names in `calls.cpp`, `needs.cpp`, `sources.cpp`, `constants.cpp:916` and `generics.cpp:398-589` are call arguments, and those in `context.hpp:41-68` are the built-in arities.

## 4. The 100,000-call tests (`tests/unit/analysis_scaling_test.cpp`)

These go in the existing file, under `slow`, with a CTest `TIMEOUT` of 120 s, or 180 s under cl (`tests/unit/CMakeLists.txt:87-91`). Add a helper `peak_memory()` to the file. On Windows it is `GetProcessMemoryInfo(GetCurrentProcess(), ...)` → `PeakPagefileUsage`, the peak committed bytes (`<windows.h>` with `WIN32_LEAN_AND_MEAN` and `NOMINMAX`, then `<psapi.h>`; `K32GetProcessMemoryInfo` is in kernel32). Elsewhere it is `getrusage(RUSAGE_SELF)`, `ru_maxrss` × 1024. CTest runs each discovered test in its own process, so the peak is that test's own. Each test times `type_check` with `std::chrono::steady_clock` and records both values with `RecordProperty` and on stdout.

**Test 1, `ManyCallsThatEachGiveAnotherInstanceWithManyArguments`.** The owner's shape, at n = 100,000 type parameters and 100,000 calls:

```
struct Many<A0, ..., A99999> {}
fn make<A0, ..., A99999>(x: A0) -> Many<A0, ..., A99999> { return make(x) }
fn c0(x: [u8; 1]) { _ = make(x) }  ...  fn c99999(x: [u8; 100000]) { _ = make(x) }
```

**Test 2, `ManyCallsThatUseInstancesWithManyArguments`.** n = 20,000 type parameters and 100,000 calls. Function `c{i}` takes form `i % 9`, and `x: [u8; i+1]`, `y: [u16; i+1]`:

```
struct Many<A0..> { f: A0 }
enum Pick<A0..> { a(A0), b }
fn first<A0..>(x: A0) -> Many<A0..> { return first(x) }
fn middle<A0..>(x: A10000) -> Many<A0..> { return middle(x) }
fn ends<A0..>(x: A0, y: A19999) -> Many<A0..> { return ends(x, y) }
fn nested<A0..>(x: A1) -> Many<Option<A1>, [A2; 3], A2, ..., A19999> { return nested(x) }
fn take<B0..>(m: Many<B0..>) -> Many<B0..> { return m }
fn pick<A0..>(x: A0) -> Pick<A0..> { return pick(x) }
```

| Form | Body of `c{i}` | Variant it covers |
|---|---|---|
| 0 | `_ = middle(x)` | a parameter in another position |
| 1 | `_ = ends(x, y)` | several bound parameters |
| 2 | `_ = nested(x)` | nested occurrences |
| 3 | `_ = take(first(x))` | a result passed to a generic call |
| 4 | `var m = first(x)` then `m = first(y)` | assignment and comparison: a mismatch, spelled |
| 5 | `-> usize { return first(x).f.len }` | member access |
| 6 | `-> usize { return match pick(x) { .a(v) => v.len, .b => 0 } }` | `match` |
| 7 | `var m = first(x)` then `m = take(m)` | dense bindings from both the argument and the expected type |
| 8 | `let v = first(x)` then `let w: W = v`, with `type W = Many<u8, ..., u8>` once | compatible lists that differ almost everywhere |

**Distinct instances stay distinct.** Bounds on storage would also pass an implementation that wrongly made many instances one. So test 1 also collects the recorded type of every `make(x)` and asserts 100,000 distinct `TypeRef`s, and for each of them that `arity` is n, that `argument(t, 0)` is `[u8; i+1]` for its own i, and that the other arguments are unchanged: the argument list differs from that of the first instance in position 0 alone (compare node by node through `list_node`, plus `argument` at positions 1, n/2 and n-1; do not expand 100,000 lists).

**Asserted limits:**

| Limit | Test 1 | Test 2 |
|---|---|---|
| Diagnostics | 0 | `kDefaultMaxDiagnostics + 1` (form 4) |
| Handoffs | as below | as below |
| `types.lists()` | ≤ 16 × calls (about 5 a call are expected) | ≤ 64 × calls |
| `types.size()` | ≤ 4 × calls + 2 × n + 100 | ≤ 4 × calls + 2 × n + 100 |
| Peak committed memory | ≤ 1.5 GiB | ≤ 1.5 GiB |
| Time | the CTest `TIMEOUT` | the CTest `TIMEOUT` |

The expected handoff count for each form, and test 2's per-form diagnostics, come from running the same generator with n = 50 and 7 calls on today's code. Write them in a comment as a formula in calls.

The memory limit: the frontend and the signatures take about 0.25 GB (measured above), and the design adds about 3 KB a call (O(h²) nodes of about 110 bytes each, plus memo entries), so about 0.6 GB is expected. 1.5 GiB leaves 2.5× margin. Keep 1.5 GiB unless the step 7 measurements justify another figure, and if one is over 1 GiB, investigate before you consider raising it. The time: the repository's convention is that the CTest timeout is the time limit, and about 30 s is expected.

**Why today's code fails them.** Test 1 runs about 1 s a call (measured, section 1), so CTest kills it at 120 s, after about 100 calls and about 0.4 GB. Unlimited, it would need 80 GB. Test 2 costs at least about 12 ms a call at n = 2,000 (`wide` at 2,000), so more than 0.1 s a call at 20,000, which is hours. Its forms 3 and 4 also bind n parameters per call (481 MB at only 1,000). The red run is therefore safe for the machine.

**Correctness tests (quick, not `slow`).**

- `tests/unit/persistent_arrays_test.cpp`:
  - lengths 0, 1, 15, 16, 17, 256, 257 and 4,097 give one handle for one content, whichever way it was built (`make`, a chain of `set`, `filled`);
  - `at` round-trips;
  - `merge` with and without overlap, `combine` order, no intermediate nodes (`count()` before and after);
  - `restrict` with masks that are all 0, partial and full.
- `analysis_generics_test.cpp`, `AnInstanceMadeByACallIsTheTypeWrittenOut`, n = 300 (height 2): `let m: Many<[u8; 3], u8, ..., u8> = take(first(x))` gives no diagnostic, and a mismatch at argument 257 gives today's message (pin it from today's code first). It also asserts that the `TypeRef` the call records and the `TypeRef` of the written annotation are the same one where every argument is known.
- `analysis_generics_test.cpp`: the `Box<T>.join` program of 2.3, in both declaration orders, gives exactly one NX0401, in `f`.

## 5. Steps

Each step is behaviour-neutral, builds with no warning (clang-cl-debug; msvc-debug from step 2 on), passes `format-check` and the full CTest, and passes a **differential check**. That check is a temporary harness, as in batch B, not committed. It covers the corpus, the programs of every `analysis_*_test`, and the section 4 generators at n ∈ {1, 15, 16, 17, 300} with 7 calls. For each, the `nex check --json` output must be byte-identical to 894395f. The analysis dump without its `type N` lines must be identical too, **but only for inputs whose types stay small when written out in full**: `dump_type` expands a shared type without a bound, and `ASpelledTypeInAMessageIsBounded` has one of about 2^40 leaves. Leave the dump out, by an explicit list, for that program and for the depth and scaling inputs, and compare their diagnostics only.

- [ ] **0. Tests first.** Add tests 1 and 2 as `DISABLED_...`, which CTest lists as disabled. Run each once with `--gtest_also_run_disabled_tests` under a 150 s limit, and record the red result (timeout, calls reached, peak). Pin the handoff counts and the n = 300 message from today's code.
- [ ] **1. `PersistentArrays`** and its test. Nothing uses it yet. Register the source in `compiler/analysis/CMakeLists.txt` and the test in `tests/unit/CMakeLists.txt`.
- [ ] **2. Storage.** Make the `TypeTable` of 2.2 with the list aggregates, and move `mentions_generic` into it. Convert every site of section 3 mechanically: `substitute`, `unify`, `compatible` and `spell` still visit every argument, through `list_node`. Also convert `case_of`'s payload map, the dump and the closure test. Probe: `wide`'s memory becomes nearly flat, because `list` already shares the runs of `<handed off>`, while its time stays quadratic (each call still builds n elements).
- [ ] **3. Type walks over parts:** `compatible` skips equal parts, and `spell` uses a cursor.
- [ ] **4. Binding states as arrays:** positions by declared index, `bindings_`, the `fixed` and `failed` memos, and the removals of 2.3. `unify` still binds leaf by leaf, through `at`/`set`.
- [ ] **5. Mention sets and restricted substitution.** Probe: `wide`, `A{n/2}`, `.f` and `match` become linear (1,000 → 2,000 → 4,000 about doubles), while `take(make(x))` and the assignment do not yet.
- [ ] **6. Fragments** for linear patterns, `merge` with the `bind` rule, and the leaf walk kept for non-linear ones. Probe: all six shapes are linear.
- [ ] **7. Enable** tests 1 and 2, and measure them under clang-cl-debug and msvc-debug. Set the memory limit from the measurement within the reasoning of section 4. Then update the docs:
  - ADR 0012: the known gap on generic calls is replaced by the two shapes of 2.3;
  - `docs/backlog.md`: "Defer — quadratic generic calls" is resolved, with the new numbers and the two shapes;
  - `docs/architecture.md`: the type table;
  - the `cpp-style.md` suppression table, if `PersistentArrays` needs the `bugprone-exception-escape` comment that `TypeTable` has.

  `.claude/CLAUDE.md` and the test counts belong to the owner's own documentation step. Run `tidy` once, on the whole tree.

## 6. Risks

1. **Inference drift (the largest).** Rewriting `bind`/`commit` as fragment merges can change which bound wins where tentative, open and unknown bounds meet, and so change a diagnostic. Mitigations:
   - fragments only for linear patterns;
   - `combine` is today's `bind` verbatim;
   - the per-argument order is unchanged;
   - the differential check runs after steps 4, 5 and 6.
2. **Memory per call.** The design's constant (about 3 KB at h = 5, with `std::map` memo entries in a Debug build) could exceed the estimate, because restriction and memo keys add nodes. Test 1's memory limit catches this. If it fails, memoize `restrict` per (state, mask) node pair, or make memo keys smaller, before you raise the limit.
3. **Residual quadratic shapes** (2.3, the two shapes): they stay, they are documented, and nothing tests them as linear.
4. **Interned numbering changes:** the dump's `type N` lines and any test that indexes `TypeRef` numbers. Today only `analysis_dump.hpp:271` does, in determinism tests that compare runs with each other, so it is safe but must be checked.
5. **Size of the change:** about 600 lines of `generics.cpp` are rewritten. If it is over the clang-tidy function-size limits, split the part walks into `compiler/analysis/substitution.cpp`.
6. **MSVC Debug** is about 2× slower, and test 2 must fit 180 s there. Measure it in step 7.
