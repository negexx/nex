# End-to-end tests of the built nex binary. Each test runs run_nex_check.cmake, which starts nex
# with exact arguments and checks its exit status and what it writes to each stream. Each JSON
# document is validated by nex_json_validate against the checked-in schema.
add_executable(nex_json_validate nex_json_validate.cpp)
target_link_libraries(nex_json_validate PRIVATE nex_options nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)

set(nex_e2e_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
set(nex_e2e_schema "${PROJECT_SOURCE_DIR}/docs/contracts/diagnostics.schema.json")

# Adds one test. ARGS is the list of arguments for nex, STATUS, STDOUT and STDERR are the checks
# that run_nex_check.cmake describes, CODE is the exact code of the one diagnostic that a JSON
# document must hold (a JSON test without CODE must get an empty document), and LINE, with CODE, is
# the line on which that diagnostic starts.
# The ARGS list is joined with "|", so an argument that contains "|" or ";" breaks its test; no
# test has one (accepted).
function(nex_add_check_test name)
    cmake_parse_arguments(TEST "" "STATUS;STDOUT;STDERR;CODE;LINE;COPY_FROM;COPY_TO" "ARGS" ${ARGN})
    string(REPLACE ";" "|" joined_args "${TEST_ARGS}")
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
        "-DNEX=$<TARGET_FILE:nex>"
        "-DVALIDATOR=$<TARGET_FILE:nex_json_validate>"
        "-DSCHEMA=${nex_e2e_schema}"
        "-DNEX_ARGS=${joined_args}"
        "-DEXPECT_STATUS=${TEST_STATUS}"
        "-DEXPECT_STDOUT=${TEST_STDOUT}"
        "-DEXPECT_CODE=${TEST_CODE}"
        "-DEXPECT_LINE=${TEST_LINE}"
        "-DEXPECT_STDERR=${TEST_STDERR}"
        "-DCOPY_FROM=${TEST_COPY_FROM}"
        "-DCOPY_TO=${TEST_COPY_TO}"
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
    CODE NX0001 ARGS check --json "${nex_missing}")
nex_add_check_test(nex_check_missing_text STATUS 1 STDOUT empty
    STDERR "error[NX0001]: cannot read " ARGS check "${nex_missing}")
nex_add_check_test(nex_check_invalid_utf8_json STATUS 1 STDOUT json STDERR ""
    CODE NX0101 LINE 1 ARGS check --json "${nex_invalid}")
nex_add_check_test(nex_check_invalid_utf8_text STATUS 1 STDOUT empty
    STDERR "error[NX0101]: invalid UTF-8 byte sequence" ARGS check "${nex_invalid}")

# One syntax error per code of the parser. The valid fixture above is a valid Nex program, so its
# tests show that a file with no syntax error gets no diagnostic.
foreach(syntax_case IN ITEMS "NX0102|2" "NX0103|2" "NX0104|1")
    string(REPLACE "|" ";" syntax_case "${syntax_case}")
    list(GET syntax_case 0 syntax_code)
    list(GET syntax_case 1 syntax_line)
    string(TOLOWER "${syntax_code}" syntax_name)
    set(syntax_fixture "${nex_e2e_fixtures}/syntax_${syntax_name}.nex")
    nex_add_check_test(nex_check_syntax_${syntax_name}_json STATUS 1 STDOUT json STDERR ""
        CODE ${syntax_code} LINE ${syntax_line} ARGS check --json "${syntax_fixture}")
    nex_add_check_test(nex_check_syntax_${syntax_name}_text STATUS 1 STDOUT empty
        STDERR "error[${syntax_code}]: " ARGS check "${syntax_fixture}")
endforeach()

nex_add_check_test(nex_usage_no_arguments STATUS 2 STDOUT empty STDERR "nex: missing command")
nex_add_check_test(nex_usage_unknown_option STATUS 2 STDOUT empty
    STDERR "nex: unknown option '--bogus'" ARGS check --bogus "${nex_valid}")
nex_add_check_test(nex_usage_json_after_file STATUS 2 STDOUT empty
    STDERR "nex: --json must come before the file" ARGS check "${nex_valid}" --json)

