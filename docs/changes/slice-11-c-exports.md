# slice-11-c-exports

Mode: critical. Status: approved by the owner on 29 December 2026 (spec, plan, ADRs 0027 to 0029 and status codes 0/1/2/3); committed on the owner's yes, no push or PR without a new one. Implemented, not merged; see [Results](#results). Roadmap: [slice 11](../roadmap.md). Master plan: [section 11](../specs/2026-12-12-nex-master-plan.md). Base: `a0de373`.

## Spec

**Goal.** A C host calls a checked Nex decoder through an `@export(C)` function and a generated header, and independent tests show what it allocates and copies.

**Why.** It is the first end-to-end milestone: a native library that processes the caller's bytes without copying them, returns a useful error to C, and a rejected program that explains why a live view prevents mutation.

**What works already.** `payload_decoder.nex` builds natively today and a C host calls it through the internal symbol ([`lib_host.c`](../../tests/native/lib_host.c)). The decoder needs no `Buffer` or `String`. Missing: `@export(C)` (a build reports it as NX1001) and a C header.

**Non-goals.** `Buffer`, `String` (slice 12). `ViewMut`, `bool` and view elements other than `u8` in an export. `@extern(C)`, `Ptr<T>`, callbacks, the trap logging hook. Generics, floating point, Linux. Any performance claim.

**Constraints.** `compiler/analysis` is not touched (another session is refactoring it). LLVM-free presets keep passing. Release presets only, at most 2 jobs.

**Approach.** The user writes:

```nex
@export(C)
pub fn nex_payload_size(input: View<u8>) -> usize throws(DecodeError) {
    let body = payload(input)?
    return body.len
}
```

`nex build` emits an adapter and, beside the `.lib`, the header `<name>.h`:

```c
int32_t nex_payload_size(const uint8_t *input, size_t input_len, size_t *out);
```

`nex_lower` validates exports and records them in `ir::Module`. One LLVM-free function turns an export into its C signature, used by both the header writer and the LLVM adapter.

| Rejected | Why |
|---|---|
| A hand-written C shim over the internal symbol | It proves no `@export`, and the internal ABI may change |
| Exporting the Nex function as it is | Its `Result` layout is internal |
| A Nex wrapper with `edit out: usize` returning the code | Nex cannot see a null input, so it cannot return the invalid-argument code |
| The adapter as Nex IR | Null checks and raw stores have no IR form |
| Validation in `compiler/analysis` | Another session owns it; so `nex check` does not report a bad export yet |

## Changed rules

| ID | Given / When / Then | Error case |
|---|---|---|
| EXP-SHAPE | Given a non-generic top-level `pub fn` with `@export(C)` in a library, parameters integers or `View<u8>`, result an integer or `void`, and `throws` only of an enum without payloads / When built / Then the `.lib` has a C symbol of the function's name | Breaking an attribute rule (method, not `pub`, generic, repeat, a type C cannot express, duplicate or reserved C name) is the new NX1004. Legal but not built yet (`bool`, `ViewMut`, other view elements, payload errors, export beside `main`) is NX1001 |
| EXP-CODES | Given a throwing export / When called / Then 0 on success, error case index + 1, and `case count + 1` for a detectably invalid argument (null `out`, null input with nonzero length, length above `PTRDIFF_MAX`). A `void` result has no `out`: the signature ends after the parameters | `out` is written only on success. The header names each code. The enum's case order and count are part of the C contract, so changing them means rebuilding the host. A built-in error such as `IoError` is NX1001 |
| EXP-PLAIN | Given an export without `throws` and without views / Then it has the plain C signature, with no `zeroext` or `signext` assumption about a host's upper argument bits | Without `throws` but with a view: NX1001, as a limit of this compiler |
| EXP-NULL | Given null input with length 0 / Then the decoder sees an empty view | For the decoder, code 1 |
| EXP-NAMES | Given an export name that is a C or C++ keyword, is `std`, starts with `_` or `nex_rt_`, is a name of `<stdint.h>` or `<stddef.h>`, is an entry point (`main`, `wmain`, `WinMain`, `wWinMain`, `DllMain`, and the C startup names `mainCRTStartup`, `wmainCRTStartup`, `WinMainCRTStartup`, `wWinMainCRTStartup`) or a CRT function on a fixed list (memory copy and set, allocation, `exit`, `abort`), or is used twice / Then NX1004. An unsafe or clashing parameter name is written as `argN` in the header | Any other CRT clash is not detected and may silently replace the CRT function; the ADR says so |
| EXP-HEADER | Given a library with exports / When `nex build` / Then `<name>.h` appears with the `.lib`, deterministic, starting with a marker line. Comments give the codes, the caller obligations and the trap behaviour | A file without the marker, a source, `-o` naming the header itself and a header that would be `stdint.h` or `stddef.h` are refused. A reported failure changes neither file (a killed build can leave them unmatched, as with PDBs). A marked header left by a build without exports is warned about, not deleted |
| EXP-TRAP | Given an export that traps inside a C host / Then the process ends as in ADR 0028 and nothing after the call runs | Stack overflow is a crash, not a trap, and a host's handler may see it; stated in the header |
| EXP-OBLIGATIONS | Given any call / Then the header and ADR require: `input[0..len)` is readable and no thread modifies it during the call; `out` is aligned, writable, not shared and separate from the input | Breaking these is undefined behaviour; the adapter cannot detect it |

