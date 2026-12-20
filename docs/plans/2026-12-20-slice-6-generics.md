# Slice 6: Generics with Constraints Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `nex check` checks generic code against its constraints, substitutes the type arguments of generic types, checks declared conformances, and lists the reachable instances, so that no handoff to slice 6 remains.

**Architecture:** Approach A of the spec: the slice 5 walker substitutes and checks in place. One binding state per use covers the parameters of the struct or enum that declares a method (the *owner* positions, first) and the method's own, so receivers, static calls, literals and cases all go through the existing inference of `generics.cpp`. Three new internal parts run over what the walker recorded: constraints and conformance (`constraints.cpp`, `conformance.cpp`), the result conditions of type parameters (`conditions.cpp`) and the instance step (`instances.cpp`). The public tables gain `GenericUse` records for slice 7.

**Tech Stack:** C++23, CMake 3.28+, Ninja, CTest, GoogleTest (vcpkg), clang-format and clang-tidy 23.1.7.

**Spec:** [docs/specs/2026-12-20-slice-6-generics.md](../specs/2026-12-20-slice-6-generics.md). Read it, and [ADR 0012](../decisions/0012-type-checking.md) section 7 and Consequences, before any task. The plan argues from them and does not repeat their rules.

## Global Constraints

- No change under `compiler/frontend/`. No new dependency.
- No walk recurses on the input (clang-tidy `misc-no-recursion` silent, no NOLINT). Substitution, instance reach and condition solving use explicit stacks or worklists.
- Deterministic output: no order depends on an unordered container. Diagnostics go through `detail::report`, which orders them.
- `compiler/names/` and `tools/nex/check.*` change only additively (`refactor/slice-4` touches them): new members, new functions, one new `Emit` value. No rename, no moved code.
- The `TypeKind` enumerators stay. The type tables keep their keys. New public fields are additive.
- The quadratic bounds of slice 5 do not get worse: ADR 0012, Consequences, the three bullets on `Pair<T, T>`, bit-reversed order and "n such calls with n type parameters". Every `AnalysisScaling.*` test keeps its time (CTest `TIMEOUT`), and the `types.lists()`, `types.size()` and `kInstanceMemoryLimit` bounds in `ManyCallsThatEachGiveAnotherInstanceWithManyArguments` and `ManyCallsThatUseInstancesWithManyArguments` stay as written. A bound that fails is a finding for the reviewer, never a number to raise.
- Constraint, view and condition checks per use cost O(constrained positions × log arity), never O(arity): `ManyGenericCallsThatFixManyTypeParameters` has 100,000 uses of 100,000 arguments.
- C++ follows [cpp-style](../contracts/cpp-style.md). Tests first; a test states the final behaviour of the slice, never a transitional one. Messages are free text; tests match code, module and line.
- Builds, tests and tidy use at most 3 parallel jobs. Windows shell with `vcvars64.bat` run, `VCPKG_ROOT` set, LLVM 23.1.7 tools first on `PATH`. Never push or merge.
- Commit (bash), never writing git config:

  ```bash
  git -c user.name="Never" -c user.email="dagdaguihamza1@gmail.com" commit -m "<message>" -m "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>"
  ```

**The gate** (every C++ task, after its tests pass):

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug --parallel 3
ctest --preset quick-clang-cl-debug -j 3
ctest --preset clang-cl-debug -j 3 -R nex_corpus
cmake --build --preset clang-cl-debug --target format-check
```

Expected: no warning, every test passes, no `format-check` finding. A task that edits `analysis_scaling_test.cpp` also runs `ctest --preset clang-cl-debug -j 3 -R AnalysisScaling` (label `slow`, not in the quick preset). `tidy` runs only in Tasks 8 and 16.

**The red step.** Build first (`cmake --build --preset clang-cl-debug --parallel 3`), then run the named tests with `ctest --preset clang-cl-debug -j 3 -R <regex>`. A build that fails because the thing under test does not exist is a red result. A new source or test file is added to its `CMakeLists.txt` in the step that creates it.

**Fixtures.** Use `analysis_fixture::type_check`, `type_errors` and `codes_in_body` (`tests/unit/analysis_fixture.hpp`) and `names_fixture::Reported{code, module, line}`. Every fixture is a program that is valid under the final rules except for the one mistake it tests: a generic function that returns a bare parameter takes it `take` or declares `T: Copy` (Task 12 makes the other form NX0404).

## Review Focus

1. A bad type argument written once and then used through members and methods (`fn f(b: Box<f64>)` with `struct Box<T: Ordered>`, then `b.v`, `b.get()`): one NX0601, at the written type. Test: Task 11, `AnalysisConstraints.AWrongTypeArgumentIsReportedWhereItIsWritten`.
2. Interface, type and conformance in three modules (`impl lib.Reveal for records.Account` in `main`): privacy is judged from `main`, so a private `secret` is NX0302 and a `pub` one is accepted. Test: Task 10, `AnalysisConformance.PrivacyIsJudgedFromTheDeclaringModule`.
3. A generic body with an unjustified `<`, called with `u8`, `u16` and a struct: one NX0404 in the body and nothing at the calls. Test: Task 12, `AnalysisGenericBodies.ABodyIsCheckedOnceWhateverCallsIt`.
4. An argument that is already wrong (`min(x, "a".nope)`, `id(missing)`): no NX0601, NX0602, NX0405 or instance after the first diagnostic. Test: Task 11, `AnalysisConstraints.AnArgumentInErrorIsNotCheckedAgain`.
5. The same package checked twice, and with its modules loaded in the other order: byte-identical `--emit=instances` output. Test: Task 14, `CheckCommand.EmitInstancesIsTheSameOnEveryRun`.

## Decisions this plan takes where the spec leaves a choice

Binding for every task. Tasks 8 and 16 record them in ADR 0014 (`docs/decisions/0014-generics.md`).

| # | Decision |
|---|---|
| S1 | One binding state per use. `GenericSignature` covers a function, a method, a struct, an enum, an enum case and an interface method. Positions `0 .. owner_count-1` are the parameters of the struct or enum that declares the method or case, in its `<...>` order; the declaration's own follow. A method call pre-binds the owner positions from the receiver's arguments (non-tentative, `Side::argument`), a static call through an alias from the alias's type, and else they are inferred with the rest. `Callee::substituted`, `Walker::seen` and `Walker::depends` go. |
| S2 | A struct literal is a call of a constructor whose parameters are the given fields in literal order and whose result is the struct over its own parameters; a defaulted field that is not given is no argument. Its signature is memoized by struct and field order. |
| S3 | A binding state is made from an argument list without a walk: lists and binding arrays have the same node shape for the same length (`kFanout`), so `Walker::state_of(ListRef)` converts node by node, memoized per node. |
| S4 | A parameter that nothing fixes is NX0405 at the call, literal or case, once per use, and is bound to `error`: the use's type keeps what the others fix. |
| S5 | After a generic call is solved, every argument expression whose recorded type holds `handed_off` is filled from the substituted parameter (`TypeTable::filled`), down through parentheses, array elements and spreads, `match` arms, `some`/`ok`/`err` and user case payloads, and struct literal fields. Nothing else is walked. |
| S6 | Methods of an impl whose target has type arguments or is an array live in `DeclaredTypes::exact_methods`, keyed by the exact target type and name. A colliding name (G9) is NX0303 at the impl method's name. A static method that only such an impl has, named through the bare generic type (`S.extra()`), is NX0301. |
| S7 | Constraints and the view rule are checked at the use for the positions that the use binds itself: all positions of a function, literal, case or static call; the own positions of a method called on a receiver (the receiver's type was checked where it was written). A written type is checked where its argument list is written, not where an alias names it. One diagnostic per use: NX0602 first, else NX0601 for the first failing position and constraint. |
| S8 | Inside a generic body, a value of type `T` that no constraint justifies is treated as a concrete type the construct does not take, with NX0404 for operators, conditions, `for` bounds, indexes and the arguments of `print`, `expect.equal` and conversions (spec, Inside a generic body). `?`, `catch` and `match` keep the code they give a concrete non-result or caseless type. `get` on a non-`Copy` `T` keeps NX0401 (`require_copy_element`). A `catch` block whose success is `T` must give a value: `T` is never `void`. |
| S9 | Result conditions: the body of a generic declaration is checked once more for result handling with every value of a bare type parameter counted as a result; its drops become `Drop` records, never reports. A worklist propagates conditions through the recorded `GenericUse` bindings. A use that binds a conditioned parameter to a `Result` is NX0501 with the first drop as related location. For a struct's or enum's parameter this is reported once per module and type instance, at its first use in the source; for a function's or method's own parameter, at every use. |
| S10 | Uses belong to the innermost generic region that holds their span: a generic function, a method of a generic struct or with own parameters, a generic struct or enum. A use in no generic region is a root use. The instance step reaches from root uses, FIFO, roots in module and source order. An instance is `(declaration, combined argument list)`; a use whose arguments hold `error` is no instance. |
| S11 | Instance lines: `fn <module>.<name><args>`, `method <module>.<Type><args>.<name><own args>`, `type <module>.<Type><args>`, arguments spelled module-qualified and cut by `TypeTable::spell` at `kMaxSpelledLength`. Sorted by text; equal lines get ` #1`, ` #2`, ... in the order first reached. |
| S12 | A call through a constraint records `GenericUse{declaration = interface method, type_arguments = [receiver type], arguments = own}`. The instance step resolves it on the substituted receiver to the implementing method. |
| S13 | Receiver `none` equals `read`, and parameter mode `implicit_read` equals `read`, when signatures are compared. |

