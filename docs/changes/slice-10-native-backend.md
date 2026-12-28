# slice-10-native-backend

Mode: critical. Status: spec approved by the owner on 26 December 2026; plan approved the same day, with local commits and no push or PR without a new yes. Implemented; the last pull request is not opened. Roadmap: [slice 10](../roadmap.md). Master plan: [section 10](../specs/2026-12-12-nex-master-plan.md).

## Spec

**Goal.** `nex build` turns a checked package into Windows x86-64 native code through LLVM's C++ API, and that code behaves as the slice 9 interpreter does.

**Why.** It is the next step to the first end-to-end milestone (slice 11).

**Non-goals.** Native `Buffer` and `String` (slice 12). `@export(C)` and C headers (slice 11). Generics (slice 13). Floating point. `nex run`, `nex test`, caching. Linux (slice 15). A stable Nex ABI. Performance claims.

**Constraints.** The frontend and checker stay independent of LLVM, and the LLVM-free configuration keeps passing. LLVM is exactly 23.1.7. At most 4 build and test jobs. Changes in `compiler/analysis` are kept out: none are expected.

**Owner's decisions, 26 December 2026.**

1. Native `Buffer` and `String` wait for slice 12. The native build reports code that uses them as not supported. `File` gets a small real runtime, so hosted `main` with a failed open or close works.
2. A `str` slice that starts or ends off a UTF-8 character boundary traps as `range`. Lowering adds the check, so the IR, interpreter and backend agree.
3. ADRs 0024, 0025 and 0026 are accepted, with the payload cleanup order that 0026 marks as an assumption.

**Approach.**

| Part | Choice | Rejected |
|---|---|---|
| Libraries | `nex_llvm` in `compiler/llvm/` (namespace `nex::native`, no LLVM types in its header). Type layout in `nex_ir`, LLVM-free. A driver seam with an LLVM and a no-LLVM source file, chosen by CMake | A macro; LLVM struct types as the source of layout, which C headers and tests could not read without LLVM |
| Code | IR slots become entry-block `alloca`s; LLVM's SROA and mem2reg promote them. Checked arithmetic by the overflow intrinsics, never `nsw` or `nuw`. Aggregate results through a pointer, built in a temporary first | SSA construction of our own; building results in place without proof that they cannot alias |
| Traps | A cold block calls a runtime function with the kind and the source range | A bare `ud2`, which carries no kind and which a C host could catch |
| Linking | `lld-link` as a child process. An `.exe` links the object, `nex_rt.lib`, the static release CRT (which supplies the entry point, `memcpy` and `__chkstk`) and `kernel32.lib`. A `.lib` holds the package's object only, with every package function external; its user links `nex_rt.lib` too | LLD in process; `link.exe`; merging `nex_rt` into each `.lib` |
| Runtime | `nex_rt`: a small C++23 static library over Win32, no STL: trap, error report, file open, close and drop | Generated LLVM IR; C |
| Tests | Emit a real object, link it as a DLL with test-only export thunks, run each case in a child process that marshals arguments by the `nex_ir` layout, and compare result, trap kind and range, and cleanup and function-entry events with the interpreter. A scripted `nex_rt` with the same symbols records the events and fails a chosen open or close. Expected values stay hand written | ORC JIT, which skips the object and link path; comparing with the interpreter only |
| Modes | Debug: LLVM O0 and line tables. Release: O2, baseline x86-64 | Host CPU tuning |

4. The native build tree uses the static release CRT (`/MT`), which the installed LLVM needs. The LLVM-free presets keep the dynamic CRT, and the project instructions and architecture are corrected.
5. vcpkg may download and build the zlib 1.3.2 and zstd 1.5.7 sources. Nothing else is fetched without a new yes.

**Assumptions** (mine; approved with the spec).

- A trap writes one line to stderr (kind and source range) and ends the process with status `0xC0000409`.
- `nex build [--release] [--emit=ir|asm|llvm-ir] [-o <path>] <path>`. `--emit=ir` is the same Nex IR that `nex check` prints; LLVM IR is `llvm-ir`. Emit forms print and do not link. A package with `main` becomes an `.exe`, any other a `.lib`.
- `main` is the only top-level function of that name. It is not generic, takes no parameters and is `fn main()`, `fn main() -> i32` or `fn main() throws(E)`. Two of them, another signature, or `main` beside `lib.nex` is a diagnostic of `nex build`.
- On an error from `main`: read the case name, clean the error up, write `Enum.case` (the type name if `E` is no enum; `IoError.failed` for `IoError`) to stderr and return 1, also if the write fails.
- `nex build` does not lower `test` blocks, so they report no lowering or backend code. The check before lowering is unchanged.
- `File.open` opens for reading. The path is converted strictly from UTF-8 to UTF-16; an embedded NUL or a path the system refuses is `.err`.
- A constant whose expanded size is past a fixed limit is reported, checked before anything is expanded.
- What the backend does not support is a new diagnostic in group 10. `nex check` reports nothing new.
- No assertion-enabled LLVM build in slice 10: it would be a long source build. LLVM's verifier runs on every module in every build.
- The calling convention and the `nex$` symbol names are internal and may change. The names are valid C identifiers (with `$`), so a test host can call one.
- `expect`, `test` blocks and `fail_test` wait for `nex test`.
- The `str` check is a new IR instruction, `check_boundary` (the `str` and one offset), placed after `check_range` so that it never reads out of bounds. It amends ADR 0025's list of checks, recorded in ADR 0028.