## Acceptance criteria

- [ ] `c-host`: a C compiler builds hosts against the generated header that cover codes 0, 1, 2 and 3, both null cases, a length above `PTRDIFF_MAX`, `u8` and `i8` arguments with dirty upper bits, an unwritten `out`, sizes, alignment and stack-passed arguments, in debug and release.
- [ ] `view-identity`: a host calling the internal `payload` symbol gets data `input + 1` and the right length.
- [ ] `zero-copy`: through `nex_payload_size`, in both profiles, a successful and a truncated input decode with the body on a `PAGE_NOACCESS` page; a control that reads the body faults. The emitted LLVM IR copies nothing larger than the `Result`.
- [ ] `no-alloc`: the `.lib`'s undefined symbols are within an exact list without an allocator or `nex_rt_file_open`, and a hook on the host's `HeapAlloc`, `HeapReAlloc` and `VirtualAlloc` counts 0 on every returning path, with `malloc` as the control.
- [ ] `rejected`: [`inspect_clear_while_view_live.nex`](../../tests/conformance/fail/inspect_clear_while_view_live.nex) gives its full NX0201 diagnostic. It is `nex check` only: `Buffer` is not compiled.
- [ ] `build`: `.lib` and `.h` rules of EXP-HEADER; every rejection of EXP-SHAPE and EXP-NAMES with its code and span.
- [ ] `gate`: format, one tidy run, and the full suite in `clang-cl-release` and `clang-cl-native`. Results are recorded with the environment, with no speed claim.

## Assumptions

Mine, approved only with the spec: the narrow export shapes; NX1004; the reserved-name list; the header marker and replacement rule; the `PTRDIFF_MAX` check; the parameter name `out` (`Nex.md` writes `out_size`, but a Nex result has no name and C parameter names are not ABI).

## Consumers, invariants, rollback

- **Consumers.** C and C++ hosts of a built `.lib`; `ir::Module` users (verifier, printer, interpreter, backend).
- **Invariants.** `nex check` output is unchanged. The internal ABI and `nex$` symbols are unchanged. The checks of ADR 0028 are not weakened.
- **Rollback.** Restore the NX1001 report for `@export` and remove the adapter and header writer. No released artifact depends on them.

## Risks

| Risk | Mitigation |
|---|---|
| Header and adapter disagree | One shared C signature function; hosts compiled by a C compiler |
| A new error case changes the invalid-argument code | Stated in the header and ADR: case order and count are part of the C contract |
| A foreign pointer is wrong in a way nothing can see | EXP-OBLIGATIONS |
| Two Nex libraries with the same module paths fail to link in one host | A known limit of ADR 0028's symbol names; recorded, not fixed here |
| `nex check` passes and `nex build` reports NX1004 | Documented; moving the check is a follow-up after the analysis refactor |
| The analysis refactor changes data that lowering reads | Analysis reads stay in one file; re-run tests after merging main |