## Files

| File | Holds |
|---|---|
| `compiler/analysis/analysis.hpp` | `GenericUse`, `ModuleTypes::generic_uses` and `generic_types`, `Instance`, `Analysis::instances`, `render_instances`, `TypeTable::spell(..., bool qualified)`. Handoffs removed in Task 15 |
| `compiler/analysis/walker.hpp`, `generics.cpp`, `substitution.cpp` | Combined signatures, `state_of`, list substitution, use records, fill pass |
| `compiler/analysis/aggregates.cpp`, `calls.cpp`, `expressions.cpp`, `patterns.cpp` | Members, static calls, literals, cases, patterns over substituted types |
| `compiler/analysis/constraints.{hpp,cpp}` | Constraints of a parameter, `Copy`/`Ordered`/interface satisfaction, view-bearing types, `check_use` |
| `compiler/analysis/conformance.{hpp,cpp}` | The conformance table, signature comparison, implementing-method lookup |
| `compiler/analysis/conditions.{hpp,cpp}` | Result conditions and their solver |
| `compiler/analysis/instances.cpp` | The instance step and `render_instances` |
| `compiler/names/queries.{hpp,cpp}`, `builtins.{hpp,cpp}` | `constraints_of`, `interface_methods`; built-in modes |
| `tools/nex/check.cpp` | `--emit=instances` |
| `tests/unit/analysis_generic_types_test.cpp`, `analysis_constraints_test.cpp`, `analysis_conformance_test.cpp`, `analysis_generic_bodies_test.cpp`, `analysis_generic_results_test.cpp`, `analysis_instances_test.cpp` | One test file per rule group |

---

# Pull request 1: Generic types

## Task 1: Built-in receiver and parameter modes

The orchestrating session implements this one now (slice 7 waits for it). It is listed so later tasks can name it.

**Files:**
- Modify: `compiler/names/builtins.hpp`, `compiler/names/builtins.cpp`
- Test: `tests/unit/names_builtins_test.cpp` (`NamesBuiltins.MembersHaveTheReceiverAndParameterModesOfTheReference`)

**Interfaces:**
- Produces: `names::BuiltinMember` gains `Receiver receiver{};` (`Receiver::none` for a field; `static_fn`, `read`, `edit` or `take` for a method) and `std::span<const AccessMode> modes;` parallel to `params`. The analysis keeps passing `modes = {}` for built-ins, so view forming does not change.

- [ ] **Step 1: The table-driven test** asserts one line per member, `"<type>.<member> <receiver> <modes...>"`, against the reference's described signatures: `str.len -`, `str.bytes read`, `View.get read read`, `Buffer.clear edit`, `Buffer.try_reserve edit read`, `Buffer.push_reserved edit take`, `Buffer.try_push edit take`, `File.open static read`, `File.close take`, `[T; n].get read read`, `expect.error read read read`, `expect.equal read`; and `modes.size() == params.size()`, `is_static == (receiver == static_fn)`, `method == (receiver != none)`.
- [ ] **Step 2: Red, implement, gate, commit** `feat(names): receiver and parameter modes of built-in members`.

## Task 2: The recorded type arguments of generic uses

**Files:**
- Modify: `compiler/analysis/analysis.hpp`, `walker.hpp`, `generics.cpp`, `substitution.cpp`, `declarations.cpp`
- Create: `tests/unit/analysis_generic_types_test.cpp`; register it in `tests/unit/CMakeLists.txt` with `nex_add_analysis_test`

**Interfaces:**
- Produces (public, `analysis.hpp`):

```cpp
// The type arguments of one use of a generic declaration (spec, What slice 7 sees).
struct GenericUse {
    names::SymbolId declaration;  // a function, method, struct, enum, or an interface method
                                  // called through a constraint
    ListRef type_arguments;  // of the struct or enum that declares the method or case, or of the
                             // struct or enum itself; through a constraint, the one receiver type;
                             // empty for a function
    ListRef arguments;       // the declaration's own, in the order of its <...>
};
// ModuleTypes gains:
std::map<std::uint32_t, GenericUse> generic_uses;   // by ExprId.index: a call, a struct literal, a case
std::map<std::uint32_t, GenericUse> generic_types;  // by TypeId.index: a written type of a generic
                                                    // struct or enum, aliases included
```

- Produces (internal): `GenericSignature` gains `std::uint32_t owner_count{};` and `ListRef declared;` (its parameters in position order). `[[nodiscard]] ListRef Walker::substitute(const Inference& from, ListRef list, Unbound unbound);` (wraps `substitute_list`). `void Walker::record_use(ExprId at, const Inference& inference);` writes `generic_uses` from `substitute(inference, declared)` split at `owner_count`. `type_of_written` records `generic_types` for every written type whose type is a struct or enum with arguments.

- [ ] **Step 1: Failing tests** in `analysis_generic_types_test.cpp`, with a helper `spelled(const Typed&, ListRef) -> std::vector<std::string>` (spell each argument) and `use_at(const Typed&, line) -> GenericUse` (the one entry of `generic_uses` whose expression begins on that line of `main`):

```cpp
TEST(AnalysisGenericTypes, AGenericCallRecordsItsTypeArguments) {
    const Typed typed = type_check({{.path = "main",
        .text = "fn first<A, B>(take a: A, b: B) -> A { return a }\n"
                "fn f(x: u8, y: bool) {\n    _ = first(x, y)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse use = use_at(typed, 3);
    EXPECT_TRUE(spelled(typed, use.type_arguments).empty());
    EXPECT_EQ(spelled(typed, use.arguments), (std::vector<std::string>{"u8", "bool"}));
}
TEST(AnalysisGenericTypes, AWrittenGenericTypeRecordsItsArguments) {
    // struct Box<T> { v: T } and fn g(b: Box<u8>) {}: generic_types holds the TypeId of
    // Box<u8> with type_arguments {"u8"} and no arguments; `type B = Box<u16>` holds {"u16"}.
}
```

