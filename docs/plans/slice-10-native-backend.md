# Plan: slice 10, native backend

Spec and criteria: [change record](../changes/slice-10-native-backend.md). Mode: critical.

## Approach

Prove linking first, then grow code generation behind a differential runner, then the product command. Rejected: `nex build` before the runner, which shows faults only as wrong programs; one large code generation task, because cleanup and aliasing need separate review.

## Choices where the spec is silent

- Without LLVM every `nex build` form ends with status 2, `--emit=ir` included.
- The default output is `<name>.exe` or `<name>.lib` in the current directory, named from the manifest or the file stem.
- Limits: 64 MiB for an expanded constant, 2^31-1 bytes for an object, 512 MiB for the slots of a function.
- New codes: `NX1002` (not supported natively) and `NX1003` (invalid `main`).

## Commands

In a shell with `vcvars64.bat`, `VCPKG_ROOT` and the LLVM 23.1.7 tools first on `PATH`, at most 4 jobs for everything that runs at once.

- **FREE** = `cmake --preset clang-cl-release && cmake --build --preset clang-cl-release -j 4 --target all format-check`
- **NATIVE** = the same with the preset `clang-cl-native`
- **TF(re)**, **TN(re)** = `ctest --preset clang-cl-release` or `clang-cl-native`, `-j 4 -R "re"`
- **TIDY(preset)** = `cmake --build --preset <preset> -j 4 --target tidy -- -k 0`, in gate tasks only

Tests come first in every task. `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails on the development machine because of its PowerShell policy: leave it and name it in gate reports.

**Every task.** No edit in `compiler/analysis`. No download but zlib 1.3.2 and zstd 1.5.7; if vcpkg asks for more, stop and ask. No LLVM type in a header outside `compiler/llvm`. No new `NOLINT` without a row in `cpp-style.md`.

## PR 1: toolchain and probe

**T1. Native preset; `nex_llvm` links.** hard / high.
- Create: `cmake/NexLlvm.cmake`, `compiler/llvm/{CMakeLists.txt,native.hpp,target.hpp,target.cpp}`, `tests/native/{CMakeLists.txt,target_test.cpp}`, `tests/native/wrong_llvm/{CMakeLists.txt,LLVMConfig.cmake,LLVMConfigVersion.cmake}`
- Modify: `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `cmake/NexQuality.cmake`, `tests/CMakeLists.txt`
- Preset `clang-cl-native`: Release, `NEX_ENABLE_LLVM=ON`, `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`, triplet `x64-windows-static-release`, `VCPKG_MANIFEST_FEATURES=native`, `LLVM_DIR=$env{NEX_LLVM_DIR}`; `NexLlvm.cmake` falls back to the package beside the `clang-cl` on `PATH`.
- `find_package(LLVM 23.1.7 EXACT REQUIRED CONFIG)` at the root. Map vcpkg's zlib and zstd to `ZLIB::ZLIB` and `zstd::libzstd_static`. Drop libxml2 and its override. `nex_llvm` has `/GR-` and system includes.
- `NexQuality.cmake` globs `runtime/`. LLVM off: tidy skips `compiler/llvm`, `runtime`, `tests/native`, `*_llvm.cpp` and the T17 files. LLVM on: tidy skips `*_none.cpp`.
- Interface: `enum class Profile : std::uint8_t { debug, release };`, `std::expected<std::unique_ptr<llvm::TargetMachine>, std::string> make_target_machine(Profile);`
- Tests: `NativeTarget.*` (triple, data layout of the architecture doc, generic CPU); `nex_native_wrong_llvm` (another version stops configure).
- Check: NATIVE, TN(`^NativeTarget\.|nex_native_wrong_llvm`). NAT-BUILD.
- Must not: change an LLVM-free preset. **If linking fails, stop the slice and report.**

**T2. Checked addition with a C host.** medium / high. After T1.
- Create: `compiler/llvm/emit.cpp`, `runtime/nex_rt.hpp`, `tests/native/{emit_add.cpp,add_host.c}`
- Modify: `compiler/llvm/{native.hpp,CMakeLists.txt}`, `tests/native/CMakeLists.txt`

