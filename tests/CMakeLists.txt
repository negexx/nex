find_package(GTest CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(nlohmann_json_schema_validator CONFIG REQUIRED)
include(GoogleTest)

# The test interpreter of the IR, which the unit tests link.
add_subdirectory(ir)
add_subdirectory(unit)
# End-to-end tests of the built nex binary.
add_subdirectory(e2e)
if(NEX_ENABLE_LLVM)
    add_subdirectory(native)
endif()

# The slice 1 corpus checker, built from its own directory. corpus_lint_test includes
# corpus_lint.hpp and has its own main, so it does not link GoogleTest.
add_executable(corpus_lint conformance/tools/corpus_lint.cpp)
target_link_libraries(corpus_lint PRIVATE nex_options)

add_executable(corpus_lint_test conformance/tools/corpus_lint_test.cpp)
target_link_libraries(corpus_lint_test PRIVATE nex_options)

add_test(NAME corpus_lint_test COMMAND corpus_lint_test)
add_test(NAME corpus_lint_corpus
    COMMAND corpus_lint "${CMAKE_SOURCE_DIR}/tests/conformance"
            "${CMAKE_SOURCE_DIR}/docs/contracts/diagnostic-codes.md")
