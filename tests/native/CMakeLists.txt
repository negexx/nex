# Tests of the native backend. Added only with NEX_ENABLE_LLVM=ON.

# The target machine. It includes LLVM's headers, as system headers and without RTTI, like nex_llvm.
add_executable(native_target_test target_test.cpp)
target_include_directories(native_target_test SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_options(native_target_test PRIVATE /GR-)
target_link_libraries(native_target_test PRIVATE nex_llvm nex_options GTest::gtest_main)
gtest_discover_tests(native_target_test)

# The names of functions in object files.
add_executable(native_symbols_test symbols_test.cpp)
target_link_libraries(native_symbols_test PRIVATE nex_llvm nex_options GTest::gtest_main)
gtest_discover_tests(native_symbols_test)

# The LLVM IR and assembly of lowered source and of hand-built IR.
add_executable(native_codegen_test codegen_test.cpp)
target_include_directories(native_codegen_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_include_directories(native_codegen_test SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_link_libraries(native_codegen_test PRIVATE nex_llvm nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(native_codegen_test)

# What the backend reports as not supported.
add_executable(native_unsupported_test unsupported_test.cpp)
target_include_directories(native_unsupported_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_link_libraries(native_unsupported_test PRIVATE nex_llvm nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(native_unsupported_test)

# Native code against the interpreter: each function is emitted, linked as a DLL with the pinned
# linker and a scripted runtime, and called by the runner in a process of its own.
add_library(nex_native_image STATIC image.cpp)
target_link_libraries(nex_native_image PUBLIC nex_ir nex_ir_eval nex_options)

# An object, as it goes into each of those DLLs and into the test of itself. It takes only names and
# FileRecord from image.hpp.
add_library(nex_scripted_rt OBJECT scripted_rt.cpp)
target_include_directories(nex_scripted_rt PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(nex_scripted_rt PRIVATE nex_ir_eval nex_options)

add_executable(native_runner runner.cpp)
target_compile_definitions(native_runner PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(native_runner PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(native_runner PRIVATE nex_native_image nex_options)

unset(NEX_LLD_LINK_PROGRAM CACHE)
find_program(NEX_LLD_LINK_PROGRAM NAMES lld-link PATHS "${LLVM_TOOLS_BINARY_DIR}"
    NO_DEFAULT_PATH REQUIRED)
# The options of every link. The paths of the libraries come from the shell of the configure step,
# so that a test needs no such shell. One thread, as tests run side by side.
set(nex_link_options "/nologo\n/dll\n/noimplib\n/threads:1\n")
cmake_path(CONVERT "$ENV{LIB}" TO_CMAKE_PATH_LIST nex_library_paths)
foreach(path IN LISTS nex_library_paths)
    string(APPEND nex_link_options "/libpath:\"${path}\"\n")
endforeach()
set(nex_link_options_file "${CMAKE_CURRENT_BINARY_DIR}/link_options.rsp")
file(GENERATE OUTPUT "${nex_link_options_file}"
    CONTENT "${nex_link_options}\"$<TARGET_OBJECTS:nex_scripted_rt>\"\n")

add_executable(native_agree_test agree_test.cpp harness.cpp $<TARGET_OBJECTS:nex_scripted_rt>)
target_include_directories(native_agree_test PRIVATE "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/tests/unit")
target_compile_definitions(native_agree_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_LINK_OPTIONS=\"${nex_link_options_file}\""
    "NEX_NATIVE_RUNNER=\"$<TARGET_FILE:native_runner>\"")
target_link_libraries(native_agree_test PRIVATE nex_native_image nex_llvm nex_lower nex_options
    GTest::gtest_main)
add_dependencies(native_agree_test native_runner)
# A run that does not end is ended after 30 seconds, so a test that passes stays far below this.
gtest_discover_tests(native_agree_test PROPERTIES TIMEOUT 300)

# The exports for C, linked as a DLL that the test loads and calls.
add_executable(native_exports_test exports_test.cpp)
target_include_directories(native_exports_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_exports_test PRIVATE /FIwindows.h)
target_compile_definitions(native_exports_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_LINK_OPTIONS=\"${nex_link_options_file}\"")
target_link_libraries(native_exports_test PRIVATE nex_cli nex_llvm nex_lower nex_ir_eval
    nex_options GTest::gtest_main)
add_dependencies(native_exports_test nex_scripted_rt)
gtest_discover_tests(native_exports_test PROPERTIES TIMEOUT 300)

# Every program of the conformance corpus that the checker accepts, as native code or as what the
# backend does not build. nex_cli reads the packages.
add_executable(native_corpus_test corpus_test.cpp harness.cpp $<TARGET_OBJECTS:nex_scripted_rt>)
target_include_directories(native_corpus_test PRIVATE "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/tests/unit")
target_compile_definitions(native_corpus_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_LINK_OPTIONS=\"${nex_link_options_file}\""
    "NEX_NATIVE_RUNNER=\"$<TARGET_FILE:native_runner>\"")
target_link_libraries(native_corpus_test PRIVATE nex_native_image nex_cli nex_llvm nex_lower
    nex_options GTest::gtest_main)
add_dependencies(native_corpus_test native_runner)
gtest_discover_tests(native_corpus_test PROPERTIES TIMEOUT 300)

# An LLVM of another version stops the configure step, although the right one is on PATH.
add_test(NAME nex_native_wrong_llvm COMMAND ${CMAKE_COMMAND} --fresh
    -S "${CMAKE_CURRENT_SOURCE_DIR}/wrong_llvm" -B "${CMAKE_CURRENT_BINARY_DIR}/wrong_llvm"
    -G "${CMAKE_GENERATOR}" "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
    "-DLLVM_DIR=${CMAKE_CURRENT_SOURCE_DIR}/wrong_llvm")
# CTest does not look at the exit status when a pass expression is set, so the second expression
# catches a configure step that went on.
set_tests_properties(nex_native_wrong_llvm PROPERTIES
    PASS_REGULAR_EXPRESSION "version: 23\\.1\\.8"
    FAIL_REGULAR_EXPRESSION "the wrong LLVM was accepted")

# The hosts in this folder are the only C in the project, so the language is enabled here, with the
# compiler that builds the C++.
set(CMAKE_C_COMPILER "${CMAKE_CXX_COMPILER}")
enable_language(C)

# The layout of types against LLVM's data layout and against a C compiler. The C is a library of its
# own, as the options of the tests are those of C++.
add_library(nex_layout_host STATIC layout_host.c)
target_compile_options(nex_layout_host PRIVATE /W4 /WX)
add_executable(native_layout_test layout_test.cpp)
target_include_directories(native_layout_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_include_directories(native_layout_test SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_options(native_layout_test PRIVATE /GR-)
target_link_libraries(native_layout_test PRIVATE nex_layout_host nex_llvm nex_options
    GTest::gtest_main)
gtest_discover_tests(native_layout_test)

# A hand-built checked addition, emitted as an object and linked with a C host.
add_executable(emit_add emit_add.cpp)
target_include_directories(emit_add PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_include_directories(emit_add SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_options(emit_add PRIVATE /GR-)
target_link_libraries(emit_add PRIVATE nex_llvm nex_options)

set(nex_add_object "${CMAKE_CURRENT_BINARY_DIR}/checked_add.obj")
add_custom_command(OUTPUT "${nex_add_object}"
    COMMAND emit_add object "${nex_add_object}"
    DEPENDS emit_add
    VERBATIM)
set_source_files_properties("${nex_add_object}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
add_executable(add_host add_host.c "${nex_add_object}")
target_compile_options(add_host PRIVATE /W4 /WX)

# Runs a program and compares its exit status and all of its standard output. CTest's own pass
# expression would leave the status out.
file(CONFIGURE OUTPUT expect_run.cmake @ONLY CONTENT [[
separate_arguments(arguments UNIX_COMMAND "${ARGUMENTS}")
execute_process(COMMAND "${PROGRAM}" ${arguments}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT status STREQUAL STATUS OR NOT output STREQUAL OUTPUT)
    message(FATAL_ERROR "expected status ${STATUS} and output '${OUTPUT}'\n"
        "but got status ${status} and output '${output}'\n${errors}")
endif()
]])
function(nex_native_run_test name program arguments status output)
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} "-DPROGRAM=$<TARGET_FILE:${program}>"
        "-DARGUMENTS=${arguments}" "-DSTATUS=${status}" "-DOUTPUT=${output}"
        -P "${CMAKE_CURRENT_BINARY_DIR}/expect_run.cmake")
endfunction()

set(nex_add_trap "overflow at demo/add.nex:2:12-2:17")
nex_native_run_test(nex_native_add_ok add_host "2 3" 0 "5")
nex_native_run_test(nex_native_add_largest add_host "2147483646 1" 0 "2147483647")
nex_native_run_test(nex_native_add_negative add_host "-2147483647 -1" 0 "-2147483648")
nex_native_run_test(nex_native_add_trap add_host "2147483647 1" 40 "${nex_add_trap}")
nex_native_run_test(nex_native_add_trap_negative add_host "-2147483648 -1" 40 "${nex_add_trap}")
nex_native_run_test(nex_native_add_fatal emit_add "fatal" 70 "")

# The addition goes through the overflow intrinsic. With nsw or nuw LLVM could drop the check.
add_test(NAME nex_native_add_llvm_ir COMMAND emit_add llvm-ir)
set_tests_properties(nex_native_add_llvm_ir PROPERTIES
    PASS_REGULAR_EXPRESSION "call { i32, i1 } @llvm\\.sadd\\.with\\.overflow\\.i32"
    FAIL_REGULAR_EXPRESSION "nsw;nuw")
add_test(NAME nex_native_add_assembly COMMAND emit_add assembly)
set_tests_properties(nex_native_add_assembly PROPERTIES
    PASS_REGULAR_EXPRESSION "callq[ \t]+nex_rt_trap")

# The runtime library on real files.
add_executable(native_runtime_test runtime_test.cpp)
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_runtime_test PRIVATE /FIwindows.h)
target_compile_definitions(native_runtime_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(native_runtime_test PRIVATE nex_rt nex_options GTest::gtest_main)
gtest_discover_tests(native_runtime_test)

# How it ends a process: the exit status and all of the output, in a process of its own.
add_executable(runtime_trap runtime_trap.cpp)
target_link_libraries(runtime_trap PRIVATE nex_rt nex_options)
file(CONFIGURE OUTPUT expect_end.cmake @ONLY CONTENT [[
separate_arguments(arguments UNIX_COMMAND "${ARGUMENTS}")
execute_process(COMMAND "${PROGRAM}" ${arguments} TIMEOUT 30
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT LINE STREQUAL "")
    string(APPEND LINE "\n")
endif()
# CMake gives the status of a trap as a text with the number in it.
string(STRIP "${status}" status)
if(NOT status STREQUAL STATUS OR NOT output STREQUAL "" OR NOT errors STREQUAL LINE)
    message(FATAL_ERROR "expected status '${STATUS}' and '${LINE}'\n"
        "but got status '${status}', output '${output}' and '${errors}'")
endif()
]])
function(nex_native_rt_test name arguments status line)
    add_test(NAME nex_native_rt_${name} COMMAND ${CMAKE_COMMAND}
        "-DPROGRAM=$<TARGET_FILE:runtime_trap>" "-DARGUMENTS=${arguments}" "-DSTATUS=${status}"
        "-DLINE=${line}" -P "${CMAKE_CURRENT_BINARY_DIR}/expect_end.cmake")
endfunction()

set(nex_trap_status "Exit code 0xc0000409")
set(nex_trap_place "at demo/add.nex:1:10-205:4294967295")
set(kind 0)
foreach(name IN ITEMS "overflow" "zero divisor" "index" "range" "assertion" "no capacity")
    nex_native_rt_test(trap_${kind} ${kind} "${nex_trap_status}"
        "nex: trap: ${name} ${nex_trap_place}")
    math(EXPR kind "${kind} + 1")
endforeach()
nex_native_rt_test(trap_closed "0 closed" "${nex_trap_status}" "")
nex_native_rt_test(error "error" 1 "nex: error: OpenError.missing")
nex_native_rt_test(error_closed "error closed" 1 "")

# The library names no C runtime to link and does not fix which one its user has. What it calls is
# not checked here.
unset(NEX_READOBJ_PROGRAM CACHE)
find_program(NEX_READOBJ_PROGRAM NAMES llvm-readobj PATHS "${LLVM_TOOLS_BINARY_DIR}"
    NO_DEFAULT_PATH REQUIRED)
add_test(NAME nex_native_rt_directives
    COMMAND "${NEX_READOBJ_PROGRAM}" --coff-directives $<TARGET_FILE:nex_rt>)
set_tests_properties(nex_native_rt_directives PROPERTIES
    PASS_REGULAR_EXPRESSION "Format: COFF-x86-64"
    FAIL_REGULAR_EXPRESSION "[Dd][Ee][Ff][Aa][Uu][Ll][Tt][Ll][Ii][Bb];FAILIFMISMATCH")

# The linker step of nex build, with the pinned linker and the real nex_rt.
add_executable(native_link_test link_test.cpp)
target_include_directories(native_link_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_link_test PRIVATE /FIwindows.h)
target_compile_definitions(native_link_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_RUNTIME=\"$<TARGET_FILE:nex_rt>\"")
target_link_libraries(native_link_test PRIVATE nex_cli nex_llvm nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
add_dependencies(native_link_test nex_rt)
gtest_discover_tests(native_link_test)

# The C main of a hosted program, in programs linked with the real nex_rt or the scripted runtime.
add_executable(native_main_test main_test.cpp)
target_include_directories(native_main_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_main_test PRIVATE /FIwindows.h)
target_compile_definitions(native_main_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_RUNTIME=\"$<TARGET_FILE:nex_rt>\""
    "NEX_NATIVE_SCRIPTED=\"$<TARGET_OBJECTS:nex_scripted_rt>\"")
target_link_libraries(native_main_test PRIVATE nex_native_image nex_cli nex_llvm nex_lower
    nex_options GTest::gtest_main)
add_dependencies(native_main_test nex nex_rt nex_scripted_rt)
gtest_discover_tests(native_main_test PROPERTIES TIMEOUT 300)

# nex build as a process, and a C program that is linked with a library that it makes.
add_library(nex_lib_host OBJECT lib_host.c)
target_compile_options(nex_lib_host PRIVATE /W4 /WX)
add_executable(native_build_test build_test.cpp)
target_include_directories(native_build_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_build_test PRIVATE /FIwindows.h)
target_compile_definitions(native_build_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_NEX=\"$<TARGET_FILE:nex>\""
    "NEX_NATIVE_LIB_HOST=\"$<TARGET_OBJECTS:nex_lib_host>\""
    "NEX_NATIVE_READOBJ=\"${NEX_READOBJ_PROGRAM}\"")
target_link_libraries(native_build_test PRIVATE nex_cli nex_options GTest::gtest_main)
add_dependencies(native_build_test nex nex_rt nex_lib_host)
gtest_discover_tests(native_build_test PROPERTIES TIMEOUT 300)

# nex build --emit as a process: each form is printed, and nothing is linked or written.
add_executable(native_forms_test emit_forms_test.cpp)
target_include_directories(native_forms_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_compile_definitions(native_forms_test PRIVATE "NEX_NATIVE_NEX=\"$<TARGET_FILE:nex>\"")
target_link_libraries(native_forms_test PRIVATE nex_cli nex_options GTest::gtest_main)
add_dependencies(native_forms_test nex)
gtest_discover_tests(native_forms_test PROPERTIES TIMEOUT 300)

# The line tables and the PDB of a debug build, read with the tools of the pinned LLVM.
unset(NEX_PDBUTIL_PROGRAM CACHE)
find_program(NEX_PDBUTIL_PROGRAM NAMES llvm-pdbutil PATHS "${LLVM_TOOLS_BINARY_DIR}"
    NO_DEFAULT_PATH REQUIRED)
add_executable(native_lines_test lines_test.cpp)
target_include_directories(native_lines_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# As for nex_rt, the headers of Windows need windows.h.
target_compile_options(native_lines_test PRIVATE /FIwindows.h)
target_compile_definitions(native_lines_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    "NEX_NATIVE_LINKER=\"${NEX_LLD_LINK_PROGRAM}\""
    "NEX_NATIVE_NEX=\"$<TARGET_FILE:nex>\""
    "NEX_NATIVE_PDBUTIL=\"${NEX_PDBUTIL_PROGRAM}\""
    "NEX_NATIVE_READOBJ=\"${NEX_READOBJ_PROGRAM}\"")
target_link_libraries(native_lines_test PRIVATE nex_cli nex_options GTest::gtest_main)
add_dependencies(native_lines_test nex nex_rt)
gtest_discover_tests(native_lines_test PROPERTIES TIMEOUT 300)

# The demonstration of the exports for C: the libraries that nex build makes of a program of the
# corpus and of export_shapes.nex, in each profile, and hosts that include the headers beside them.
# The folder is not below one of the name tests, so that clang-tidy does not take the headers for
# the project's own.
set(nex_exports_folder "${PROJECT_BINARY_DIR}/native_exports")

# Builds <folder>/<name>.lib and <name>.h with the options of nex build.
function(nex_export_library source folder)
    cmake_path(GET source STEM name)
    add_custom_command(OUTPUT "${folder}/${name}.lib" "${folder}/${name}.h"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${folder}"
        # So that no header of an earlier build stands in for one that nex no longer writes.
        COMMAND ${CMAKE_COMMAND} -E rm -f "${folder}/${name}.lib" "${folder}/${name}.h"
        COMMAND ${CMAKE_COMMAND} -E env "NEX_LINKER=${NEX_LLD_LINK_PROGRAM}"
            $<TARGET_FILE:nex> build ${ARGN} -o "${folder}/${name}.lib" "${source}"
        DEPENDS nex "${source}"
        VERBATIM)
endfunction()

set(nex_export_hosts)
foreach(profile IN ITEMS debug release)
    set(folder "${nex_exports_folder}/${profile}")
    set(options)
    if(profile STREQUAL "release")
        set(options --release)
    endif()
    nex_export_library("${PROJECT_SOURCE_DIR}/tests/conformance/pass/payload_export.nex"
        "${folder}" ${options})
    nex_export_library("${CMAKE_CURRENT_SOURCE_DIR}/export_shapes.nex" "${folder}" ${options})
    add_custom_target(nex_exports_${profile} DEPENDS
        "${folder}/payload_export.lib" "${folder}/payload_export.h"
        "${folder}/export_shapes.lib" "${folder}/export_shapes.h")
    foreach(host IN ITEMS export_host.c export_trap_host.c zero_copy_host.c alloc_host.c
            export_header.cpp)
        cmake_path(GET host STEM name)
        set(target nex_${name}_${profile})
        add_executable(${target} ${host})
        add_dependencies(${target} nex_exports_${profile})
        set_target_properties(${target} PROPERTIES
            OUTPUT_NAME ${name} RUNTIME_OUTPUT_DIRECTORY "${folder}"
            LINK_DEPENDS "${folder}/payload_export.lib;${folder}/export_shapes.lib")
        target_include_directories(${target} PRIVATE "${folder}")
        if(host MATCHES "\\.cpp$")
            target_link_libraries(${target} PRIVATE nex_options)
        else()
            target_compile_options(${target} PRIVATE /W4 /WX)
        endif()
        target_link_libraries(${target} PRIVATE "${folder}/payload_export.lib"
            "${folder}/export_shapes.lib" nex_rt)
        list(APPEND nex_export_hosts ${target})
    endforeach()
    # The status, nothing on standard output and the line on standard error.
    add_test(NAME NativeExportDemo.TheTrapIsOnStandardError_${profile} COMMAND ${CMAKE_COMMAND}
        "-DPROGRAM=$<TARGET_FILE:nex_export_trap_host_${profile}>" -DARGUMENTS=255
        "-DSTATUS=${nex_trap_status}"
        "-DLINE=nex: trap: overflow at export_shapes.nex:30:12-30:17"
        -P "${CMAKE_CURRENT_BINARY_DIR}/expect_end.cmake")
endforeach()

add_executable(native_export_demo_test export_test.cpp)
target_include_directories(native_export_demo_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_compile_definitions(native_export_demo_test PRIVATE
    "NEX_NATIVE_EXPORTS=\"${nex_exports_folder}\""
    "NEX_NATIVE_NEX=\"$<TARGET_FILE:nex>\""
    "NEX_NATIVE_READOBJ=\"${NEX_READOBJ_PROGRAM}\"")
target_link_libraries(native_export_demo_test PRIVATE nex_cli nex_options GTest::gtest_main)
add_dependencies(native_export_demo_test nex ${nex_export_hosts})
gtest_discover_tests(native_export_demo_test PROPERTIES TIMEOUT 300)