```cpp
namespace nex::native {
enum class Form : std::uint8_t { object, assembly, llvm_ir };
struct Probe { ir::FunctionId function; std::string symbol; };  // tests only
struct Options {
    Profile profile{}; Form form{};
    bool entry{};              // the C main adapter; other functions become internal
    std::string path_prefix;   // cut from source paths in traps
    std::vector<Probe> probes; bool trace_calls{};
};
[[nodiscard]] std::expected<std::vector<std::byte>, std::string>
emit(const ir::Module&, const SourceMap&, const Options&);   // error: compiler fault
}
// nex_rt.hpp, extern "C", noexcept
struct RtSite { const char* path; std::uint64_t path_length;
                std::uint32_t begin_line, begin_column, end_line, end_column; };
enum class RtTrap : std::uint8_t { overflow, zero_divisor, index, range, assertion, no_capacity };
[[noreturn]] void nex_rt_trap(RtTrap, const RtSite*);
void nex_rt_report_error(const char* name, std::uint64_t length);
std::uint32_t nex_rt_file_open(const char* path, std::uint64_t length, void** file); // 1: opened
std::uint32_t nex_rt_file_close(void* file);                                         // 1: closed
void nex_rt_file_drop(void* file);
void nex_rt_called(const char* name, std::uint64_t length);                          // scripted only
```
- Verify the LLVM module before emission. A fatal-error handler exits with 70. The C host supplies its own `nex_rt_trap`, exiting with 40. C is enabled in `tests/native` only.
- Tests: `nex_native_add_ok` (`2 3` prints `5`), `nex_native_add_trap` (`2147483647 1` exits 40 with `overflow`).
- Check: NATIVE, TN(`nex_native_add`). NAT-ADD.
- Must not: lower other instructions yet; return an error naming them.

**T3. Driver seam.** easy / medium. After T2.
- Create: `tools/nex/{backend.hpp,backend_llvm.cpp,backend_none.cpp,build.hpp,build.cpp}`, `tests/unit/build_command_test.cpp`
- Modify: `tools/nex/{main.cpp,CMakeLists.txt}`, `tests/unit/CMakeLists.txt`
- Interface: `[[nodiscard]] bool backend_available() noexcept;`, `[[nodiscard]] CheckRun run_build(std::span<const std::string_view> args, std::uintmax_t limit = kSourceSizeLimit);`
- Without LLVM: status 2 naming `NEX_ENABLE_LLVM=ON`. With LLVM, until T19: status 2, "not available yet".
- Check: FREE, TF(`^(BuildCommand|CheckCommand)\.|nex_usage`); NATIVE, TN(`^BuildCommand\.`). NAT-FREE.

**T4. ADR 0027 and gate.** easy / medium. After T3.
- Create: `docs/decisions/0027-native-toolchain.md`. Modify: `docs/architecture.md`, `.claude/CLAUDE.md`, the change record.
- Correct the CRT statement, toolset version, triplet and libxml2 note.
- Check: FREE, NATIVE, the full `ctest` of both, TIDY(both).

## PR 2: LLVM-free IR work

**T5. `check_boundary`.** medium / high.
- Modify: `compiler/ir/{ir.hpp,print.cpp,verify.cpp}`, `compiler/lower/values.cpp`, `tests/ir/eval.cpp`, `tests/unit/{ir_fixture.hpp,ir_print_test.cpp,ir_verify_test.cpp,ir_eval_test.cpp,lower_scalars_test.cpp}`, `docs/language/reference.md`
- Interface: `struct CheckBoundary { SlotId text{}; SlotId offset{}; };`. Traps `range` unless `offset == length` or the byte there is not `10xxxxxx`. An offset past the length is an interpreter fault, as `check_range` comes first.
- `Lowerer::subview` emits it for lower, then upper, just before the `Subview`, when the base is `str`.
- Tests: cuts inside 2, 3 and 4 byte characters; each bound alone; empty slices at 0, the end and the middle; `text[..^1]`; an array view gets none.
- Check: FREE, TF(`^(Ir(Print|Verify|Eval)|Lower.*)\.|nex_emit_ir`). NAT-STR (interpreter).

