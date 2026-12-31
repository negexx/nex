# Slice 11 plan: C exports and decoder demonstration

Spec: [change record](../changes/slice-11-c-exports.md). Approved on 29 December 2026. Each task starts with its test. Builds and tests run one at a time with `-j 2`, Release presets only.

| # | Task | Files | Check |
|---|---|---|---|
| 1 | Decision record: adapter and trust boundary, codes and their evolution, null and length rules, shapes and names, header, trap effect. Amends ADR 0029; settles views from C input for `View<u8>` only | `docs/decisions/0035-c-exports.md` | Owner approval |
| 2 | Export model and validation. `ir::Module::exports` (function, C name) and `c_signature(module, export)`. Read `throws` from the syntax; check types before `declare_function` drops `void` parameters. Valid exports still report NX1001 until task 3, so no build omits a symbol | `compiler/ir/{ir.hpp,verify.cpp,print.cpp,c_signature.*}`, `compiler/lower/{lower.cpp,lower.hpp,lowerer.hpp,codes.hpp,exports.cpp}`, `tests/unit/{lower_exports_test.cpp,lower_entry_test.cpp,ir_verify_test.cpp}`, `docs/contracts.md` | Unit tests: one accepted case per shape, one rejection per rule with code and span |
| 3 | Adapter: check null `out`, null input with length, length limit; call; read the tag; store `out` only on success. No `nonnull`, `noalias`, `zeroext` or `signext` on parameters | `compiler/llvm/{exports.cpp,function.hpp,emit.cpp}`, `tests/native/{codegen_test.cpp,symbols_test.cpp}` | LLVM verifies in both profiles; symbol is the plain name; one store to `out` |
| 4 | Header text, LLVM-free and deterministic. Unique parameter names, `extern "C"` guard, marker line | `compiler/ir/c_header.*`, `tests/unit/c_header_test.cpp` | Exact expected text, without LLVM |
| 5 | `nex build` writes `.lib` and `.h` in one replacement step, and refuses the cases of EXP-HEADER | `tools/nex/{build.cpp,backend.hpp,backend_llvm.cpp,backend_none.cpp,link.cpp,link.hpp}`, `tests/native/{build_test.cpp,link_test.cpp}` | Both files or neither, with each rename failing in turn; identical bytes twice |
| 6 | Demonstration: exported decoder program, C hosts (contract, trap, view identity, no-access page, allocation hooks), symbol list, IR copy sizes, rejected diagnostic | `tests/conformance/pass/payload_export.nex`, `tests/native/{export_host.c,export_header.cpp,zero_copy_host.c,export_test.cpp,corpus_list.hpp,CMakeLists.txt}` | The acceptance criteria, debug and release |
| 7 | Documents and final gate | `Nex.md`, `docs/{reference.md,architecture.md,roadmap.md,backlog.md}`, the change record | Format, tidy once, full suite in `clang-cl-release` and `clang-cl-native` |

Order: 1, 2, then 3 and 4 (parallel edits, one build at a time), then 5, 6, 7. Task 4 edits the CMake lists after task 2.

Left for later: `ViewMut`, `bool`, wider view elements, `@extern(C)`, `Ptr<T>`, the trap hook, export checks in `nex check`.