# A path with a character that is not ASCII, in the active code page. nex reads its arguments as
# bytes of that page, so these tests cover the conversion to a native path. They are registered only
# on Windows, and only when the code page is 1252 or 65001 (UTF-8), because the CMake files here are
# UTF-8 and the accented names below are the bytes of those two pages that nex can open.
if(WIN32)
    cmake_host_system_information(RESULT nex_acp QUERY WINDOWS_REGISTRY
        "HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage" VALUE ACP)
    if(nex_acp STREQUAL "1252" OR nex_acp STREQUAL "65001")
        set(nex_accented "${CMAKE_CURRENT_BINARY_DIR}/café.nex")
        nex_add_check_test(nex_check_accented_path_json STATUS 0 STDOUT json STDERR ""
            COPY_FROM "${nex_valid}" COPY_TO "${nex_accented}" ARGS check --json "${nex_accented}")
        nex_add_check_test(nex_check_accented_missing_json STATUS 1 STDOUT json STDERR ""
            CODE NX0001 ARGS check --json "${CMAKE_CURRENT_BINARY_DIR}/cafè_absent.nex")
    else()
        message(STATUS "nex_check_accented_* skipped: the active code page is ${nex_acp}, not 1252 "
            "or 65001")
    endif()
else()
    message(STATUS "nex_check_accented_* skipped: Windows only")
endif()

# A dangling link in a package is reported, not skipped. A directory junction needs no privilege,
# so this runs where the symbolic link tests of package_command_test skip. It is for the MSVC library
# only: MinGW's libstdc++ sees a junction as a directory, not as a link.
if(MSVC)
    foreach(nex_dangling_case IN ITEMS "manifest|nex.toml|NX0003" "source|src/gone.nex|NX0001")
        string(REPLACE "|" ";" nex_dangling_case "${nex_dangling_case}")
        list(GET nex_dangling_case 0 nex_dangling_name)
        list(GET nex_dangling_case 1 nex_dangling_link)
        list(GET nex_dangling_case 2 nex_dangling_code)
        add_test(NAME nex_dangling_${nex_dangling_name} COMMAND ${CMAKE_COMMAND}
            "-DNEX=$<TARGET_FILE:nex>"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/nex_dangling_${nex_dangling_name}"
            "-DLINK=${nex_dangling_link}"
            "-DEXPECT_CODE=${nex_dangling_code}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_dangling_link.cmake")
    endforeach()
endif()

# Negative controls: with --expect-invalid the validator returns 0 only when it read and parsed both
# files and the schema reports an error, so a validator that accepts everything, a document that is
# valid, and a path that cannot be read (a missing fixture) all fail these tests.
add_test(NAME nex_json_validate_rejects_wrong_schema_version COMMAND
    $<TARGET_FILE:nex_json_validate> --expect-invalid "${nex_e2e_schema}"
    "${nex_e2e_fixtures}/wrong_schema_version.json")
add_test(NAME nex_json_validate_rejects_missing_diagnostics COMMAND
    $<TARGET_FILE:nex_json_validate> --expect-invalid "${nex_e2e_schema}"
    "${nex_e2e_fixtures}/missing_diagnostics.json")

# The conformance corpus, end to end (slice 3, step 13). A case is an entry of pass/ or fail/: a
# .nex file or a directory of them. Each case is one test, which run_corpus_case.cmake checks, and
# nex_corpus_count checks that the corpus has 106 cases in 121 .nex files. The names start with
# nex_corpus, so ctest -R nex_corpus runs them all.
set(nex_corpus_root "${PROJECT_SOURCE_DIR}/tests/conformance")
set(nex_corpus_script "${CMAKE_CURRENT_SOURCE_DIR}/run_corpus_case.cmake")
file(GLOB_RECURSE nex_corpus_files CONFIGURE_DEPENDS
    "${nex_corpus_root}/pass/*.nex" "${nex_corpus_root}/fail/*.nex")
set(nex_corpus_cases "")
foreach(nex_corpus_file IN LISTS nex_corpus_files)
    file(RELATIVE_PATH nex_corpus_relative "${nex_corpus_root}" "${nex_corpus_file}")
    string(REGEX MATCH "^(pass|fail)/[^/]+" nex_corpus_case "${nex_corpus_relative}")
    list(APPEND nex_corpus_cases "${nex_corpus_case}")