- [ ] **Step 2: Red.** `-R AnalysisGenericTypes`: the build fails (`generic_uses` does not exist).
- [ ] **Step 3: Implement.** The declared list is made once per signature. `finish_generic_call` calls `record_use`. Nothing else changes behaviour.
- [ ] **Step 4: Gate, commit** `feat(analysis): record the type arguments of generic uses`.

## Task 3: Members and methods of generic structs

**Files:**
- Modify: `compiler/analysis/walker.hpp`, `generics.cpp`, `substitution.cpp`, `aggregates.cpp`, `calls.cpp`, `expressions.cpp`
- Test: `tests/unit/analysis_generic_types_test.cpp`; edit `analysis_generics_test.cpp`, `analysis_aggregates_test.cpp`, `analysis_expressions_test.cpp` rows that expected `generic_member` for a struct field or method

**Interfaces:**
- Consumes: Task 2 `GenericSignature::owner_count`, `declared`, `record_use`.
- Produces: `generic_signature(SymbolId)` answers for every method of a generic struct (S1) and for struct and enum symbols. `[[nodiscard]] ArrayRef Walker::state_of(ListRef arguments);` (S3, memoized per list node, iterative). `[[nodiscard]] ArrayRef Walker::receiver_state(const GenericSignature& signature, TypeRef receiver);` memoized by `(signature.symbol, receiver arguments)`; for `owner_count == own.size()` it is `state_of` directly. `[[nodiscard]] TypeRef Walker::member_type(TypeRef receiver, names::SymbolId field);` memoized by pair. `Walker::member` returns substituted types; a bare field in an impl for `Box<u8>` takes `body_.self_type`.

- [ ] **Step 1: Failing tests** (all in `main`; lines are of the whole text):

| Test | Program | Expected |
|---|---|---|
| `AGenericFieldHasTheTypeOfItsArgument` | `struct Box<T> { v: T }` · `fn f(b: Box<u8>) -> u16 {`, `return b.v`, `}` | `NX0504` line 3 |
| same | `let x: u8 = b.v` · `let x: bool = b.v` in `fn f(b: Box<u8>)` | clean · `NX0401` |
| `AMethodOfAGenericStructIsSubstituted` | `struct Box<T: Copy> {`, `v: T`, `fn get() -> T { return self.v }`, `}` · `fn f(b: Box<u8>) {`, `let x: u8 = b.get()`, `let y: bool = b.get()`, `}` | `NX0401` line 7 only |
| `TheReceiverFixesTheOwnerAndTheCallItsOwn` | `kMethods` of `analysis_generics_test.cpp` with `take` returns · `let x: u16 = b.put(true, 2)` with `b: Box<u8>` · `let y: u16 = Box.of(true, 2)` | `NX0401` at `true` (line of the first) · clean |
| `SelfInAGenericBodyKeepsItsParameters` | `fn again(k: K) { let n: u8 = self.put(k, 1) }` in `Box<K>` | clean, and `generic_uses` at that call has `type_arguments == {"K"}`, `arguments == {"u8"}` |
| `ABareFieldInAnImplForAnInstance` | `interface Get { fn get() -> u8 }` · `struct Box<T> { v: T }` · `impl Get for Box<u8> {`, `fn get() -> u8 {`, `let b: bool = v`, `return 0`, `}`, `}` | `NX0401` line 6 |
| `AFieldOfAGenericStructJoinsAsAnyValue` | ADR 0012 gap: `struct Z<T> { a: [T; 2] }` · `fn f(z: Z<u8>, x: [u8; 2], y: [u8; 3]) {`, `var w = z`, `w.a = x`, `w.a = y`, `}` | `NX0401` line 5 |

Rewrite `AnalysisGenerics.AGenericMethodOfAGenericStructIsPartlyHandedOff` as `TheReceiverFixesTheOwnerAndTheCallItsOwn` above and delete it; change the `generic_member` rows for struct members in the three files to their checked outcome.
- [ ] **Step 2: Red** `-R "AnalysisGenericTypes|AnalysisGenerics|AnalysisAggregates|AnalysisExpressions"`.
- [ ] **Step 3: Implement.** Remove `Callee::substituted`, `seen`, `depends` and `dependent_`; `unify_leaves` no longer skips receiver parameters. `ManyUsesOfAMethodOfAGenericStructWithManyParameters` must stay within its timeout: `receiver_state` is the reason it does.
- [ ] **Step 4: Gate plus `-R AnalysisScaling`, commit** `feat(analysis): substitute the parameters of generic structs in members and methods`.

## Task 4: Cases, patterns and exhaustiveness of generic enums

**Files:**
- Modify: `compiler/analysis/aggregates.cpp` (`case_of`, `context_case`, `path_case`, `note_generic_case` removed), `patterns.cpp`, `calls.cpp` (`begin_case_call`)
- Test: `tests/unit/analysis_generic_types_test.cpp`; edit `analysis_match_test.cpp`, `analysis_aggregates_test.cpp`, `analysis_results_test.cpp` rows that expected `generic_literal` for a case of a known enum type

**Interfaces:**
- Consumes: Task 3 `state_of`, `generic_signature` for case symbols (`owner_count` = all, params = payload, result = the enum over its parameters).
- Produces: `CaseUse::payload` views `std::map<std::pair<names::SymbolId, TypeRef>, std::vector<TypeRef>> case_payloads_` (stable). A case of a known enum type records a `GenericUse` with `declaration` = the enum.

- [ ] **Step 1: Failing tests**

| Test | Program | Expected |
|---|---|---|
| `APayloadHasTheTypeOfItsArgument` | `enum Box<T> { full(T), empty }` · `let b: Box<u8> = .full(1)` · `let c: Box<u8> = .full(true)` · `let d: Box<u8> = .empty` | clean · `NX0401` · clean |
| `APatternBindsTheSubstitutedPayload` | `fn f(b: Box<u8>) -> u16 {`, `match b { .full(v) => { return v }, .empty => { return 0 } }`, `}` | `NX0504` line 2 |
| `ExhaustivenessLooksIntoGenericPayloads` | ADR 0012 section 7: `enum Box<T> { full(Option<T>), empty }` · `fn f(b: Box<u8>) {`, `match b { .full(.some(v)) => {} }`, `}` | `NX0402` line 3 |
| same, covered | arms `.full(.some(v))`, `.full(.none)`, `.empty` | clean |
| `ACaseThatHoldsADifferentTypeIsRejected` | ADR gap: `fn f(x: [u8; 2], y: [u8; 3]) {`, `var z: Option<[u8; 2]> = .some(x)`, `z = .some(y)`, `}` | `NX0401` line 3 |

- [ ] **Step 2: Red** `-R "AnalysisGenericTypes|AnalysisMatch|AnalysisAggregates|AnalysisResults"`.
- [ ] **Step 3: Implement.** `ManyUsesOfAGenericCaseWithManyPayloadTypes` stays linear: the payload vector is made once per `(case, type)`.
- [ ] **Step 4: Gate plus `-R AnalysisScaling`, commit** `feat(analysis): substitute generic enum payloads in cases and patterns`.

## Task 5: Inferred type arguments, unfixed parameters and the fill pass

**Files:**
- Modify: `compiler/analysis/walker.hpp`, `generics.cpp`, `sources.cpp` (shapes of literals, cases, static calls), `aggregates.cpp` (`begin_literal`, `finish_literal`, `literal_of_no_struct`), `calls.cpp` (`begin_static_call`), `results.cpp` (none of `unfixed_parameter` left)
- Test: `tests/unit/analysis_generic_types_test.cpp`; edit `analysis_generics_test.cpp`, `analysis_scaling_test.cpp`

