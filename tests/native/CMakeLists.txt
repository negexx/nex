# Tests of the native backend. Added only with NEX_ENABLE_LLVM=ON.

# The target machine. It includes LLVM's headers, as system headers and without RTTI, like nex_llvm.
add_executable(native_target_test target_test.cpp)
target_include_directories(native_target_test SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_options(native_target_test PRIVATE /GR-)
target_link_libraries(native_target_test PRIVATE nex_llvm nex_options GTest::gtest_main)
gtest_discover_tests(native_target_test)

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