**T7. Type layout.** medium / high.
- Create: `compiler/ir/{layout.hpp,layout.cpp}`, `tests/unit/ir_layout_test.cpp`. Modify: `compiler/ir/CMakeLists.txt`, `tests/unit/CMakeLists.txt`

```cpp
struct TypeLayout { std::uint64_t size{}; std::uint32_t align{1}; bool too_large{}; };
class Layouts {
public:
    explicit Layouts(const Module& module);   // 64-bit target; the types must verify
    [[nodiscard]] TypeLayout of(TypeId) const;
    [[nodiscard]] std::uint64_t field_offset(StructId, std::uint32_t field) const;
    [[nodiscard]] std::uint32_t tag_bytes(EnumId) const;    // 1, 2 or 4
    [[nodiscard]] std::uint64_t payload_offset(EnumId, std::uint32_t of_case, std::uint32_t position) const;
};
```
- Sizes saturate. Fields keep declaration order. The tag is at 0, then each case's payloads as a struct. An empty struct has size 0 and alignment 1. No recursion.
- Tests, hand written: padding, nested arrays, empty struct, zero-length array, 256 and 257 cases, a wrapping array, an unused huge type.
- Check: FREE, TF(`^IrLayout\.`). NAT-LAYOUT (hand values).

**T6. Entry point and skipped tests.** hard / medium. After T5, T7.
- Create: `compiler/lower/entry.cpp`, `tests/unit/lower_entry_test.cpp`
- Modify: `compiler/ir/{ir.hpp,verify.cpp}`, `compiler/lower/{lower.hpp,lower.cpp,lowerer.hpp,codes.hpp,CMakeLists.txt}`, `tests/unit/CMakeLists.txt`, `docs/contracts/diagnostic-codes.md`
- Interface: `std::optional<FunctionId> Module::entry`; `bool lower::Options::for_build` (default false); `inline constexpr DiagnosticCode kInvalidMain = DiagnosticCode::code<1003>();`
- With `for_build`, test blocks are neither declared nor lowered, and `main` is found and checked. Without it the output is byte-identical to today. The check before lowering is unchanged, so its errors in test blocks are still reported.
- Tests: the three signatures. Rejected: a parameter, a generic, another result type, `-> i32 throws(E)`, two mains in two modules, `main` with module `lib`. A method named `main` is ignored. `payload_decoder.nex` lowers with no diagnostic and no test function.
- Check: FREE, TF(`^Lower.*\.|nex_emit_ir|corpus_lint`). NAT-TESTS (lowering).

**T8. ADRs and gate.** easy / medium. After T5 to T7.
- Create: `docs/decisions/0028-native-code.md` (layout, `check_boundary`; T14 completes it). Modify: ADRs 0024 to 0026 (accepted), `docs/architecture.md`, `docs/backlog.md`
- Check: FREE, full `ctest`, TIDY(`clang-cl-release`).

## PR 3: code generation and differential runner

**T9. Scalars, control flow, checks, calls.** hard / high. After T4, T8.
- Create: `compiler/llvm/{function.hpp,function.cpp,values.cpp,traps.cpp,symbols.hpp,symbols.cpp}`, `tests/native/{symbols_test.cpp,codegen_test.cpp}`
- Modify: `compiler/llvm/{emit.cpp,CMakeLists.txt}`, `tests/native/CMakeLists.txt`
- Interface: `[[nodiscard]] std::string symbol_of(std::string_view qualified);` gives `nex$`, `.` as `$`, any other non-identifier byte as `$$xx`; a repeated name takes a numbered suffix in module order.
- One entry-block `alloca` per slot. No `nsw`, `nuw`, `nonnull` or `noalias`. `div` tests zero, then minimum by -1. `rem` replaces a divisor of -1 with 1. IR `unreachable` is `llvm.trap` and `unreachable`. All three forms work. C calling convention.
- Tests: `NativeCodegen.*` reads LLVM IR for the absence of those flags, the site range of each trap, and equal bytes from two runs.
- From the review of T2: put `llvm.trap` before `unreachable` at each trap site and test for `ud2`; turn an LLVM error diagnostic into an error of `emit`, not `exit(1)`; `static_assert` the layout of `RtSite` and that `RtTrap` matches `ir::TrapKind`; give functions `uwtable`; test that the trap declaration is `noreturn`.
- Check: NATIVE, TN(`^Native(Codegen|Symbols)\.|nex_native_add`).

