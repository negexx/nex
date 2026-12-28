# Finds the pinned LLVM development package. Included only with NEX_ENABLE_LLVM=ON, at the root, so
# that the imported targets are visible everywhere.
#
# LLVM_DIR names the package (the native preset takes it from the environment variable NEX_LLVM_DIR).
# When it is empty, the package beside the clang-cl on PATH is used. Nothing else is searched, so a
# package of another version stops the configure step.
set(nex_llvm_hint "")
if(NOT LLVM_DIR)
    # Look again on every configure, so that fixing PATH takes effect without --fresh.
    unset(NEX_CLANG_CL_PROGRAM CACHE)
    find_program(NEX_CLANG_CL_PROGRAM NAMES clang-cl)
    if(NEX_CLANG_CL_PROGRAM)
        cmake_path(GET NEX_CLANG_CL_PROGRAM PARENT_PATH nex_llvm_hint)
        cmake_path(GET nex_llvm_hint PARENT_PATH nex_llvm_hint)
    endif()
endif()
find_package(LLVM 23.1.7 EXACT REQUIRED CONFIG HINTS "${nex_llvm_hint}" NO_DEFAULT_PATH)

# LLVM's libraries link ZLIB::ZLIB and zstd::libzstd_static. Its package file looks for both but goes
# on without them. Its zstd module also takes vcpkg's static zstd.lib for an import library and
# defines no static target, so take the target from zstd's own package.
find_package(ZLIB REQUIRED)
find_package(zstd CONFIG REQUIRED)
