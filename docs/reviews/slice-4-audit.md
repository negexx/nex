# Slice 4 audit · names and modules

Reviewed 18 December 2026 at `1382f2292d4f8deec8b02fa80e93e6c7f65969d2` against `main` / merge base `6662994`. The requested branch and the detached slice 4 worktree pointed at the same commit. Scope includes the resolver, manifest, driver, command, package and corpus tests, plus their build wiring. No slice 5 checkout was inspected.

**Gate result** — Both Release drivers built. Of 619 selected clang-cl tests, 615 passed after rerunning the two junction tests with the required permission and four skipped. Format passed. Pinned tidy failed with 54 diagnostics in 15 files. The [refactor plan](../plans/slice-4-refactor.md) separates corrective work from mechanical changes and measured experiments.

**Recommendation** — Resolve the missed checks and decide the directory-link policy before changing storage. The existing suite exercises deep trees and import graphs well. It misses cases where a type is available from a declaration but the resolver never consults it. Those affect exit status and whether output is emitted.

[Approved spec](../specs/2026-12-17-slice-4-names-modules.md) and [implementation plan](../plans/2026-12-17-slice-4-names-modules.md) govern this review. ADRs 0008 and 0010 are accepted. [ADR 0011](../decisions/0011-names-and-modules.md) is proposed. Its open questions remain open. High means a wrong check result, a skipped stage or a material package boundary risk. Medium covers narrower behavior, test, integration or measured resource problems. Low covers maintenance and idiom issues. Hypotheses below identify exactly what is unverified. Paths prefixed with `N/`, `D/` and `U/` mean `compiler/names/`, `tools/nex/` and `tests/unit/`.

## High

### C1 · Inferred constants can bypass signature rejection and depend on declaration order

`N/resolve.cpp:41-47`, `N/bodies.cpp:93-106,120-123,234-250`, `N/declared_types.cpp:176-192,247-258`. Confirmed with both Release drivers. Put each input in `src/m.nex` and run `nex check --json <dir>`.

```nex
struct S { n: u8 }
const v = S { n: 1 }
fn f(p: [u8; v.nope]) { bad() }
```

Only `bad` gets NX0301. The error belongs at `nope`, and the rejected signature should stop the body. Replace the function by `const a = v.nope + 1` and the error appears on line 3. Swap the constants and the command exits 0 with no diagnostics. Even `--emit=deps` now succeeds and prints `m`. The operator result is unknown, but the receiver of the member access is known under spec lines 168–176. The current ordering follows only the path that supplies the initializer result. Signature lengths run before inference. ADR 0011 §8 acknowledges the omission.

**Fix** — Compute declared receiver facts without producing body diagnostics, iteratively and with cycle state. Consult them at lengths and at every use in initializers. Keep the normal diagnostic walk single, preserve stage 6 and leave unknown and cyclic results deferred. Test both orders, imported constants, private fields, cycles and a failing body.

### C2 · A resolved static interface method loses its return type

`N/collect.cpp:101-111`, `N/declared_types.cpp:74-104,153-160`, `U/names_body_test.cpp:532-545`. Both drivers accept the following and allow interface emission.

```nex
struct S { n: u8 }
interface I {
 static fn make() -> S
}
fn f() { let x = I.make().nope }
```

An ordinary `fn make() -> S { return S { n: 1 } }` followed by `make().nope` reports NX0301. The same miss occurred in both builds with `enum E { oops }`, `static fn make() -> S throws(E)` and `fn f() throws(E) { let x = I.make()?.nope }`. The existing test proves static lookup, then stops at the call. Interface methods have a `SigId`. The callable code takes only `FnId` or `MemberId`. This is a known result of a resolved call under spec lines 172–173, separate from the open question about values of interface type.

**Fix** — Read one borrowed `FnSignature` from all three declaration sites in the declaring module. Exercise ordinary, private, missing, aliased, void and throwing results including `?`. Preserve deferral for unknown receivers.

### C3 · A directory link can select source outside the package

`D/package_load.cpp:223-234,255-269,336-346`, `U/package_command_test.cpp:257-271`, `docs/contracts/package-manifest.md:66-82`. Verified on both MSVC-STL builds. A junction `root/src → outside` with malformed `outside/bad.nex` gave NX0102 at `root/src/bad.nex`. With `source = "a/b"` and `part/a → outside`, a second malformed file appeared as `part/a/b/o.nex`. A junction `nested/src/link → outside` alongside a clean file gave exit 0. Only the walk below the selected root uses iterator link defaults. This is a boundary and portability risk, with E2 still undecided. The contract records different behavior below the root on libstdc++. Directory symlink creation was denied by Windows. Symlink traversal, junction cycles on GCC and concurrent replacement remain unverified here.