endforeach()
list(REMOVE_DUPLICATES nex_corpus_cases)
foreach(nex_corpus_case IN LISTS nex_corpus_cases)
    string(REPLACE "/" "_" nex_corpus_name "${nex_corpus_case}")
    add_test(NAME nex_corpus_${nex_corpus_name} COMMAND ${CMAKE_COMMAND}
        "-DNEX=$<TARGET_FILE:nex>"
        "-DVALIDATOR=$<TARGET_FILE:nex_json_validate>"
        "-DDUMP=$<TARGET_FILE:nex_syntax_dump>"
        "-DSCHEMA=${nex_e2e_schema}"
        "-DCASE=${nex_corpus_root}/${nex_corpus_case}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/nex_corpus_${nex_corpus_name}"
        -P "${nex_corpus_script}")
endforeach()
add_test(NAME nex_corpus_count COMMAND ${CMAKE_COMMAND}
    "-DCORPUS=${nex_corpus_root}" "-DEXPECT_CASES=106" "-DEXPECT_FILES=121"
    -P "${nex_corpus_script}")

# Golden output of both --emit forms (slice 4, task 9), on two programs of the corpus. The golden
# files hold exactly the strings of the NamesRender tests.
foreach(nex_emit_case IN ITEMS multi_module_decoder pub_import_reexport)
    foreach(nex_emit_form IN ITEMS interface deps)
        set(nex_emit_name nex_emit_${nex_emit_case}_${nex_emit_form})
        add_test(NAME ${nex_emit_name} COMMAND ${CMAKE_COMMAND}
            "-DNEX=$<TARGET_FILE:nex>"
            "-DNEX_ARGS=check|--emit=${nex_emit_form}|${nex_corpus_root}/pass/${nex_emit_case}"
            "-DEXPECT_FILE=${nex_e2e_fixtures}/emit/${nex_emit_case}.${nex_emit_form}.txt"
            "-DOUT_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/${nex_emit_name}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_nex_emit.cmake")
    endforeach()
endforeach()

# A null path with a range breaks the location rule, so the schema must reject it.
add_test(NAME nex_json_validate_rejects_null_path_with_range COMMAND
    $<TARGET_FILE:nex_json_validate> --expect-invalid "${nex_e2e_schema}"
    "${nex_e2e_fixtures}/null_path_with_range.json")

# Controls on the validator's exit status. expect_status.cmake checks the exact status, because a
# WILL_FAIL test would pass for any failure: a usage error is 2, and a valid document or a missing
# file under --expect-invalid is 1.
set(nex_status_script "${CMAKE_CURRENT_SOURCE_DIR}/expect_status.cmake")
set(nex_validate_expect_invalid
    "$<TARGET_FILE:nex_json_validate>|--expect-invalid|${nex_e2e_schema}")
add_test(NAME nex_json_validate_expect_invalid_needs_two_files COMMAND ${CMAKE_COMMAND}
    "-DCMD=${nex_validate_expect_invalid}" -DEXPECT_STATUS=2 -P "${nex_status_script}")
# The option after the schema is a usage error too, not a file name.
add_test(NAME nex_json_validate_expect_invalid_after_schema_is_usage COMMAND ${CMAKE_COMMAND}
    "-DCMD=$<TARGET_FILE:nex_json_validate>|${nex_e2e_schema}|--expect-invalid"
    -DEXPECT_STATUS=2 -P "${nex_status_script}")
add_test(NAME nex_json_validate_expect_invalid_rejects_valid_document COMMAND ${CMAKE_COMMAND}
    "-DCMD=${nex_validate_expect_invalid}|${nex_e2e_fixtures}/valid_document.json"
    -DEXPECT_STATUS=1 -P "${nex_status_script}")
add_test(NAME nex_json_validate_expect_invalid_rejects_missing_file COMMAND ${CMAKE_COMMAND}
    "-DCMD=${nex_validate_expect_invalid}|${nex_e2e_fixtures}/does_not_exist.json"
    -DEXPECT_STATUS=1 -P "${nex_status_script}")