**Interfaces:**
- Consumes: Tasks 3 and 4.
- Produces: the generic-call functions (`begin_generic_call`, `arrange_generic_call`, `continue_generic_call`, `solve`, `finish_generic_call`, `agree_arguments`) take `std::span<const ExprId> arguments` instead of `const Call&`. `const Constructor& Walker::constructor(names::SymbolId structure, std::span<const names::SymbolId> fields);` with `struct Constructor { GenericSignature signature; std::vector<TypeRef> params; TypeRef result; };` (S2). `void Walker::fill_arguments(std::span<const ExprId> arguments, std::span<const TypeRef> filled);` (S5). `HandoffReason::unfixed_parameter` and `generic_literal` are no longer produced.

- [ ] **Step 1: Failing tests**

| Test | Program (with `struct Box<T> { v: T, fn of(take t: T) -> Box<T> { return Box { v: t } } }`, `enum Two<T> { one(T), none }`, `type Bytes = Box<u8>`) | Expected |
|---|---|---|
| `ALiteralInfersItsArguments` | `let b: Box<u16> = Box { v: 1 }` · `_ = Box { v: true }` · `let b = Box { v: 1 }` · `let b: Box<u8> = Box { v: true }` | clean · clean · `NX0405` · `NX0401` |
| `ACaseInfersItsArguments` | `_ = Two.one(true)` · `let t = Two.one(1)` · `_ = Two.none` | clean · `NX0405` · `NX0405` |
| `AStaticCallInfersTheOwnersArguments` | `let b: Box<u8> = Box.of(1)` · `_ = Box.of(true)` · `let b: Bytes = Bytes.of(1)` | clean ×3 |
| `AParameterThatNothingFixesIsNX0405` | `fn none<T>() {}` · `none()` · `fn first<T>(take v: [T; 0]) {}` · `first([])` · `fn make<T>() -> Option<T> { return .none }` · `let o = make()` then `take(o)` with `fn take(o: Option<u8>) {}` | `NX0405` · `NX0405` · `NX0405` at `make()` only |
| `NoRecordedTypeHoldsHandedOff` | `fn pick<T>(take a: T, take b: T) -> T { return a }` · `_ = pick([Option.none], [Option.some(1)])` · `_ = pick(Option.none, Option.some(1))` | clean, and no entry of `expressions` holds `handed_off` (`types.has_handed_off`) |

Rewrite `AnalysisGenerics.WhatIsUnfixedGoesWithEveryType`, `UnfixedParameterIsHandedOff`, `AUserGenericStructIsHandedOff`, `AReceiverInACycleOfConstantsIsTypedOnce` (now one NX0701 and two NX0405) to their checked outcome.

Scaling (`analysis_scaling_test.cpp`), same programs, new expectations:
- `ManyCallsOfAGenericFunctionWithManyTypeParameters`, `ManyContextArgumentsAgainstALongParameterType`: `diagnostics.size() == kDefaultMaxDiagnostics + 1`, handoff lines deleted.
- `ManyCallsThatEachGiveAnotherInstanceWithManyArguments`: `diagnostics.size() == kDefaultMaxDiagnostics + 1`; the handoff line deleted; the `lists()` and `size()` bounds and `expect_distinct_instances` unchanged (S4 keeps position 0 distinct).
- `ManyCallsThatUseInstancesWithManyArguments`: `expect_given` and `expect_nested` expect `TypeKind::error` where they expected `handed_off`; the handoff line and the `Open`/`open` declarations go, and `W` becomes `Many<[u8; 1], u8, ...>`; bounds unchanged.

- [ ] **Step 2: Red** `-R "AnalysisGenericTypes|AnalysisGenerics|AnalysisScaling"`.
- [ ] **Step 3: Implement.** A literal of a non-generic struct does not go through inference (`ManyLiteralsOfAStructWithManyFields`). An unfixed position is reported from `tally(inference.state).fixed < own.size()` and bound to `error` before `generic_result`.
- [ ] **Step 4: Gate plus `-R AnalysisScaling`, commit** `feat(analysis): infer the arguments of generic types, NX0405 for unfixed parameters`.

## Task 6: Methods of impls for exact types

**Files:**
- Modify: `compiler/analysis/declarations.{hpp,cpp}` (`declare_impl`), `aggregates.cpp` (`member`, `value_member`), `calls.cpp` (`begin_static_call`), `expressions.cpp` (`unresolved_path`)
- Test: `tests/unit/analysis_generic_types_test.cpp`; edit `analysis_generics_test.cpp` (`AStaticMemberOfAGenericImplIsHandedOff`, `AMemberFromAnArrayImplIsHandedOff`), `analysis_aggregates_test.cpp` (the `View<u8>` impl block)

**Interfaces:**
- Produces: `DeclaredTypes::exact_methods` — `std::map<std::pair<TypeRef, std::string_view>, names::SymbolId>` (S6); `Queries::generic_impl_supplies` is no longer called by the analysis. `HandoffReason::generic_impl_member` is no longer produced.

- [ ] **Step 1: Failing tests** (`interface I { fn extra() -> u8 }`, `interface S { static fn make() -> u8 }`, `struct Box<T> { v: T }`)

| Test | Program | Expected |
|---|---|---|
| `AnImplForAnInstanceIsFoundOnThatTypeOnly` | `impl I for Box<u8> { fn extra() -> u8 { return 0 } }` · `fn f(a: Box<u8>, b: Box<u16>) {`, `let x: u8 = a.extra()`, `_ = b.extra()`, `}` | `NX0301` at `extra` of line 4 only |
| same, arrays and built-ins | `impl I for [u8; 2] {...}` with `a.extra()` on `[u8; 2]` and on `[u8; 3]`; `impl I for Buffer<u8>` | clean · `NX0301` · clean |
| `AStaticMethodOfAnInstanceIsReachedThroughAnAlias` | `impl S for Box<u8> { static fn make() -> u8 { return 0 } }` · `type Bytes = Box<u8>` · `let v: u8 = Bytes.make()` · `_ = Box.make()` | clean · `NX0301` |
| `AnImplMethodMayNotTakeTheNameOfAnotherMember` (G9) | `impl I for Box<u8> { fn v() -> u8 { return 0 } }` (field `v`) · `impl L for Buffer<u8> { fn len() -> usize { return 0 } }` · two impls for `Box<u8>` that both declare `extra` | `NX0303` at the impl method's name, each once; for the two impls, at the later |

- [ ] **Step 2: Red, implement, gate, commit** `feat(analysis): methods of impls for exact types (G9)`.

## Task 7: Lengths and assertions that slice 5 could not evaluate

**Files:**
- Modify: `compiler/analysis/requirements.cpp`, `constants.cpp`, `walker.cpp` (`array_length`), `types.cpp` (`open_length` stays in `TypeData`, only no longer produced)
- Test: `tests/unit/analysis_generic_types_test.cpp`; edit `analysis_constants_test.cpp` (the `unevaluated_constant` expectations), `analysis_closure_test.cpp` (its handoff-coverage helper for `unevaluated_constant`), `analysis_arrays_test.cpp`

**Interfaces:**
- Produces: `HandoffReason::unevaluated_constant` is no longer produced; `TypeData::open_length` is never set. A helper `expect_closed(const Typed&)` in `tests/unit/analysis_fixture.hpp`: no recorded expression, binding or segment type holds `handed_off` and none `has_open_length`.

- [ ] **Step 1: Failing tests**