**Proposed fix** — Keep the explicit package argument linkable. Inspect each default or configured source component before traversal, reject linked directories there with path-only NX0003 if E2 is approved, and skip directory links including junctions below it consistently. Keep regular file links, dangling manifest/source errors and ordinary read failures distinct. Put OS-specific classification in the driver. A path precheck alone cannot guarantee confinement during concurrent replacement. Do not promise that property.

### C4 · A duplicate type's discarded members can silence unrelated bodies

`N/collect.cpp:17-33,57-82,85-111`, `N/signatures.cpp:358-361,401-409`, `N/context.cpp:368-374`. Both drivers report NX0303 at lines 2 and 4 and omit `bad` on line 6.

```nex
struct S {}
struct S {
 x: u8
 x: u8
}
fn f(){ bad() }
```

The later type loses its binding, but collection still enters its fields. A duplicate field sets the package signature flag before the later pass skips the type. This conflicts with plan D8 read together with D9. Compare `U/names_signature_test.cpp:300-313` for repeated generics and parameters. **Fix** — After diagnosing a duplicate type, skip collection of its children consistently for structs, enums and interfaces. Expect the type duplicate then the body NX0301. Keep real field failures on the retained type signature-fatal. Pin symbol and use changes on these invalid inputs.

## Medium

### C5 · A Windows drive becomes part of a standalone module

`D/package_load.cpp:304-312,384-390`, `U/package_command_test.cpp:730-741`. In the external C: working directory with `stem.nex` containing `pub const x = 1`, both drivers' `check --emit=interface C:stem.nex` printed `module C:stem`. The file stem is `stem`. The helper removes slash prefixes but does not recognize a drive-relative path. **Fix** — Derive the stem from the native filename using platform path semantics. Keep the original argument bytes for diagnostic paths. Compare ordinary, drive-relative, absolute, dotted and hidden names and preserve POSIX colons. The existing Windows code-page limitation is documented in `docs/contracts/diagnostics-json.md:134` and is a separate decision.

### C6 · The throw exception propagates through arbitrarily many calls

`N/body_walker.cpp:162-164,174-180,275-276`, `N/body_names.cpp:154-156,202-207`, `U/names_body_test.cpp:817-851`. Both drivers accept `enum E { a }\nfn f() { throw E.nope()() }`. The plan limits later-rule deferral to a path or a call of a path. Here the thrown value is a call of another call. Confirmed behavior, interpretation subject to the intended NX0503 boundary. **Fix** — Carry a one-call allowance through parentheses, consume it at the outer call, and require NX0301 at the inner missing member. Keep `throw E.nope`, `throw E.nope()` and known static methods unchanged. Confirm that boundary before changing diagnostics.

### C7 · Built-in signature data falls short of the spec (E3)

`N/builtins.hpp:15-36`, `N/builtins.cpp:31-47`, `U/names_builtins_test.cpp:104-120`. The table can express `File.open` as static and throwing, but cannot distinguish `take close` from a read method or describe its parameter modes. The test only checks representable facts. Spec line 205 asks for modes. **Fix** — Decide between completing appendix metadata with a table-driven test and explicitly deferring it by amending the spec. Avoid introducing mode or type checking here.

### C8 · The corpus cannot express the actual NX0306 location (E1)

`tests/e2e/run_corpus_case.cmake:136-153,246-249`, `U/package_command_test.cpp:207-218`, `U/module_path_test.cpp:70-77`. The runner accepts only numbered errors and reads `range.start.line`. A package with `src/my-file.nex` produces a null range. With that file and the header `//! expect: NX0306 src/my-file.nex:1` in an external fail case, CMake stopped at line 246 with `got NULL` while looking up `start`. A green corpus therefore does not prove that code end to end. **Fix** — Subject to E1, admit a path-only form for this code in the contract, lint and runner. Assert a null range, exact file, one error and status 1. Add negative controls for wrong file, non-null range and another code.

### C9 · Three open language choices must stay explicit

| Evidence at this revision | Risk and proposed resolution |
|---|---|
| `N/declared_types.cpp:315-321`, `interface I {\n static fn make() -> S\n}\nstruct S { n: u8 }\nfn f(i: I) { i.nope() }` passes | E4a. Decide whether an interface is a legal value type. Until then keep `unknown_receiver` even for a typo. If legal, define member lookup and add positive and negative tests. |
| `N/body_names.cpp:104-119` vs `N/types.cpp:52-69`, `struct T {}\nfn f<T>(x: T) { let y = T.nope }` gives NX0301 against the struct. `U/names_generic_test.cpp:87` covers unshadowed generics. | E4b and precedence. Pin both shadowed and unshadowed outcomes. Retain the plan's generic fallback pending a ruling on expression order. A future false positive is a hypothesis. |
| `N/signatures.cpp:264-274,307-313`, `interface I {}\nimpl I for [u8; 4] {\n fn f() {}\n fn f() {}\n}` passes | E4c. The reference and plan exempt arrays, spec line 111 names only type arguments. Either align the spec or define concrete array identity before rejecting duplicates. Do not equate every array by its hidden built-in ID. |