**T10. Differential runner.** hard / high. After T9.
- Create: `tests/native/{image.hpp,image.cpp,runner.cpp,scripted_rt.cpp,harness.hpp,harness.cpp,agree_cases.hpp,agree_test.cpp}`
- Modify: `compiler/llvm/emit.cpp`, `tests/native/CMakeLists.txt`

```cpp
struct Relocation { std::uint64_t at; std::uint64_t target; };
struct Image { std::vector<std::byte> bytes; std::vector<Relocation> relocations;
               std::vector<std::uint64_t> arguments; std::uint64_t result; };
struct Case { std::string_view name, source, function; Arguments arguments;
              ir::eval::Script script; std::string_view expected_end; Events expected_events; };
[[nodiscard]] NativeOutcome run_native(const Made&, const Case&, native::Profile);
```
- A probe is `void symbol(void* result, void* const* arguments)`. The runner knows no types: it loads the DLL, relocates the image, calls, and writes the image back with the image and DLL bases. The test process marshals by `Layouts`.
- The script reaches `scripted_rt` through the environment; events go to one file in order; a timeout kills the child.
- Compare result, final caller storage, trap kind and full range, and events, and each with its hand-written expectation.
- Tests: `NativeImage.*` round trips; scalar cases at every width edge; negative controls where a wrong result, trap and event order each fail.
- Check: NATIVE, TN(`^Native(Image|Agree)\.`).

**T11. Structs, enums, arrays, views, `str`, constants.** hard / high. After T10.
- Create: `compiler/llvm/{aggregates.cpp,constants.cpp}`, `tests/native/{layout_test.cpp,layout_host.c}`
- Modify: `compiler/llvm/{function.hpp,values.cpp,emit.cpp,CMakeLists.txt}`, `tests/native/{agree_cases.hpp,CMakeLists.txt}`
- Resolve destinations and subscripts first. Build aggregates and call results in a temporary, one per type and function, then copy. Aggregate arguments go by pointer; the callee copies a `take` argument. Views are two scalars.
- Cases: the decoder's table rows and all 256 first bytes with view identity; `x = f(x)`; swapped fields; spreads; `get`; `str` cuts; a view of a global; nested `Result`.
- `NativeLayout.*`: `Layouts` against LLVM's data layout and `layout_host.c`.
- Check: NATIVE, TN(`^Native(Layout|Agree)\.`). NAT-LAYOUT, NAT-STR (native).
- From the review of T10: the probe thunk loads each argument by its LLVM parameter type; an aggregate passed by pointer needs the argument's address instead, and so does a result through a pointer. `check_index`, `check_range` and `check_bound` have no agreement case yet.

**T12. Drops, `File`, events.** hard / high. After T11.
- Create: `compiler/llvm/{cleanup.cpp,builtins.cpp}`. Modify: `compiler/llvm/{function.hpp,CMakeLists.txt}`, `tests/native/{scripted_rt.cpp,agree_cases.hpp}`
- One internal drop function per type, parts in reverse, switching on the tag. A failed close still consumes.
- Cases: every `File` case of `lower_cleanup_test.cpp` and `lower_builtins_test.cpp`, orders copied by hand; a trap with files held gives no cleanup event.
- Check: NATIVE, TN(`^NativeAgree\.`).

**T13. `unsupported`.** medium / medium. After T12.
- Create: `compiler/llvm/unsupported.cpp`, `tests/native/unsupported_test.cpp`
- Modify: `compiler/llvm/{native.hpp,CMakeLists.txt}`, `tests/native/CMakeLists.txt`, `docs/contracts/diagnostic-codes.md`
- Interface: `[[nodiscard]] std::vector<Diagnostic> unsupported(const ir::Module&);` One `NX1002` per function, at the first construct. Expanded constant sizes use saturating counts before any expansion.
- Tests: `Buffer` and `String` in a slot, parameter and result; an unused struct holding one is silent; a spread chain of 2^40 elements returns at once.
- Check: NATIVE, TN(`^NativeUnsupported\.`). NAT-SCOPE, NAT-LAYOUT (too large).

