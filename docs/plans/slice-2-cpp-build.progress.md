# Ledger: plan docs/plans/slice-2-cpp-build.md
Issue: #3
Base: ultraflow/slice-1 tip 0055326. Branch ultraflow/slice-2.
Ruling: step 1 is written by the orchestrator, not an implementer — it is toolchain spike and MSVC/vcpkg environment debugging whose result decides the design for every later step — a bad brief to Haiku would cost more than it saves. Review still runs.
Step 1: complete (commits 1565959..1a069b2, check: clang-cl, msvc, gcc presets Debug+Release configure/build/ctest -> pass 5/5; injected unused variable fails all six; NEX_ENABLE_LLVM=ON stops at configure). Review: no blockers, 2 majors in std_features_test fixed (reinterpret_cast, constexpr naming), minors fixed (nodiscard, includes, remove_cvref_t).
Ruling: gcc preset links stdc++exp when MINGW — std::print needs it on MinGW g++ 15.2 (cpp-style.md says so) — costs nothing on other platforms.
Ruling: nex_support include dir and the usage stub in tools/nex/main.cpp stay — step 4 and step 7 use them — costs two lines to remove if the plan changes.
Open from review (step 8 docs): preset needs VCPKG_ROOT and, for cl/clang-cl, the MSVC developer shell; document both. _GLIBCXX_ASSERTIONS is set for every non-MSVC-frontend compiler, revisit for libc++ at Linux (slice 15).