### A1 · Several owners encode the same semantic decisions

* `N/types.cpp:31-35` and `N/body_names.cpp:32-36` duplicate the six type kinds. The import-target branch at `types.cpp:58-67` recurs at `body_names.cpp:104-113`. Compare `U/names_import_test.cpp:498-562` for poison and visibility order. **Fix** — Share a private predicate and a lookup result that distinguishes absent, poisoned and resolved. Keep the caller's precedence separate.
* `N/signatures.cpp:247-274`, `N/declared_types.cpp:265-282` and `N/render.cpp:340-398` read targets independently. Rendering builds its own alias cache after the resolver's is destroyed. `U/names_render_test.cpp:223-280` deliberately separates the public target from the written alias. **Fix** — Share the iterative terminal and cycle rules behind private accessors. Keep printed spelling and public-target tests distinct. Avoid retaining phase tables just for printing.
* `N/resolve.cpp:34-50`, `U/names_diagnostic_work.hpp:38-48` and `U/names_generic_work.hpp:33-41` have different stage sequences. The generic helper omits cycles and always visits bodies, even after a rejected signature. Its current valid workloads do not demonstrate a wrong result. **Fix** — Use one internal through-bodies function and inspect that state before finalization. Add a cycle plus rejected signature control.

### L1 · The pinned tidy gate fails

One full clang-cl Release compile-database run with clang-tidy 23.1.7 and the project's warnings-as-errors configuration reported 54 errors across 15 files in 99 translation-unit checks (15 diagnostics in the resolver and 39 in tests). These are confirmed gate failures. Optional-access warnings are not demonstrated crashes. Use the existing tests and require clean tidy without changing the warning configuration.

| File and line | Evidence and proposed fix |
|---|---|
| `N/bodies.cpp:37,170-171`, `N/signatures.cpp:26,73,146`, `N/types.cpp:53`, `N/imports.cpp:20` | Include-cleaner reports indirect generic types and an unused utility header. Include `generic_scope.hpp` directly where used and remove unused includes. Pass the mutable scope owner explicitly at bodies:170 and drop the ineffective move of a trivial scope at signatures:146. |
| `N/context.cpp:187,266,392` | Redundant lambda parameter list and const-correctness findings. Remove the empty list, make the pending pointee const and take the path store explicitly for mutation. |
| `N/cycles.cpp:95,104,115,172` | Three unchecked optional reads and one do-while. Express entered-node order and queued distance as checked values, loop until the root is popped and keep source-order ties. Ring and chain depth tests passed. |
| `tests/e2e/corpus_double.cpp:46,118-187` | Missing direct declaration for `_dupenv_s` and checker cognitive complexity 33 against 25. Isolate CRT access and include its declaring header for the active toolchain. Split fixture parsing, mutation and rendering. At lines 131,185-212 replace throwing numeric conversion and stream insertions with checked conversion and formatted output, keeping deliberately invalid outputs intact. |
| `U/names_collect_test.cpp:406`, `U/names_body_test.cpp:1120`, `U/names_diagnostic_test.cpp:52,80,103,210,272,293` | Test-body complexity 32, 26 and 35/31/33/49/27/31 respectively. Extract input builders and assertion helpers for the ordered uses, untruncated errors and limit notes. Keep the independent expected list and discovery names. |
| `U/names_body_test.cpp:1129,1133,1320,1342`, `U/names_generic_depth_test.cpp:5,11` | Two growing push loops, two constant naming failures and unused fixture/format includes. Project the mapped words into vectors, name the arrays `kUses` and `kTexts`, remove unused headers. |
| `U/names_declared_type_test.cpp:496`, `U/names_generic_test.cpp:133,145,159,176,356,400,415,460,502` | Guard `field.parent` with a fatal assertion before reading. Six generic test bodies score 30/53/31/33/37/34. Extract setup and counter checks, avoid temporary concatenation, reserve known capacity and use size-typed factors in the expected count. |
| `U/names_import_test.cpp:555,582,669` | Two redundant string round trips and complexity 31. Pass views directly and extract the cycle assertion shared by both orders. |
| `U/package_command_test.cpp:469,618,644,680,684,701,703,709,711,714` | Complexity 31 and 29, throwing static vector initialization, do-loops, three vector growth loops and missing direct `FileId` header. Use constexpr test data with local mutable copies, reserve known sizes, include `support/source_map.hpp`, and extract permutation checks preserving all 720 orders each. |

### P1 · Many small files spend most of the measured time in the loader

`D/package_load.cpp:141-167,255-300`, `N/identifier.cpp:26-41,54-58`, `D/check.cpp:195-210,251`, `N/package.cpp:9-12`. On modules1000 the read phase took 92.041 / 90.964 ms and 27,076 allocations. It includes enumeration, conversion, identifier lexing, sequential status/open/seek/read, source indexing and ordering. The driver sorts twice for different keys, then `make_package` repeats module order after parsing. The trace does not apportion read time between OS calls, lexing and indexing. **Hypotheses to test** — Count those separately. Try reusing validated metadata or avoiding the third sort only if attributable. A bounded read experiment must preserve snapshot ownership, byte-sorted error publication, link policy and per-file limits. No concurrency recommendation from this baseline alone.