**Toolchain.** The installed LLVM package uses the **static** release CRT (`MultiThreaded`; its libraries name `libcmt`), not the dynamic one that [architecture](../architecture.md#verified-local-toolchain) and the project instructions stated until this change. The `clang-cl-native` preset, with its own build tree, uses `/MT` and the `x64-windows-static-release` triplet. The LLVM-free presets keep `/MD`. libxml2 is left out of the `native` feature, as the targets used do not need it.

**Risks.**

| Risk | Mitigation |
|---|---|
| The installed MSVC toolset (14.50; the docs say 14.51) does not link this LLVM | The first pull request proves linking before anything is built on it |
| The backend and the interpreter share a lowering mistake | Expected values and event orders written by hand from the reference |
| Aliasing through result pointers | Temporaries first; cases such as `x = f(x)` in both modes |
| Moving the load-to-lower path out of `check.cpp` changes `nex check` | Existing command and golden tests; its own commit |
| Native stack overflow is a crash, not a Nex trap | Stated as a limit. A program reserves 8 MiB (owner, 28 December 2026), and large local values can still pass it |
| No LLVM assertions, so API misuse can be silent | Verify before and after the passes; differential tests |

**Test seams.** The `nex` command, `nex::native::emit` and `unsupported`, the layout interface of `nex_ir`, the runtime's functions, and linked programs run as processes.

**Back-out.** The backend is behind `NEX_ENABLE_LLVM`. The IR check, the entry point and the `check.cpp` split are in both configurations and revert with their own pull request.

## Changed rules

| ID | Given / When / Then | Error case |
|---|---|---|
| NAT-BUILD | Given the `clang-cl-native` preset / When configured and built / Then LLVM 23.1.7 is found and `nex_llvm` links | Another LLVM version stops at configure |
| NAT-FREE | Given the LLVM-free presets / When built and tested / Then they pass without looking for LLVM | `nex build` says how to enable native output |
| NAT-ADD | Given a checked addition / When emitted, verified and linked with a C host / Then `2 + 3` gives `5` | `2147483647 + 1` traps, in its own process |
| NAT-CMD | Given a package with `main` / When `nex build` / Then a running `.exe` results; without `main`, a `.lib` that a separately compiled C host links with `nex_rt.lib` and calls | An unfound linker, SDK or runtime library, or a failed link, says so and leaves no partial output |
| NAT-TESTS | Given `payload_decoder.nex`, which has `test` blocks using `expect` / When `nex build` / Then it builds | `nex check --emit=ir` still lowers the tests |
| NAT-EMIT | Given `--emit=ir`, `asm` or `llvm-ir` / Then it prints that form, deterministically | A package with errors prints none |
| NAT-MODE | Given debug and `--release` / Then both build and behave alike | No check is weakened in release |
| NAT-LAYOUT | Given each IR type / Then Nex's size, alignment and offsets equal LLVM's, and a C compiler's where C can express the type. Empty structs, zero-length arrays and enums past 256 cases match hand-written values | A type or constant too large is reported, not truncated |
| NAT-AGREE | Given each conformance program and slice 9 case in scope, without `Buffer` or `String` / When run natively in both modes / Then result, trap, cleanup and entry events match the interpreter, over a listed set of cases that must all run | A trap ends the run with no cleanup event |
| NAT-STR | Given a `str` slice bound inside a character / When run in the interpreter or natively / Then it traps `range` | Bounds on boundaries, and empty slices, succeed |
| NAT-MAIN | Given `main() throws(E)` / When it succeeds or fails to open with `nex_rt`, or fails to close with the scripted runtime / Then status 0, or cleanup, an error line and status 1 | An error that owns a `File` is cleaned; a closed stderr still gives 1 |
| NAT-SCOPE | Given `Buffer` or `String` / When `nex build` / Then it is reported as not supported, with its span | `nex check` reports nothing new |

## Order of work

1. Toolchain and probe: preset, driver seam, checked addition from hand-built IR, C host.
2. LLVM-free IR work: the `str` boundary check, the module's entry point, type layout, ADR statuses. Independent of 1.
3. Code generation and the differential runner, with a scripted runtime.
4. `nex_rt`, linking, `nex build`, hosted `main`.
5. Release mode, emit forms, line tables, corpus sweep, docs, full gate in both configurations.

The [plan](../plans/slice-10-native-backend.md) has the tasks.

ADRs: 0027 toolchain, CRT, linker and assertions; 0028 layout, calls and traps; 0029 runtime and program contract.

## Open questions

None.

## Results

Pull requests 1 to 3 merged as PRs #31 to #33: the toolchain, the IR work, the code generator with its agreement tests, `nex_rt`, linking, `nex build` and hosted `main`.

Pull request 4, tasks 21 to 25 (the plan's PR 5; its first four were published as three; not opened): `--release` (LLVM's O2 pipeline), `--emit=ir|asm|llvm-ir`, CodeView line tables and a PDB in debug, and the corpus sweep. Of 51 accepted corpus programs 21 build natively and 30 are listed with their first `NX1001` or `NX1002`. 1508 agreement cases, each in both profiles, give the interpreter's result, trap, cleanup and entry events; 111 of the 168 lowering tests run natively. Until slice 11, a build reports each `@export` as `NX1001`; that slice removes the check (`Lowerer::report_exports`).

Limits that remain: memory written before a trap is not compared; no run passes a `bool` byte other than 0 or 1; a release build can turn a recursion that would overflow the stack into one that does not; a PDB holds the paths of the toolchain and relative source paths, and the line tables are not tried in a debugger; a release build leaves an earlier PDB in place.
