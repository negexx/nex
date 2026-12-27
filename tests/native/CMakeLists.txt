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