### P2 · Long declarations amplify allocation count and repeated lookup

`N/context.cpp:312-336,443-450`, `N/signatures.cpp:333-354,389-408`, `N/declared_types.cpp:226-259`, `N/bodies.cpp:109-123`. For 20,000 long constants resolution made 160,261 allocations vs 120,261 for the short control. The difference is 40,000 calls, 640,000 retained bytes and 1,280,000 additional peak bytes in this phase. Collection owns a symbol spelling and copies it into an ordered map. Both scans of module items ask for declaration IDs, and constant collection and evaluation query them again. Timing differences mix key length, source size and storage. **Hypotheses** — Borrow validated source spellings only in transient indexes, keep result strings owned, and separately test carrying IDs through the constant work list. Count lookup calls before changing the index design.

### P3 · The semantic cap limits output but leaves substantial transient storage

`N/context.hpp:38-42,89-105`, `N/context.cpp:255-283,368-389`, `N/cycles.cpp:197-212`, `N/imports.cpp:89-95`. Each distinct miss keeps a map entry and a report whose variant must fit a full diagnostic. Repeats of one missing name already collapse. Distinct failures still sort together before truncation, and cycle and ambiguity messages are built eagerly. At 20,000 distinct errors and limit 1,000, body work retained 6,792,838 additional bytes before ordering. Public resolution peaked at 11,368,453 additional requested bytes and retained 972,993. `U/names_diagnostic_test.cpp:52-103,210-255` guards repeated and distinct cases. **Hypothesis** — Separate rare full payloads from sortable pending keys. Keep earliest replacement, all failed uses, the rejection flag and the exact first omitted location. A heap capped before deduplication would get these wrong. There is no promise of constant memory.

### P4 · Scratch work scales with the whole package or with every root

`N/bodies.cpp:26-33,234-248` constructs two full sets of expression facts sequentially, including one when no signature length exists. On errors20000, lengths alone peaked 1,120,126 bytes above entry and kept zero. `N/types.cpp:204`, `N/render.cpp:138` allocate work vectors per type root. Names20000 gave 20,026 signature allocations and 20,027 interface allocations. `N/bodies.cpp:119`, `N/body_walker.cpp:20-23`, `N/local_scopes.cpp:10` also set up a fresh walker per constant. **Hypotheses** — First skip only the empty length work after initializing declared types. Test per-walk reusable stacks separately. Instrument call sites before attributing all allocations to a container. Retaining high-water capacity across phases can increase peak memory.

### M1 · Source compatibility and integration with slice 3

Compared `main` to `refactor/slice-3` at `738f76a` plus the uncommitted `D:\nex\compiler\frontend\syntax.hpp` (blob `eec7eb51a897a5a2df95c28ef962878b996a17b9`). Slice 4 edits no frontend file. The **only shared tracked path** at inspection was `tests/unit/CMakeLists.txt`. Slice 3 changes the word experiment near base lines 224–244 to read `detail/lexer_words.hpp` and changes its expected error. Slice 4 adds registration near base lines 17, 30 and immediately after 244 (`U/CMakeLists.txt:21-24,37-64,263-312`). Adjacent edits risk lost coverage even if Git merges cleanly. Retain the new input and message, every names/driver test, labels, timeouts and both word controls. Verify with a clean configure and the discovered test list.

Direct include inventory from the changed C++ files follows. The slice 3 plan at `D:\nex\docs\plans\slice-3-refactor.md` in the other checkout describes future work, not additional completed changes.