| Test | Program (`struct Open<T> { n: T }`, `const open: Open<usize> = Open { n: 2 }`) | Expected |
|---|---|---|
| `ALengthThroughAGenericFieldIsEvaluated` | `fn f(a: [u8; open.n]) {`, `let b: [u8; 3] = a`, `}` · same with `[u8; 2]` | `NX0401` line 2 · clean, `expect_closed` |
| `AnAssertThroughAGenericFieldIsEvaluated` | `comptime assert(open.n == 3)` · `== 2` | `NX0703` · clean |
| `TheKnownGapsOfSliceFiveAreRejected` | each example of ADR 0012 Consequences, gap 5, with `h` replaced by `open.n`-sized arrays and generic fields: `var u = z` then `z = x`, `u = y`; `var z = [h]`, `z[0] = x`, `z = [y]`; `[h, 300, byte]`; `[h, [1, 2][0], true]` | `NX0401` once each, at the second value |

- [ ] **Step 2: Red, implement, gate, commit** `feat(analysis): evaluate the lengths and assertions left open by slice 5`.

## Task 8: Pull request 1 gate

**Files:**
- Create: `docs/decisions/0014-generics.md` (status proposed; S1 to S6, the generic-types half of the spec)
- Modify: `docs/architecture.md` (the analysis section: substitution, use records), `docs/language/reference.md` (fields, payloads, inference and impls of generic types), `docs/contracts/diagnostic-codes.md` (NX0303 for G9, NX0405 for unfixed parameters)

- [ ] **Step 1:** Grep `HandoffReason::(generic_literal|generic_impl_member|unfixed_parameter|unevaluated_constant)` in `compiler/` and `tests/`: Expected: no producer left; enumerators stay until Task 15.
- [ ] **Step 2:** Full run: `ctest --preset clang-cl-debug -j 3` (slow included). Expected: all pass.
- [ ] **Step 3:** `cmake --build --preset clang-cl-debug --target tidy --parallel 3 -- -k 0`. Expected: no finding. Fix findings in place.
- [ ] **Step 4:** `format-check`, then commit `docs: ADR 0014 for generic types; tidy`. The pull request is opened by the orchestrating session.

---

# Pull request 2: Constraints

## Task 9: Constraint names, interface signatures and NX0604

**Files:**
- Modify: `compiler/names/queries.{hpp,cpp}` (additive)
- Create: `compiler/analysis/constraints.{hpp,cpp}`; add to `compiler/analysis/CMakeLists.txt`
- Modify: `compiler/analysis/context.hpp` (a `ConstraintMemo constraints;` member), `declarations.{hpp,cpp}` (`declare_interface` keeps its types), `walker.cpp` (`check_bodies`, `unchecked`)
- Test: `tests/unit/names_queries_test.cpp`; create `tests/unit/analysis_constraints_test.cpp`

**Interfaces:**
- Produces (`nex_names`):

```cpp
// The constraints written on a generic parameter, in order: each an interface or a built-in
// constraint (Copy, Ordered). A path that resolved to neither is left out.
[[nodiscard]] std::vector<SymbolId> Queries::constraints_of(SymbolId generic_param) const;
// The method signatures of an interface, in the order written.
[[nodiscard]] std::vector<SymbolId> Queries::interface_methods(SymbolId interface) const;
```

- Produces (`nex_analysis`, internal): `DeclaredTypes::interface_methods` — `std::map<names::SymbolId, FnTypes>`; `generic_signature` answers for interface methods. In `constraints.hpp`:

```cpp
struct ParamConstraints {
    bool copy{};
    bool ordered{};
    std::vector<names::SymbolId> interfaces;  // in the order written
};
[[nodiscard]] const ParamConstraints& constraints_of(Context& context, names::SymbolId generic_param);
```

- [ ] **Step 1: Failing tests.** `NamesQueries.ConstraintsAndInterfaceMethodsAreInWrittenOrder` (`fn f<T: Ordered + I + Copy>`: `Ordered`, `I`, `Copy`; `interface I { fn a()  static fn b() }`: `a`, `b`). In `analysis_constraints_test.cpp`:

| Test | Program | Expected |
|---|---|---|
| `ANameThatIsNoConstraintIsNX0401` | `struct P { x: u8 }` · `fn f<T: P>(take x: T) {}` · `struct Q: P {}` · `impl P for Q {}` | `NX0401` at `P` in each, three |
| `DeclaringOrderedOrCopyIsNX0604` | `struct V: Ordered { x: u8 }` · `impl Copy for V {}` | `NX0604` line 1, `NX0604` line 2 |

Edit `AnalysisAggregates.AConstraintThatIsNoInterfaceIsHandedOff` and `AnalysisGenerics.InterfacesAreHandedOff` (the `impl Q for P` row) to NX0401.
- [ ] **Step 2: Red, implement, gate, commit** `feat(analysis): constraint names, interface signatures, NX0604`.

## Task 10: Conformance

**Files:**
- Create: `compiler/analysis/conformance.{hpp,cpp}`; add to CMake
- Modify: `walker.cpp` (`check_item` checks instead of `unchecked`), `declarations.cpp` (receivers of methods from syntax)
- Test: create `tests/unit/analysis_conformance_test.cpp`; edit `analysis_generics_test.cpp` (`InterfacesAreHandedOff`), `analysis_aggregates_test.cpp`, `analysis_expressions_test.cpp` (their `unchecked_interface` rows)

**Interfaces:**
- Consumes: Task 1 `BuiltinMember::receiver`, `modes`; Task 6 `exact_methods`; Task 9 `interface_methods`, `constraints_of`.
- Produces (`conformance.hpp`):

```cpp
// Whether the type declares the interface: a generic parameter by its constraints, a struct or
// enum by its conformance clause or an impl for its symbol, an instance, array or built-in type by
// an impl for that exact type. A broken conformance still counts.
[[nodiscard]] bool conforms(Context& context, TypeRef type, names::SymbolId interface);
// The method that implements the interface method for the type: of its body, of an impl, or a
// built-in member (Target::builtin_member). nullopt where none matches.
[[nodiscard]] std::optional<Target> implementation(Context& context, TypeRef type,
                                                   names::SymbolId interface_method);
// Checks every declared conformance: NX0603, NX0302, NX0303 (spec, Conformance).
void check_conformances(Context& context);
```

- [ ] **Step 1: Failing tests** (`interface Closable { take fn close() throws(IoError) }` with `import std.fs.{File, IoError}`)

| Test | Program | Expected |
|---|---|---|
| `FileIsClosable` | `impl Closable for File { }` | clean |
| `ABuiltInMethodWithTheWrongModeIsNX0603` | `interface C { fn close() throws(IoError) }` · `impl C for File { }` | `NX0603` at `C` of the impl |
| `AMissingOrDifferentMethodIsNX0603OncePerMethod` | `interface I { fn a() -> u8  fn b(x: u8) }` · `struct P {}` · `impl I for P { fn a() -> u16 { return 0 } }` | two `NX0603` at `I` of the impl (a differs, b missing) |
| `EachPartOfTheSignatureIsCompared` | rows: receiver `edit` for `read`; param `take` for `read`; `u16` param; no `throws`; `fn g<U: Copy>` for `fn g<U>` | `NX0603` each; `read x: u8` for `x: u8` and parameter names differing: clean (S13) |
| `AFieldOrANonCopyGetSatisfiesNoMethod` (G5) | `interface L { fn len() -> usize }` · `impl L for Buffer<u8> {}` · `interface G { fn get(i: usize) -> Option<String> }` · `impl G for Buffer<String> {}` · same with `u8`: `impl G8 for Buffer<u8> {}` | `NX0603` · `NX0603` · clean |
| `ASecondDeclarationIsNX0303` | `struct P: I { ... }` and `impl I for P {}` | `NX0303` at `I` of the impl |
| `PrivacyIsJudgedFromTheDeclaringModule` | modules `records` (`pub struct Account { fn secret() -> u32 { return 42 } }`), `lib` (`pub interface Reveal { fn secret() -> u32 }`), `main` (`import records.{Account}`, `import lib.{Reveal}`, `impl Reveal for Account { }`); then `secret` made `pub`; then the impl moved into `records` | `NX0302` in `main` at `Reveal` · clean · clean |