## Test seams

`lower::lower`, the C signature and header functions of `nex_ir`, `nex::native::emit`, the `nex build` command, and linked C programs run as processes.

## Owner decisions needed

1. ADRs 0027, 0028 and 0029 are still "proposed", and this slice builds on them. Accept them?
2. Status codes: keep 0/1/2/3 (recommended: it matches `Nex.md` and the master plan), or a fixed invalid code of -1? With 0/1/2/3, adding an error case turns code 3 into that case, and a host not rebuilt reads it as "invalid argument".
3. Approve this spec and [the plan](../plans/slice-11-c-exports.md), including the assumptions?

The decision record will be `docs/decisions/0035-c-exports.md` (0032 and 0033 are used on other branches).

## Results

Environment: Windows 11 x86-64, clang-cl and LLVM 23.1.7, presets `clang-cl-native` and `clang-cl-release`. No speed was measured.

Gate, on the code of commit `f64c46b`: `format-check` and a whole-project `tidy` run passed; `ctest` passed 3506 of 3506 (native) and 3192 of 3192 (release), with a few skipped: the symbolic-link tests, and in release one test that needs an emit form. The first full run failed two tests that this change had not updated: the list of lowering tests that the native agreement check keeps, and the recorded digest of the recovery fuzz inputs, which includes the conformance corpus. Debug, GCC and MSVC presets were not run.

What the tests check ([`export_test.cpp`](../../tests/native/export_test.cpp) with its C hosts, in debug and release unless said):

| Criterion | Check |
|---|---|
| `c-host` | A C host built against the generated headers checks codes 0 to 3, both null cases, lengths above `PTRDIFF_MAX`, an unwritten `out`, sizes, alignment, stack-passed arguments and dirty upper bits. A C++ host uses the header. A trap ends the host's process |
| `view-identity` | The internal `payload` symbol gives data `input + 1` and the right length |
| `zero-copy` | `nex_payload_size` succeeds and reports truncation with the body on a `PAGE_NOACCESS` page; controls that read it fault. The largest copy in the LLVM IR is the 24-byte `Result` (debug); release has none |
| `no-alloc` | The library's only undefined symbol is `nex_rt_trap` (debug), none in release. Hooks on `HeapAlloc`, `HeapReAlloc` and `VirtualAlloc` count 0 on each returning path, with `malloc`, `realloc` and `VirtualAlloc` as controls |
| `rejected` | `nex_corpus` checks the code and line; `NativeExportDemo` asserts the full diagnostic text |
| `build` | [`build_test.cpp`](../../tests/native/build_test.cpp), [`link_test.cpp`](../../tests/native/link_test.cpp) and [`lower_exports_test.cpp`](../../tests/unit/lower_exports_test.cpp) |

Known limits:

- `nex check` does not report a bad export.
- The only view is `View<u8>`.
- The C hosts are compiled by clang-cl only, not MSVC `cl`.
- The dirty-upper-bit test cannot detect wrong extension attributes; that rests on the IR test in [`codegen_test.cpp`](../../tests/native/codegen_test.cpp).
- A clash with a C runtime name outside the fixed list is not detected.
- Neither is a clash with a macro of another header, such as `max` of `<windows.h>`, or a library named so that its header hides a standard one, such as `math.h`.
- Two libraries whose packages have the same module paths cannot be linked into one host.
- The header's marker is checked before linking only, not again when the header is replaced.
- NAT2 is only partly covered: no exported CMake target, no substitution and replay of reference vectors, no sweep of all 256 length bytes, no Linux, and the header does not state sizes, alignment or calling convention.

Follow-ups: export checks in `nex check`, after the analysis refactor; `ViewMut`, `bool` and wider view elements; `@extern(C)`, `Ptr<T>` and the trap hook; the rest of NAT2.