| Frontend header | Slice 4 consumers and risk | Merge check |
|---|---|---|
| `syntax.hpp` | `N/{package,resolution,context,body_walker,declared_types,signatures,types}.hpp:4-7`, `N/{bodies,body_names,body_walker,collect,context,cycles,declared_types,imports,render,signatures,types}.cpp:3-6`, `U/names_collect_test.cpp:3`, `U/names_signature_test.cpp:4`. Slice 3 moves IDs, nodes and declarations into three detail headers. IDs become aliases of `Id<Tag>`. Live edits put the arenas in a tuple. `ParsedModule` owns the tree by value, `SymbolSite` and `DeferredNode` embed IDs and use comparisons. Stale objects risk layout and linkage mismatch. | Keep the public include. Rebuild all consumers together. Check variant alternatives, aggregate `.index`, typed comparisons, counts, `items`, unwrapping, attributes, node accessors, `span`, file revisions and list order/lifetime. Run every depth suite and both emit forms. |
| `lexer.hpp`, `token.hpp` | `N/identifier.cpp:3-4,26-41` requires exactly one full-width `ident` and EOF. The moved word classifier can change package names and NX0306 without a header diff. | Run identifier, manifest, module-path and both keyword controls, including contextual words, reserved words and underscore. Never import the private word table. |
| `parser.hpp` | `D/check.cpp:4,195-211`, `U/names_fixture.hpp:6,43-66` rely on `parse`, error type, diagnostic order and movable trees. Planned parser splits can affect grouping, recovery and span endpoints. | Compare parse digests, clean trees, rejected packages and multi-file syntax limits before any names comparison. Check new translation units are linked in every preset. |
| `diagnostic_list.hpp`, `syntax_codes.hpp` | `N/resolve.hpp:4,16-18`, `N/context.cpp:3-5,243-265`, `D/check.cpp:3,267`, `U/names_fixture.hpp:5,44`. The latter code header is included directly only by context. The same NX0105 wording is maintained separately in `compiler/frontend/diagnostic_list.hpp:98-107`. | Compare default 1,000, 0, 1, ties, singular/plural and first-omitted locations. Keep syntax per file and semantics per package. |
| Transitive only | `compiler/frontend/syntax.hpp:49-50` brings `list_view.hpp` and `tree_storage.hpp`. The render tests use `U/names_render_test.cpp:6,25-28` → `U/parse_fixture.hpp:5-14` and syntax support for a repository path. Corpus execution also invokes the syntax dump twice (`tests/e2e/run_corpus_case.cmake:260-275`). | Validate temporary views, reverse iteration and rebuilt spans. Retain the dump checker and corpus stamps. A standalone test path helper could remove the fixture dependency. |

There is no direct dependency on parser depth, recovery or a private frontend header. The six public includes match the implementation plan's allowlist, which expands the spec's four names. The remaining slice 3 parser, test-wiring and storage work is a **prospective** risk. Slice 3 plan lines 104–110 also propose editing `docs/architecture.md` and taking the next ADR number. Preserve the slice 4 target row at `docs/architecture.md:62-65` and reserve 0011 for names when integrating. No textual conflict is asserted for future changes.

## Low

### A2 · Public and internal storage boundaries are wider than needed

`N/package.hpp:4-23`, `N/resolution.hpp:6,56-75,120-155`, `N/resolve.hpp:4-18`, `N/context.hpp:70-107`. `Package` owns the trees. The public resolution also owns names and paths, and exposing syntax IDs requires the whole syntax header. `Context` owns its tables but exposes mutable map internals through a pointer even under a const context. `N/bodies.cpp:170-181` opens another frame for defaults after `N/signatures.cpp:182-201` built the struct frame. `U/names_generic_test.cpp:455-460` explicitly expects two sets of 400 entries plus method generics. `FnInfo::self_generic` is written at `N/signatures.cpp:149` and only printed by `U/names_signature_test.cpp:154`. **Fix** — Retain the public shapes, lifetime and dense IDs. Give each phase a narrow private query or mutation API. Preserve the field until its removal is approved. Reuse an existing scope only after measuring the tradeoff. Never forward-declare a concrete ID over slice 3's aliases.

### A3 · Large units mix concerns

`N/context.cpp:65-123,125-283,312-525` (528 lines) mixes initialization, report formatting, ordering and namespaces. `N/render.cpp:136-174,340-416,495-516` (518) includes both writers. `N/signatures.cpp:26-45,236-329,415-449` (451) combines signature traversal, impl policy and queries. `D/package_load.cpp:77-168,254-301,403-444` (447) combines binary input, walking and errors while `D/check.hpp:43-81` declares input machinery. The loader includes the command header at `D/package_load.cpp:6`. Tests include `U/names_body_test.cpp:507-553,1088-1126,1216-1271` (1,375 lines). **Fix** — Move by responsibility and keep entry points. Start with diagnostic policy, driver input and focused tests. Avoid a file split solely to meet a line count. Review long switches separately from high branching complexity.

### L2 · Manual C++23 idiom checks beyond tidy

* `U/names_generic_test.cpp:72-80` takes a read-only `const std::string& label` for assertion output. Use `std::string_view`. Keep the terminated C argument exception explained at `tests/e2e/corpus_double.cpp:39-46`.
* `N/bodies.cpp:37-45` constructs only values. Make this helper `constexpr noexcept` with a compile-time check. `N/signatures.cpp:68-97,126-138` passes the updated scope out by reference. Return the scope and parameter IDs together, with an explicit discard of unused results for interface signatures. Keep mutation of real sinks like `Context`.
* `N/builtins.hpp:16-22`, `N/declared_types.cpp:64-70` use the empty string for absence of a thrown type. Model the optional explicitly if E3 is taken up, with an API compatibility decision. `U/names_fixture.hpp:77-99` represents no range with zero. Use optional position data if E1 adds path-only fixtures.
* `N/context.cpp:190-240` exhausts the closed enum then fabricates an empty NX0301. Replace the impossible fallback with `std::unreachable()` only while the domain remains internal and closed. Keep open inputs checked.