**T14. ADR 0028 and gate.** easy / medium. After T13.
- Modify: `docs/decisions/0028-native-code.md`, `docs/architecture.md`
- Check: FREE, NATIVE, the full `ctest` of both, TIDY(both).

## PR 4: runtime, linking, `nex build`

**T15. `nex_rt`.** medium / high. After T14.
- Create: `runtime/{CMakeLists.txt,nex_rt.cpp}`, `tests/native/{runtime_test.cpp,runtime_trap.cpp}`. Modify: `CMakeLists.txt`, `tests/native/CMakeLists.txt`
- No STL calls, `/Zl`, output beside `nex.exe`. Trap line `nex: trap: <kind> at <path>:<l>:<c>-<l>:<c>`, then `TerminateProcess` with `0xC0000409`. Open is read-only with strict UTF-8 conversion.
- Tests: existing and missing files, a non-ASCII name, embedded NUL, invalid UTF-8, empty path, a long path, close, drop, a trap with stderr closed.
- Check: NATIVE, TN(`^NativeRuntime\.|nex_native_rt`).

**T16. Extract the pipeline (own commit).** medium / high. After T14.
- Create: `tools/nex/{pipeline.hpp,pipeline.cpp}`. Modify: `tools/nex/{check.cpp,CMakeLists.txt}`
- Interface: `struct Checked { LoadedPackage loaded; names::Package package; names::Resolution resolution; analysis::Analysis analysis; };` and `std::expected<std::unique_ptr<Checked>, CheckRun> check_path(std::string_view path, const PipelineOptions&, std::uintmax_t limit);` (`max_errors`, `json`, `keep_constants`).
- Check: FREE, TF(`^(Check|Package)Command\.|nex_check|nex_emit|nex_usage|nex_corpus`). No existing test is edited.

**T17. Child process and linker.** hard / medium. After T16.
- Create: `tools/nex/{process.hpp,process_windows.cpp,link.hpp,link.cpp}`, `tests/native/link_test.cpp`. Modify: `tools/nex/CMakeLists.txt` (LLVM build only), `tests/native/CMakeLists.txt`

```cpp
struct LinkJob { std::filesystem::path object, runtime, output; bool executable{}; };
[[nodiscard]] std::expected<std::filesystem::path, std::string> find_linker();  // NEX_LINKER, beside nex, PATH
[[nodiscard]] std::expected<void, std::string> link(const LinkJob&);
```
- Response file, `/Brepro`, static release CRT, `kernel32.lib`; libraries by `lld-link /lib`. Write a temporary name in the output folder, then rename; remove it on failure.
- Tests: a path with spaces and non-ASCII; missing linker, runtime and SDK; an existing output survives a failed link; a build without `LIB`.
- Check: NATIVE, TN(`^NativeLink\.`). NAT-CMD (errors).

**T18. Hosted `main` adapter.** medium / high. After T15, T17.
- Create: `compiler/llvm/entry.cpp`, `tests/native/main_test.cpp`. Modify: `compiler/llvm/{emit.cpp,CMakeLists.txt}`, `tests/native/CMakeLists.txt`
- On error: read the case name, clean the error up, report, return 1.
- Process tests: `void`, `i32`, success, failed open (`nex_rt`), failed close (scripted), an error owning a `File`, an error that is no enum, closed stderr.
- Check: NATIVE, TN(`^NativeMain\.`). NAT-MAIN.

**T19. `nex build`.** hard / medium. After T18.
- Create: `tests/native/{build_test.cpp,lib_host.c}`
- Modify: `tools/nex/{build.hpp,build.cpp,backend.hpp,backend_llvm.cpp,backend_none.cpp,package_load.hpp,package_load.cpp}` (package `name`), `tests/unit/build_command_test.cpp`, `tests/native/CMakeLists.txt`
- Accepts `[-o <path>] <path>`; `--release` and `--emit` stay usage errors until T21 and T22. A check error or `NX1001` to `NX1003` gives status 1 and no output.
- Tests: `counter_main.nex` with and without `records.bin`; `payload_decoder.nex` builds; `lib_host.c` links the `.lib` and `nex_rt.lib` and calls a `nex$` function; `Buffer` is reported with its span.
- Check: NATIVE, TN(`^(NativeBuild|BuildCommand)\.`); FREE, TF(`^(BuildCommand|PackageCommand)\.`). NAT-CMD, NAT-TESTS, NAT-SCOPE.