- [ ] **Step 2: Red, implement, gate, commit** `feat(analysis): check declared conformances`.

## Task 11: Constraints and views at uses

**Files:**
- Modify: `compiler/analysis/constraints.{hpp,cpp}`, `generics.cpp` (`finish_generic_call`), `aggregates.cpp` (literals, cases), `analyze.cpp` (written types: see Step 3), `arrays.cpp` (`is_copy` of a generic parameter)
- Modify: `tests/e2e/run_corpus_case.cmake`: the expected-code pattern becomes `^NX(010[1-3]|030[1-6]|0[4-7][0-9][0-9])$` and its header comment names NX06xx, NX0605 being a limit of this compiler
- Test: `tests/unit/analysis_constraints_test.cpp`

**Interfaces:**
- Produces (`constraints.hpp`):

```cpp
// View, ViewMut, str, a struct or enum that holds one, or an Option or Result of one. Found once per
// type and per list node, iteratively.
[[nodiscard]] bool view_bearing(Context& context, TypeRef type);
[[nodiscard]] bool view_bearing(Context& context, ListRef list);
// S7: NX0602, else NX0601, at `at` for the positions of the use that it binds itself. False when
// one is reported. A position that holds error is skipped.
bool check_use(Context& context, names::ModuleId module, Span at, const GenericUse& use,
               bool owner_from_receiver);
```

- [ ] **Step 1: Failing tests** (`fn min<T: Ordered + Copy>(a: T, b: T) -> T`, `struct Box<T: Ordered> { v: T }`, `interface Shape { fn area() -> u32 }`)

| Test | Program | Expected |
|---|---|---|
| `MinOverOrderedScalars` | `fn f(a: u32, b: usize, c: i8) {`, `_ = min(a, a)`, `_ = min(b, b)`, `_ = min(c, c)`, `}` | clean |
| `MinOverFloatsOrAStructIsNX0601` | `let a: f64 = 1.0` `_ = min(a, a)` · `min(p, p)` with `struct P {}` | `NX0601` at the call, once each |
| `ASatisfiedInterfaceConstraint` | `fn total<T: Shape>(take s: T) -> u32 { return s.area() }` · `struct Sq: Shape { fn area() -> u32 { return 1 } }` · `_ = total(Sq {})` | clean |
| `ConformanceByAccidentIsNX0601` | as above, `struct Sq { fn area() ... }` with no `: Shape` | `NX0601` |
| `TheViewTableOfTheSpec` | `fn f(a: Box<View<u8>>)` · `Box<Option<View<u8>>>` · `Option<View<u8>>` · `Result<View<u8>, IoError>` (with `struct Box<T> { v: T }`) | `NX0602` · `NX0602` · clean · clean |
| `AViewArgumentIsNX0602NotNX0601` | `fn id<T: Copy>(take x: T) -> T` · `let v = id(l[..])` | `NX0602` only |
| `AWrongTypeArgumentIsReportedWhereItIsWritten` | `fn f(b: Box<f64>) {`, `let x: f64 = b.v`, `}` · `type F = Box<f64>` with two parameters of type `F` | one `NX0601` at line 1 · one at the alias |
| `AnArgumentInErrorIsNotCheckedAgain` | `_ = min(x, "a".nope)` · `_ = min(missing_name_typed_error, 1)` | `NX0301` only |
| `ATypeParameterSatisfiesWhatItDeclares` | `fn g<U: Copy>(take u: U) {}` · `fn h<T: Ordered>(take t: T) { g(t) }` · `fn k<T: Copy + Ordered>(take t: T) { g(t) }` | `NX0601` in `h` · clean |

The corpus cases `fail/min_struct_without_ordered.nex` and `fail/generic_over_view.nex` now give their expected codes.
- [ ] **Step 2: Red** `-R "AnalysisConstraints|nex_corpus"`.
- [ ] **Step 3: Implement.** Precompute per declaration the constrained positions; a declaration with none costs O(1) per use. Written types at signature places (ADR 0012, D6: parameter, result, `throws`, field, payload, alias target) are checked after the declarations and the conformance table and before any body; a diagnostic there sets `signatures_rejected`, so no body is checked. Written types inside a body are checked with the body. Add the test `ABadArgumentInASignatureStopsTheBodies`: `fn f(b: Box<f64>) {`, `let y: bool = 1`, `}` gives the `NX0601` alone.
- [ ] **Step 4: Gate plus `-R AnalysisScaling`, commit** `feat(analysis): NX0601 and NX0602 at calls, literals and written types`.

## Task 12: Inside a generic body

**Files:**
- Modify: `compiler/analysis/operators.cpp`, `calls.cpp` (print, expect, conversions, `T.f()`, `Factory.create()`), `aggregates.cpp` (`value_member` on a generic parameter), `expressions.cpp` (`unresolved_path` for `T.f`), `arrays.cpp` (index, `require_copy_element`), `patterns.cpp`, `results.cpp` (`?`, `catch`, return of `T` from a read or edit place), `statements.cpp` (`for`)
- Test: create `tests/unit/analysis_generic_bodies_test.cpp`; edit `analysis_generics_test.cpp` (`AGenericBodyIsHandedOffNotReported`, `AMemberOfAGenericParameterIsHandedOff`, `TheFirstHandoffOfAPathCoversTheRest`), `analysis_aggregates_test.cpp` (`AStaticCallThroughAnInterfaceIsHandedOff` expects one `NX0401` per row; `TheArgumentsOfAStaticCallThroughAnInterfaceAreChecked` expects `{"NX0401", "NX0301"}` and so on), `analysis_operators_test.cpp`, `analysis_results_test.cpp`, `analysis_match_test.cpp`, `analysis_arrays_test.cpp`; and every fixture whose generic function returns a non-`take` bare parameter (fixtures rule above), `analysis_scaling_test.cpp` included

**Interfaces:**
- Consumes: Task 9 `constraints_of`; Task 10 `interface_methods`.
- Produces: `[[nodiscard]] std::optional<FoundMember> Walker::constraint_member(TypeRef parameter, std::string_view name, bool is_static);` — the one interface method of that name that the parameter's constraints give, NX0401 where two give different signatures, NX0301 where none. A call through it records `GenericUse` per S12. `HandoffReason::generic_operation` and `generic_member` are no longer produced.

- [ ] **Step 1: Failing tests** (S8)