## Checks that constrain the plan

* **Direction** — `N/CMakeLists.txt:4-25` and `D/CMakeLists.txt:9-22` point down through names, frontend and support. No resolver file I/O, platform headers, LLVM, new third-party dependencies, compiler-language extensions or added suppressions found in the diff. The test double uses an MS CRT API behind a platform guard, separately flagged by tidy. The existing SDK suppression at `D/native_path_windows.cpp:3-12` predates the slice and has a reason.
* **Depth and order** — Work stacks at `N/body_walker.cpp:49-61`, `N/types.cpp:204-224,256-288`, `N/imports.cpp:219-233`, `N/cycles.cpp:84-120,165-209`, `N/declared_types.cpp:346-372` and `N/render.cpp:136-174,344-381`. No unbounded resolver recursion found. Tests include 100,000-module rings and re-exports (`U/names_import_depth_test.cpp:29-65`), 100,000 statements, catch, binary and member chains (`U/names_body_depth_test.cpp:48-91`), generic, alias, constant, diagnostic and render depth. No hash iteration controls output. Successful enumeration is sorted by relative path before reading and by module before parsing, then diagnostics by module, offset and discovery sequence (`D/package_load.cpp:269-300,317-324`, `N/context.cpp:255-258`). Order controls at `U/package_command_test.cpp:541-711` passed. **Low hypothesis** — `D/package_load.cpp:259-268,275-280` returns the first iterator error before sorting. Different failing directories could change its OS reason. Inject two different errors in reversed enumeration order before deciding on a stable root error policy.
* **Limits** — `D/check.cpp:70-80,119-124,263-272`, `D/package_load.cpp:117-136,404-437`. Both drivers on C4 kept two errors for 0 and 18446744073709551615, one plus NX0105 for 1, and rejected 18446744073709551616 with status 2. Reads have an individual 32-bit offset bound. Reading diagnostics and aggregate package sizes are uncapped. **Low hypothesis** — `N/context.cpp:67,313`, `N/signatures.cpp:30`, `N/imports.cpp:248-250` narrow package counts or iterate them in 32 bits. No exhaustion was attempted. Check ID construction with a small injected maximum before defining an overflow diagnostic. Avoid an arbitrary language limit or treating the error cap as an input memory bound.
* **Recorded choices** — Preserve the binding-cycle poison rule (`U/names_import_test.cpp:669-689`), trailing separator normalization (`U/package_command_test.cpp:742-767`), written impl aliases (`U/names_render_test.cpp:223-280`) and their related locations and output until explicitly changed. Test history alone cannot prove every historical test failed first.

### Verification on this snapshot

* Strict Release driver builds on both compilers linked `tools/nex/nex.exe` without reported compiler warnings. clang-cl also linked the tests. `format-check` reported `clang-format --dry-run --Werror on every project source` with no finding.
* The clang-cl selection reported `99% tests passed, 2 tests failed out of 619` including 27 slow tests. Both failures said `cannot make the junction`. A separate permitted rerun of just those two reported `100% tests passed, 0 tests failed out of 2`. Combined, 615 passed and four skipped. The skips were `CheckCommand.NonRegularFileIsNx0001` and the three package symlink tests (directory, dangling manifest and dangling source). The 106 corpus stamps, gates, runner controls and four emit goldens were covered. No six-preset, Debug, Linux or MSVC CTest gate is claimed.
* clang-cl `/Zs` with `D:\nex\compiler` first on the include path, followed by slice 4's `compiler` and `tools`, returned 0 for `body_walker.cpp`, `render.cpp`, `signatures.cpp`, `types.cpp`, `context.cpp`, `identifier.cpp` and `check.cpp`. This was a syntax-only smoke test of the live header, without linking mixed trees.

## Release baseline

Windows x64 10.0.26300, Ryzen 5 5600 (6 cores, 12 logical CPUs), 17,102,323,712 bytes visible RAM. CMake 4.3.3, Ninja 1.13.2, Node 26.15.0, clang-cl 23.1.7 and MSVC 19.51.36257, MSVC 14.51.36231 STL, dynamic CRT, C++23 preview, Release `/O2 /Ob2 /DNDEBUG /MD`, test hardening on. Builds, tests and tidy were sequential batches, each at most three jobs. Measurements were between tests and the header/tidy checks. The external monitor checked for compiler, build, linker, CTest and tidy processes before starting and polled 323 times during the batch at roughly 150 ms intervals. No overlap detected. No cold-cache or isolated-machine claim.

### Reproduction

From the slice 4 root, with the x64 14.51 developer environment, LLVM 23.1.7 on PATH and existing preset dependency trees. The external local workspace for this audit is `C:\Users\negexx\.codex\visualizations\2026\12\18\01a287fa-bd13-75b3-bc25-9eb662848351\s4`. Probe source, generator, build scripts, stdout hashes and raw `report.csv` are there only. The repository has no probe dependency. Commands below use PowerShell with `$t` set to that absolute path. MSVC needed embedded debug information after C1902 in CMake's compiler check.

