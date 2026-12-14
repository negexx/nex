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

# Front end tests link nex_frontend and run from the repository root, so that they can read docs/
# and tests/conformance/ by relative path.
function(nex_add_frontend_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_frontend nex_options GTest::gtest_main)
    gtest_discover_tests(${name} WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
endfunction()

nex_add_frontend_test(lexer_test lexer_test.cpp)
