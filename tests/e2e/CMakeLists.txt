# End-to-end tests of the built nex binary. Each test runs run_nex_check.cmake, which starts nex
# with exact arguments and checks its exit status and what it writes to each stream. Each JSON
# document is validated by nex_json_validate against the checked-in schema.
add_executable(nex_json_validate nex_json_validate.cpp)
target_link_libraries(nex_json_validate PRIVATE nex_options nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)

set(nex_e2e_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
set(nex_e2e_schema "${PROJECT_SOURCE_DIR}/docs/contracts/diagnostics.schema.json")

# Adds one test. ARGS is the list of arguments for nex, STATUS, STDOUT and STDERR are the checks
# that run_nex_check.cmake describes, and STDOUT_CONTAINS is an optional text that stdout must hold.
# The ARGS list is joined with "|", so an argument that contains "|" or ";" breaks its test; no
# test has one (accepted).
function(nex_add_check_test name)
    cmake_parse_arguments(TEST "" "STATUS;STDOUT;STDERR;STDOUT_CONTAINS" "ARGS" ${ARGN})
    string(REPLACE ";" "|" joined_args "${TEST_ARGS}")
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
        "-DNEX=$<TARGET_FILE:nex>"
        "-DVALIDATOR=$<TARGET_FILE:nex_json_validate>"
        "-DSCHEMA=${nex_e2e_schema}"
        "-DNEX_ARGS=${joined_args}"
        "-DEXPECT_STATUS=${TEST_STATUS}"
        "-DEXPECT_STDOUT=${TEST_STDOUT}"
        "-DEXPECT_STDOUT_CONTAINS=${TEST_STDOUT_CONTAINS}"
        "-DEXPECT_STDERR=${TEST_STDERR}"
        "-DOUT_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/${name}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/run_nex_check.cmake")
endfunction()

set(nex_valid "${nex_e2e_fixtures}/valid.nex")
set(nex_invalid "${nex_e2e_fixtures}/invalid_utf8.nex")
set(nex_missing "${nex_e2e_fixtures}/does_not_exist.nex")

nex_add_check_test(nex_check_valid_json STATUS 0 STDOUT json STDERR ""
    ARGS check --json "${nex_valid}")
nex_add_check_test(nex_check_valid_text STATUS 0 STDOUT empty STDERR ""
    ARGS check "${nex_valid}")
nex_add_check_test(nex_check_missing_json STATUS 1 STDOUT json STDERR ""
    STDOUT_CONTAINS NX0001 ARGS check --json "${nex_missing}")
nex_add_check_test(nex_check_missing_text STATUS 1 STDOUT empty
    STDERR "error[NX0001]: cannot read " ARGS check "${nex_missing}")
nex_add_check_test(nex_check_invalid_utf8_json STATUS 1 STDOUT json STDERR ""
    STDOUT_CONTAINS NX0101 ARGS check --json "${nex_invalid}")
nex_add_check_test(nex_check_invalid_utf8_text STATUS 1 STDOUT empty
    STDERR "error[NX0101]: invalid UTF-8 byte sequence" ARGS check "${nex_invalid}")
nex_add_check_test(nex_usage_no_arguments STATUS 2 STDOUT empty STDERR "nex: missing command")
nex_add_check_test(nex_usage_unknown_option STATUS 2 STDOUT empty
    STDERR "nex: unknown option '--bogus'" ARGS check --bogus "${nex_valid}")
nex_add_check_test(nex_usage_json_after_file STATUS 2 STDOUT empty
    STDERR "nex: --json must come before the file" ARGS check "${nex_valid}" --json)

# Negative controls: the validator must reject these two documents with a schema error, so each test
# passes only when that error text appears. A validator that accepted everything, or a wrong path
# (which prints "cannot read or parse"), would fail them.
add_test(NAME nex_json_validate_rejects_wrong_schema_version COMMAND
    $<TARGET_FILE:nex_json_validate> "${nex_e2e_schema}"
    "${nex_e2e_fixtures}/wrong_schema_version.json")
set_tests_properties(nex_json_validate_rejects_wrong_schema_version PROPERTIES
    PASS_REGULAR_EXPRESSION "/schema_version: instance not const")
add_test(NAME nex_json_validate_rejects_missing_diagnostics COMMAND
    $<TARGET_FILE:nex_json_validate> "${nex_e2e_schema}"
    "${nex_e2e_fixtures}/missing_diagnostics.json")
set_tests_properties(nex_json_validate_rejects_missing_diagnostics PROPERTIES
    PASS_REGULAR_EXPRESSION "required property 'diagnostics' not found")