| Test | Program | Expected |
|---|---|---|
| `OrderedGivesTheFourComparisons` (G2) | `fn f<T: Ordered>(a: T, b: T) {`, `_ = a < b`, `_ = a >= b`, `_ = a == b`, `_ = a + b`, `}` | `NX0404` line 4, `NX0404` line 5 |
| `WhatNoConstraintJustifiesIsNX0404` | in `fn g<T>(a: T, b: T)`: `_ = a < b` · `if a {}` · `print(a)` · `_ = u32(a)` · `for i in a..b {}` · `_ = -a` | `NX0404` each |
| `ReturningAReadPartNeedsCopy` | `fn id<T>(x: T) -> T { return x }` · `fn id<T: Copy>(x: T) -> T { return x }` · `fn id<T>(take x: T) -> T { return x }` · `struct Box<T> { v: T  fn get() -> T { return self.v } }` | `NX0404` · clean · clean · `NX0404` |
| `GetNeedsACopyElement` | `fn g<T>(b: Buffer<T>) { _ = b.get(0) }` · with `T: Copy` | `NX0401` · clean |
| `MembersComeFromTheConstraints` | `interface A { fn m() -> u8 }` · `fn g<T: A>(x: T) -> u8 { return x.m() }` · `x.n()` · `x.v` · `T.zzz` | clean · `NX0301` · `NX0301` · `NX0301` |
| `TwoConstraintsWithOneNameDiffer` | `interface A { fn m() -> u8 }`, `interface B { fn m() -> u16 }` · `fn g<T: A + B>(x: T) { _ = x.m() }` | `NX0401` |
| `StaticCallsNeedAnImplementation` | `interface F { static fn create() -> u8 }` · `fn g<T: F>() -> u8 { return T.create() }` · `fn h() -> u8 { return F.create() }` · `struct S: F { static fn create() -> u8 { return 1 } }` with `S.create()` | clean · `NX0401` at `create` · clean |
| `ACallThroughAConstraintHandlesItsResult` | `interface C { fn close() throws(IoError) }` · `fn g<T: C>(x: T) { x.close() }` · `fn g<T: C>(x: T) throws(IoError) { x.close()? }` | `NX0501` · clean |
| `ABodyIsCheckedOnceWhateverCallsIt` | `fn lt<T>(take a: T, take b: T) -> bool { return a < b }` · `struct P {}` · calls with `u8`, `u16`, `P {}` | one `NX0404`, in `lt` |

- [ ] **Step 2: Red, implement, gate plus `-R AnalysisScaling`, commit** `feat(analysis): check generic bodies against their constraints`.

## Task 13: Results through type parameters

**Files:**
- Create: `compiler/analysis/conditions.{hpp,cpp}`; add to CMake
- Modify: `compiler/analysis/handling.{hpp,cpp}`, `walker.cpp` (`check_function` passes the bare parameters), `context.hpp` (`std::vector<Drop> drops;`), `analyze.cpp`, `context.cpp` (`report` with related locations)
- Test: create `tests/unit/analysis_generic_results_test.cpp`

**Interfaces:**
- Produces:

```cpp
// handling.hpp
struct Owned {
    names::SymbolId symbol;
    std::optional<TypeRef> condition;  // the bare type parameter it stands for; nullopt: a Result
};
// conditional: the generic parameters whose values count as results here (S9). Their drops are
// added to context.drops and not reported.
void check_handling(Context& context, names::ModuleId module, const FnBody& body,
                    std::span<const Owned> owned = {}, std::span<const TypeRef> conditional = {});
// context.hpp
struct Drop { TypeRef parameter; names::ModuleId module; Span at; };
void report_related(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                    std::string message, std::vector<RelatedLocation> related);
// conditions.hpp
// After the bodies: propagates the drops through the generic_uses and generic_types of every
// module (S9) and reports NX0501.
void solve_conditions(Context& context);
```

- [ ] **Step 1: Failing tests** (`import std.fs.{File, IoError}`; `fn sink<T>(take value: T) { }`)

| Test | Program | Expected |
|---|---|---|
| `AGenericThatDropsItsTIsNX0501AtTheCall` | `fn example(take file: File) {`, `sink(file.close())`, `}` | `NX0501` line of the call, one related location at `sink`'s `}` |
| `ThroughTwoGenerics` | `fn pass<U>(take u: U) { sink(u) }` · `pass(file.close())` | `NX0501` at the `pass` call only |
| `ThroughRecursion` | `fn spin<U>(take u: U, n: u8) { if n > 0 { spin(u, n - 1) } }` · `spin(file.close(), 3)` | `NX0501` at the call |
| `AHandledTIsAccepted` | `fn keep<T>(take value: T) { _ = value }` · `fn give<T>(take value: T) -> T { return value }` · both called with `file.close()`, the second's value then handled with `?` in a `throws(IoError)` function | clean |
| `ANonResultArgumentIsAccepted` | `sink(1)` · `sink(Option.some(file.close()))` | clean · clean (an `Option` is no `Result`) |
| `ATypeInstanceIsReportedOnce` | `struct Box<T> { v: T  fn put(take x: T) {} }` · `fn f(b: Box<Result<u8, IoError>>, take r: Result<u8, IoError>) {`, `b.put(r)`, `}` | one `NX0501`, at the written type |
| `AGenericMethodThroughAConstraintTakesNoResult` | `interface M { fn take_one<U>(take u: U) }` · `fn g<T: M>(x: T, take file: File) { x.take_one(file.close()) }` | `NX0501` at the call |

- [ ] **Step 2: Red.** `-R AnalysisGenericResults`.
- [ ] **Step 3: Implement.** `Collector::Variable` gains `std::optional<TypeRef> condition`; `gives_result` also counts an expression of a conditional parameter type. Index uses by the symbol whose parameters they bind (the declaration, and its parent struct or enum for type arguments); the worklist visits each (use, conditioned position) pair once and reads the argument with `TypeTable::argument` (O(log arity)). The witness of a parameter is its first drop in (module, offset) order.
- [ ] **Step 4: Gate plus `-R "AnalysisScaling|AnalysisHandling"`, commit** `feat(analysis): result conditions through type parameters`.

## Task 14: The instance step and `--emit=instances`

**Files:**
- Create: `compiler/analysis/instances.cpp`; add to CMake
- Modify: `compiler/analysis/analysis.hpp`, `walker.hpp`, `analyze.cpp`, `types.cpp` (`spell` with `qualified`), `tools/nex/check.cpp`, `tools/nex/check.hpp` (comment only)
- Test: create `tests/unit/analysis_instances_test.cpp`; `tests/unit/check_command_test.cpp` (`kUsageLine` and new tests); `tests/unit/analysis_scaling_test.cpp`

**Interfaces:**
- Consumes: Task 2 records, Task 3 `state_of`, Task 10 `implementation`, S10, S11, S12.
- Produces:

```cpp
// analysis.hpp
struct Instance {
    names::SymbolId declaration;  // a function, method, struct or enum of the package
    ListRef type_arguments;       // as in GenericUse
    ListRef arguments;
};
// Analysis gains: std::vector<Instance> instances;  // in the order first reached
inline constexpr std::size_t kMaxInstances = 10'000;
// The lines of --emit=instances (S11), each ending in '\n'.
[[nodiscard]] std::string render_instances(const Analysis& analysis,
                                           const names::Resolution& resolution);
// TypeTable::spell gains `bool qualified = false`: module-qualified struct and enum names.
// walker.hpp
void Walker::list_instances();  // after check_bodies; NX0605 (detail::kInstanceLimit = code<605>)
```

`check.cpp`: `Emit` gains `instances`; `emit_of("instances")`; usage `--emit=interface|deps|instances`; `render_form` takes the `Analysis` and calls `render_instances`. The set is computed on every `nex check`.

- [ ] **Step 1: Failing tests**

