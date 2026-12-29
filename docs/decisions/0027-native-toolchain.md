# 0027. The native toolchain: LLVM discovery, C runtime, linker and assertions

- Status: accepted
- Date: 2026-12-27

## Context

Slice 10 builds `nex_llvm` against the LLVM development package. The architecture document recorded that package as built for the dynamic release CRT. It is not: its libraries ask for the static one (`libcmt`). The same document listed libxml2 among the libraries the build must provide.

## Decision

- **LLVM.** Exactly 23.1.7, from the official `clang+llvm-23.1.7-x86_64-pc-windows-msvc` archive. It is looked for only with `NEX_ENABLE_LLVM=ON` (`cmake/NexLlvm.cmake`). `LLVM_DIR` names the folder holding `LLVMConfig.cmake`; the preset takes it from the environment variable `NEX_LLVM_DIR`. When it is empty, the package beside the `clang-cl` on `PATH` is used. Nothing else is searched, and another version stops the configure step.
- **Build tree.** The preset `clang-cl-native` has its own tree: Release, `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded` (`/MT`), the vcpkg triplet `x64-windows-static-release` and the manifest feature `native`. The LLVM-free `clang-cl-*` and `msvc-*` presets keep the dynamic CRT and `x64-windows-static-md`, and never look for LLVM.
- **Libraries.** vcpkg provides zlib 1.3.2 and zstd 1.5.7. libxml2 is left out: no component that Nex links needs it.
- **Linker.** `nex build` runs `lld-link` as a child process ([ADR 0029](0029-native-runtime.md)).
- **Assertions.** No assertion-enabled LLVM is built in slice 10: it would be a long source build. LLVM's verifier runs on every module before and after the passes, in every build.

## Consequences

The compiler binary of the native tree and that of the checker tree use different C runtimes, so their object files do not mix. With LLVM's assertions off, misuse of its API can fail silently; the verifier and tests of linked output are the guard. Debug builds of `nex_llvm` are not set up.