```powershell
$env:CMAKE_BUILD_PARALLEL_LEVEL = 3
$env:CTEST_PARALLEL_LEVEL = 3
$env:VCPKG_MAX_CONCURRENCY = 3
foreach ($p in 'clang-cl','msvc') {
    $extra = @()
    if ($p -eq 'msvc') { $extra += '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded' }
    cmake --preset "$p-release" -B "$t/$p" -DVCPKG_MANIFEST_INSTALL=OFF "-DVCPKG_INSTALLED_DIR=$PWD/build/$p-release/vcpkg_installed" @extra
    cmake --build "$t/$p" -j 3 --target nex
}
cmake --build "$t/clang-cl" -j 3 --target format-check
cmake --build "$t/clang-cl" -j 3
ctest --test-dir "$t/clang-cl" -j 3 --output-on-failure -R 'Names|Package|CheckCommand|Manifest|Identifier|ModulePath|nex_emit|nex_dangling|nex_corpus|nex_gate|nex_runner|NativePath'
ctest --test-dir "$t/clang-cl" -j 2 --output-on-failure -R '^nex_dangling_'
node "$t/gen.cjs"
& "$t/compile.cmd"
& "$t/monitor.ps1"
node "$t/validate.cjs"
node "$t/summary.cjs"
& "$t/cross.cmd"
```

`cross.cmd` runs the separate header smoke check then `cmake --build "$t/clang-cl" -j 3 --target tidy -- -k 0`. Run the monitor with visibility of system processes. Run the junction tests with permission to make junctions. Correctness repros used `node "$t/cases.cjs" clang-cl` and `msvc` and direct commands above.

Every generated directory is named by family plus size, with LF files under `src`, manifest `[package]\nname = "bench"\n`, and zero-based, five-digit counters. Modules are `mNNNNN.nex` with `pub const x: u8 = 1`. Imports replace each except the last with `pub import mNEXT.{x}`, a linear re-export chain. Names and short use one `m.nex` with `pub const long_constant_name_NNNNN: u8 = 1` or `pub const cNNNNN: u8 = 1` per line. Errors place one ` missingNNNNN()` per line in `fn f(){` … `}`. Line puts all `, badNNNNN` arguments after 1 in one `fn f(){ print(1…) }`. The commands from the external directory were `<compiler>/tools/nex/nex.exe check --emit=interface <clean>`, `check --json errors20000` and `check --max-errors=0 line2000`.

### Wall time, fresh processes

One warm-up then five measured runs per compiler, alternating compiler order. Node's monotonic clock around synchronous spawn includes startup, pipes and exit. Times in ms are median [min, max]. CLI runs were at the largest sizes. Status 0 for clean, 1 for errors. SHA-256 of the populated stream agreed across runs and compilers. Raw byte lengths agreed with the phase probes.

| Package | clang-cl | MSVC | Output bytes |
|---|---:|---:|---:|
| modules1000 | 107.32 [102.26, 116.06] | 107.38 [103.63, 129.62] | 32,000 |
| imports1000 | 107.12 [106.50, 112.69] | 107.77 [103.68, 118.77] | 37,994 |
| names20000 | 63.84 [57.83, 72.11] | 66.91 [65.22, 79.83] | 820,009 |
| short20000 | 53.70 [52.64, 55.42] | 59.46 [56.76, 65.71] | 460,009 |
| errors20000 | 34.43 [33.22, 40.61] | 36.28 [34.32, 50.69] | 382,849 |
| line2000 | 26.45 [25.33, 27.17] | 37.64 [36.16, 39.29] | 849,389 |

### Phase measurements

External `probe.cpp` includes the unchanged driver `check.cpp` to call internal helpers and links the four matching Release libraries. `<compiler>-time.exe <package>` measures `load_path`, `parse_modules` plus `make_package`, public `resolve`, rendering into a string, and destruction. No output pipe or command parsing inside these phases. Time is median steady-clock ms, one warm-up plus five fresh processes. Peak WS is the median Windows `PeakWorkingSetSize` in MiB **through** the phase, cumulative and sampled at its end. It cannot be subtracted to measure per-phase demand.

Separate `<compiler>-count.exe <package>` builds use replacement global C++ new/delete including arrays, sized deletes and aligned allocations. One warm-up then three fresh processes. Calls count allocations, retained is signed change in live requested bytes, peak is maximum live requested bytes **above phase entry** in that phase. This excludes CRT-internal, OS, stack, allocator padding and bookkeeping bytes. Counts and byte columns were identical across all three runs and both compilers. Net changes sum to zero after destruction. Time and WS pairs are clang-cl / MSVC. Each process runs one workload. Only the runs without allocation instrumentation supplied timing evidence.