**T20. ADR 0029 and gate.** easy / medium. After T19.
- Create: `docs/decisions/0029-native-runtime.md`. Modify: `docs/architecture.md`, `docs/language/reference.md`
- Check: as T14.

## PR 5: modes, forms, sweep

**T21. Release mode.** medium / high. After T20.
- Create: `compiler/llvm/{optimize.hpp,optimize.cpp}`. Modify: `compiler/llvm/{emit.cpp,CMakeLists.txt}`, `tools/nex/build.cpp`, `tests/unit/build_command_test.cpp`, `tests/native/{agree_test.cpp,main_test.cpp}`
- O0 or O2 pipeline, verified before and after. Every agreement and `main` case runs in both.
- Check: NATIVE, TN(`^(Native(Agree|Main|Codegen)|BuildCommand)\.`). NAT-MODE.
- From the review of T9: after O2, LLVM is expected to delete the `llvm.trap` that follows the `noreturn` call to `nex_rt_trap`, so the release half of the `ud2` test would fail. Decide between the runtime's `noreturn` contract and `TargetOptions::TrapUnreachable`.

**T22. Emit forms.** easy / low. After T21.
- Create: `tests/native/emit_forms_test.cpp`. Modify: `tools/nex/build.cpp`, `tests/unit/build_command_test.cpp`, `tests/native/CMakeLists.txt`
- Tests: `ir` equals `nex check --emit=ir` on a package without tests; two runs of each form are equal; a bad package prints none; no file is written.
- Check: NATIVE, TN(`^(NativeForms|BuildCommand)\.`). NAT-EMIT.

**T23. Line tables in debug.** medium / low. After T22.
- Create: `compiler/llvm/{lines.hpp,lines.cpp}`, `tests/native/lines_test.cpp`. Modify: `compiler/llvm/{function.hpp,function.cpp,emit.cpp,CMakeLists.txt}`, `tools/nex/{link.hpp,link.cpp}`, `tests/native/CMakeLists.txt`
- CodeView lines and a PDB beside the `.exe`, no variables. Release code does not change.
- Check: NATIVE, TN(`^Native(Lines|Link|Agree)\.`).

**T24. Corpus sweep.** medium / high. After T23.
- Create: `tests/native/{corpus_test.cpp,corpus_list.hpp}`. Modify: `tests/native/{agree_cases.hpp,CMakeLists.txt}`
- Every accepted program is listed once: built natively, or out of scope with its first `NX1001` or `NX1002`. An unlisted or stale entry fails. The count of agreement cases is pinned; none may skip.
- Check: NATIVE, TN(`^Native(Corpus|Agree)\.`). NAT-AGREE.

**T25. Docs and full gate.** easy / medium. After T24.
- Modify: `docs/{architecture.md,roadmap.md,backlog.md}`, `docs/language/features.md`, `docs/contracts/{cpp-style.md,diagnostics-json.md}`, the change record, `.claude/CLAUDE.md`
- Check: as T14, and a build with `-DNEX_BUILD_TESTS=OFF` in `build/lib`. NAT-FREE.

## Parallel work

PR 1's code (T1 to T3) can run beside T5 and T7; T7 lands before T3, as both edit `tests/unit/CMakeLists.txt`. T15 can run beside T16 and T17; T15 lands first. T4 and T8 run in turn. Everything else is sequential. Only one build or test runs at a time.

## Risks

| Risk | Signal | Response |
|---|---|---|
| The 14.50 toolset cannot link this LLVM | T1 fails | Stop and ask the owner |
| Runner and backend share a layout mistake | The C host or data layout test differs | Fix `Layouts`; both read it |
| `lld-link /lib` or its SDK search does not work as expected (not verified) | T17 | Write the archive with LLVM; require `LIB` |
| T16 changes `nex check` | Goldens | Revert that commit alone |

Each pull request reverts alone, newest first. Not verified when planned: any link; whether vcpkg needs another download; the zlib and zstd mapping under the new triplet; `lld-link` finding the SDK itself.
