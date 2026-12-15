# One executable per unit, named <unit>_test, discovered by CTest through GoogleTest.
function(nex_add_unit_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_support nex_options GTest::gtest_main)
    gtest_discover_tests(${name})
endfunction()

nex_add_unit_test(std_features_test std_features_test.cpp)
nex_add_unit_test(utf8_test utf8_test.cpp)
nex_add_unit_test(source_map_test source_map_test.cpp)
nex_add_unit_test(diagnostic_test diagnostic_test.cpp)
nex_add_unit_test(text_render_test text_render_test.cpp)
nex_add_unit_test(json_render_test json_render_test.cpp)
target_link_libraries(json_render_test PRIVATE nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)

nex_add_unit_test(check_command_test check_command_test.cpp)
target_link_libraries(check_command_test PRIVATE nex_cli nlohmann_json::nlohmann_json)

# Front end tests link nex_frontend. They find docs/ and tests/conformance/ through repo_root() in
# parse_fixture.hpp, not through the working directory: a WORKING_DIRECTORY on gtest_discover_tests
# makes CMake write its discovery JSON into that directory, the source tree.
function(nex_add_frontend_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_frontend nex_options GTest::gtest_main)
    gtest_discover_tests(${name})
endfunction()

nex_add_frontend_test(lexer_test lexer_test.cpp)
nex_add_frontend_test(parser_test parser_test.cpp)
nex_add_frontend_test(syntax_codes_test syntax_codes_test.cpp)

# The allocation test replaces the global allocation functions to count them, so it is its own
# executable and no other test links alloc_counter.cpp. See alloc_count_test.cpp.
nex_add_frontend_test(alloc_count_test alloc_count_test.cpp alloc_counter.cpp)

# The test support of the syntax tree (slice 3, step 4b): the dump, the validators and the digest.
# It is test-only and has no contract. The tests and nex_syntax_dump share this one library.
add_library(nex_syntax_test_support STATIC syntax_check.cpp syntax_dump.cpp)
target_link_libraries(nex_syntax_test_support PUBLIC nex_frontend nex_options)

# nex_syntax_dump <file> prints the dump of a file's tree (a test-only tool, see syntax_dump_main.cpp).
add_executable(nex_syntax_dump syntax_dump_main.cpp)
target_link_libraries(nex_syntax_dump PRIVATE nex_syntax_test_support nex_options)

nex_add_frontend_test(field_sensitivity_test field_sensitivity_test.cpp)
nex_add_frontend_test(syntax_support_test syntax_support_test.cpp)
target_link_libraries(field_sensitivity_test PRIVATE nex_syntax_test_support)
target_link_libraries(syntax_support_test PRIVATE nex_syntax_test_support)
target_link_libraries(parser_test PRIVATE nex_syntax_test_support)
target_link_libraries(alloc_count_test PRIVATE nex_syntax_test_support)