| Package | Phase | ms | Peak WS MiB | Calls | Retained B | Peak B |
|---|---|---:|---:|---:|---:|---:|
| modules1000 | read | 92.041 / 90.964 | 6.05 / 6.03 | 27076 | 268506 | 400897 |
|  | parse | 1.308 / 1.623 | 6.92 / 6.94 | 12001 | 920039 | 920163 |
|  | resolve | 1.826 / 1.611 | 8.05 / 8.05 | 17455 | 375278 | 901789 |
|  | print | 0.230 / 0.241 | 8.05 / 8.05 | 1020 | 45697 | 76215 |
|  | destroy | 0.338 / 0.366 | 8.05 / 8.05 | 0 | -1609520 | 0 |
| imports1000 | read | 95.393 / 90.807 | 6.03 / 6.02 | 27076 | 268506 | 400897 |
|  | parse | 1.292 / 1.677 | 6.84 / 6.88 | 13000 | 876083 | 876207 |
|  | resolve | 1.419 / 1.517 | 8.01 / 7.99 | 11550 | 416081 | 912747 |
|  | print | 0.189 / 0.189 | 8.01 / 7.99 | 21 | 45697 | 76215 |
|  | destroy | 0.364 / 0.357 | 8.01 / 7.99 | 0 | -1606367 | 0 |
| names20000 | read | 1.401 / 1.214 | 6.43 / 6.42 | 49 | 940550 | 940790 |
|  | parse | 8.534 / 10.889 | 10.87 / 10.92 | 113 | 3671019 | 6683985 |
|  | resolve | 34.655 / 34.835 | 19.56 / 19.64 | 160261 | 4354365 | 10605966 |
|  | print | 3.914 / 4.267 | 19.56 / 19.64 | 20027 | 1170158 | 1950317 |
|  | destroy | 1.073 / 1.075 | 19.56 / 19.64 | 0 | -10136092 | 0 |
| errors20000 | read | 1.154 / 1.258 | 5.90 / 5.90 | 49 | 400558 | 400798 |
|  | parse | 5.202 / 9.464 | 9.98 / 10.02 | 112 | 3882160 | 5570838 |
|  | resolve | 16.905 / 13.916 | 18.06 / 18.00 | 21255 | 972993 | 11368453 |
|  | print | 1.044 / 1.342 | 18.06 / 18.00 | 1 | 384439 | 384439 |
|  | destroy | 0.261 / 0.256 | 18.06 / 18.00 | 0 | -5640150 | 0 |

An additional `detail` argument measured individual resolver stages by replaying `resolve.cpp:35-50` with marks, under the same run counts. These medians are from different processes and need not sum to the public measurement. Selected rows below explain the optimization candidates.

| Package and stage | ms | Calls | Retained B | Peak B |
|---|---:|---:|---:|---:|
| imports1000, link | 0.344 / 0.391 | 2071 | 68775 | 119511 |
| imports1000, cycles | 0.186 / 0.207 | 3059 | 0 | 147243 |
| names20000, collect | 11.264 / 10.080 | 80056 | 7327946 | 8648121 |
| names20000, signatures | 11.715 / 13.747 | 20026 | 764719 | 1274562 |
| names20000, lengths | 0.249 / 0.436 | 3 | 0 | 560126 |
| names20000, bodies | 9.164 / 10.488 | 60032 | 0 | 2337683 |
| errors20000, lengths | 0.155 / 0.233 | 3 | 0 | 1120126 |
| errors20000, bodies | 11.637 / 10.366 | 20084 | 6792838 | 11352670 |
| errors20000, order | 1.601 / 1.713 | 1019 | -1238409 | 290142 |

### Scaling check

Phase medians in ms at 1×, 2×, 4×. The smaller packages used the same time and allocation probes, without detailed replay or CLI timing.

| Phase and first size | clang-cl | MSVC |
|---|---|---|
| Read 250 modules | 25.315 → 46.103 → 92.041 | 24.716 → 46.640 → 90.964 |
| Resolve 250 imports-family modules | 0.468 → 0.776 → 1.419 | 0.452 → 0.890 → 1.517 |
| Resolve 5,000 long names | 7.191 → 14.678 → 34.655 | 8.143 → 15.389 → 34.835 |
| Resolve 5,000 short names | 6.466 → 12.345 → 27.115 | 7.655 → 14.661 → 30.827 |
| Resolve 5,000 distinct errors | 3.964 → 6.877 → 16.905 | 3.289 → 6.378 → 13.916 |
| Text render 500 errors on one line, unlimited | 2.373 → 4.323 → 9.532 | 4.406 → 8.581 → 18.632 |

The long-name resolver grew 4.82× / 4.28× for 4× the declarations. Ordered maps and sorts give logarithmic factors. Three sizes on one machine do not establish the cause or a quadratic path. There was no comparable acceleration in the import chain. The text control exercises bounded windows (`compiler/support/text_render.cpp:128-150`). No speedup or memory reduction has been measured.