| Test | Program | Expected |
|---|---|---|
| `TheExactSetOfAHandCheckedFixture` | module `lib`: `pub fn min<T: Ordered + Copy>(a: T, b: T) -> T {...}`, `pub struct Box<T: Copy> { v: T  pub fn get() -> T { return self.v } }`, `fn unused<T>(take t: T) {}`; module `main`: `import lib.{min, Box}`, `fn f(a: u32, b: Box<u8>) -> u8 {`, `_ = min(a, a)`, `return b.get()`, `}` | `render_instances` equals `"fn lib.min<u32>\nmethod lib.Box<u8>.get\ntype lib.Box<u8>\n"` |
| `CallsInsideInstancesAndThroughConstraintsAreFollowed` | `fn outer<T: Shape>(take t: T) -> u32 { return inner(t) }`, `fn inner<U: Shape>(take u: U) -> u32 { return u.area() }`, `struct Sq<N>: Shape { fn area() -> u32 { return 1 } }`, `fn f() -> u32 {`, `let s: Sq<u8> = Sq {}`, `return outer(s)`, `}` | `fn main.inner<main.Sq<u8>>`, `fn main.outer<main.Sq<u8>>`, `method main.Sq<u8>.area`, `type main.Sq<u8>` |
| `AFieldOfAReachedTypeIsReached` | `struct In<T> { x: T }`, `struct Out<T> { i: In<Option<T>> }`, `fn f(o: Out<u8>) {}` | `type main.In<Option<u8>>`, `type main.Out<u8>` |
| `ARecursionThatGrowsItsTypeStopsAtTheLimit` | `fn grow<T>(take x: T) { grow(Option.some(x)) }`, `fn f(b: u8) { grow(b) }` | one `NX0605` at the inner `grow` call; `instances.size() == kMaxInstances`; no stack overflow |
| `ATypeThatHoldsALargerOneOfItselfStops` | `struct L<T> { next: Buffer<L<Option<T>>> }`, `fn f(l: L<u8>) {}` | one `NX0605` at the field's written type |
| `LongLinesAreCutAndNumbered` | instances whose spellings pass 200 bytes and differ only after it | each line ≤ 200 bytes plus prefix and ` #n`; equal ones numbered 1, 2 in reach order |
| `CheckCommand.EmitInstancesPrintsTheSet` | the first fixture as a package directory | exit 0, `out` is the three lines; with an error elsewhere: exit 1, no lines; with `--json`: usage error `--emit cannot be used with --json` |
| `CheckCommand.EmitInstancesIsTheSameOnEveryRun` | a two-module package run twice, and with the module files written in the other order | byte-identical `out` |

Scaling (new, in `analysis_scaling_test.cpp`): `ManyInstancesUpToTheLimit` (10,000 functions `fn c{i}(x: [u8; {i+1}]) { _ = id(x) }`: no diagnostic, 10,000 instances; one more function: one NX0605 in it), `ManyInstancesWithManyArguments` (`struct Many<A0..A99999> { f: A0 }`, `type W = Many<u8, ...>`, `fn set0<B0..B99999, X>(take m: Many<B0..B99999>, take x: X) -> Many<X, B1..B99999> { return set0(m, x) }`, 4,000 functions `fn c{i}(take m: W, take x: [u8; {i+1}]) { _ = set0(m, x) }`: no diagnostic, every instance distinct, `measured_check` memory bound).
- [ ] **Step 2: Red** `-R "AnalysisInstances|CheckCommand"`.
- [ ] **Step 3: Implement.** Instances are deduplicated by `(declaration, combined ListRef)`; a use's arguments are substituted with `substitute(ListRef)` under the instance's `state_of`, so a new instance costs the path that changed.
- [ ] **Step 4: Gate plus `-R AnalysisScaling`, commit** `feat(analysis): list reachable instances, nex check --emit=instances`.

## Task 15: Remove the handoff list

**Files:**
- Modify: `compiler/analysis/analysis.hpp` (`Handoff`, `HandoffReason`, `Analysis::handoffs` removed; the `TypeKind::handed_off` comment says what it is now: a placeholder of inference), `walker.{hpp,cpp}` (`hand_off`, `unchecked`, `unchecked_`), `context.cpp` (the handoff sort), and every test file that names them: `analysis_dump.hpp`, `analysis_closure_test.cpp`, `analysis_generics_test.cpp`, `analysis_aggregates_test.cpp`, `analysis_arrays_test.cpp`, `analysis_constants_test.cpp`, `analysis_expressions_test.cpp`, `analysis_match_test.cpp`, `analysis_operators_test.cpp`, `analysis_results_test.cpp`, `analysis_scaling_test.cpp`

**Interfaces:**
- Produces: no `Handoff` anywhere. `AnalysisClosure` asserts `expect_closed` (Task 7) for every corpus case that expects `ok`.

- [ ] **Step 1:** Replace each remaining handoff assertion with the checked outcome or delete it where a test only counted handoffs; turn `analysis_closure_test.cpp`'s handoff-coverage check into `expect_closed` over the clean corpus. Run: build. Expected: the build fails while the types still exist (the red step is the removal itself).
- [ ] **Step 2:** Remove the types and their producers. Grep `handoff|hand_off|HandoffReason` in `compiler/` and `tests/`: Expected: none, comments included.
- [ ] **Step 3: Gate plus `-R AnalysisScaling`, commit** `refactor(analysis): remove the handoffs to slice 6`.

## Task 16: Pull request 2 gate: corpus and documents

**Files:**
- Create in `tests/conformance/`: `fail/min_f64.nex` (`NX0601`), `pass/interface_constraint.nex`, `fail/interface_missing_method.nex` (`NX0603`), `fail/conformance_by_accident.nex` (`NX0601`), `fail/declared_ordered.nex` (`NX0604`), `pass/file_closable.nex` (the spec's `Closable` example)
- Modify: `tests/conformance/coverage.txt` (`rule.interface-conformance`, `rule.declared-ordered`), `docs/language/reference.md` (Ordered and Copy constraints, NX0602 for generic structs and enums with the spec's four-row table, conformance and its privacy, body rules, results through type parameters, static calls through an interface name, the instance limit), `docs/contracts/diagnostic-codes.md` (widen NX0302, NX0303, NX0401, NX0404, NX0405, NX0501, NX0601, NX0602; add NX0603, NX0604, NX0605), `docs/decisions/0014-generics.md` (S7 to S13, status proposed), `docs/decisions/0012-type-checking.md` (section 7 and the known gaps point to ADR 0014), `docs/architecture.md`, `docs/roadmap.md`, `docs/specs/2026-12-12-nex-master-plan.md` (the three slice 6 boxes), `docs/backlog.md` (SEM3), `.claude/CLAUDE.md` (corpus count, `--emit=interface|deps|instances`, codes NX0601 to NX0605, "no generic constraint checker" sentences)

- [ ] **Step 1:** Each new corpus case has the header of [the corpus contract](../contracts/conformance-corpus.md); `corpus_lint_corpus` and `ctest -R nex_corpus` pass.
- [ ] **Step 2:** Full run `ctest --preset clang-cl-debug -j 3`. Expected: all pass.
- [ ] **Step 3:** `cmake --build --preset clang-cl-debug --target tidy --parallel 3 -- -k 0`. Expected: no finding.
- [ ] **Step 4:** `format-check`, commit `docs: slice 6 constraints, corpus cases, ADR 0014`.

---

## Self-Review

1. **Spec coverage.** Generic types: Tasks 3 to 7 (fields, methods, payloads, patterns, exhaustiveness: 3 and 4; inference of literals, cases, static calls, aliases, NX0405: 5; exact impls and G9: 6; lengths, asserts, known gaps: 7). Constraints and NX0601/NX0602/NX0604: 9 and 11. Body rules and static calls: 12. Results through type parameters: 13. Conformance, privacy, built-in modes: 1 and 10. Instances and `--emit`: 14. What slice 7 sees: 2 (records), 5 and 7 (`expect_closed`), 15. Documents and corpus: 8 and 16. Delivery: Tasks 1 to 8, then 9 to 16, each part ending in its gate.
2. **Steps.** Every test row names its program and code; every code step names its signature and file.
3. **Types.** `GenericUse` (Task 2) is read by Tasks 11, 13, 14; `state_of` (Task 3) by 5 and 14; `exact_methods` (Task 6) by 10; `constraints_of`, `interface_methods` (Task 9) by 10 and 12; `implementation` (Task 10) by 14; `expect_closed` (Task 7) by 15.
4. **Review Focus.** Each line's test is in its owning task's table.
5. **Proportion.** Bodies are left to the implementer; only signatures, data and test rows are fixed.
