# Checks one case of the conformance corpus (slice 3, step 13), or counts the corpus.
#
# Case mode. CASE is a case of tests/conformance/pass or fail: a .nex file, or a directory of them.
#   NEX          the nex driver, run as nex check --json <file>
#   DUMP         nex_syntax_dump, run as nex_syntax_dump <file>
#   VALIDATOR    nex_json_validate, which checks the JSON document against SCHEMA
#   WORK_DIR     a directory for the captured streams (created here)
# The header file is the first .nex file of the case in byte order of its path below CASE. The
# run of "//! " lines at its start holds "//! expect: <value>", and the value is one of:
#   ok                 a pass/ case: every file is clean
#   NXnnnn line N      a single-file case
#   NXnnnn <path>:N    a directory case, <path> is the file that gives the diagnostic
# For a syntax code (NX0101 to NX0103; NX0104 is a limit of this compiler, not a rule of the
# language, so no corpus program expects it, as in the in-process corpus test) the named file
# gives exactly one diagnostic, with that code on line N, and the other files are clean. Any
# other code is semantic: nex check has no semantic checker yet, so every file of the case is
# clean. For every file, nex check --json and nex_syntax_dump each run twice, and each pair must
# give the same exit status and byte-identical standard output and standard error. Then nex
# check exits 1 or 0 as its file must, and the JSON document validates.
#
# Count mode. CORPUS is tests/conformance, EXPECT_CASES and EXPECT_FILES are the counts. A case is
# an entry of pass/ or fail/ that holds a .nex file, so the counts are the number of such entries
# and the number of .nex files.
#
# Run as: cmake -DNEX=... -DVALIDATOR=... -DDUMP=... -DSCHEMA=... -DCASE=... -DWORK_DIR=...
#                -P run_corpus_case.cmake
#     or: cmake -DCORPUS=... -DEXPECT_CASES=106 -DEXPECT_FILES=121 -P run_corpus_case.cmake
# Any mismatch stops with FATAL_ERROR. CMakeLists.txt registers one test per case.
cmake_minimum_required(VERSION 3.28)

if(DEFINED CORPUS)
    foreach(name EXPECT_CASES EXPECT_FILES)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "run_corpus_case.cmake: ${name} is not defined")
        endif()
    endforeach()
    file(GLOB_RECURSE corpus_files "${CORPUS}/pass/*.nex" "${CORPUS}/fail/*.nex")
    set(corpus_cases "")
    foreach(corpus_file IN LISTS corpus_files)
        file(RELATIVE_PATH corpus_relative "${CORPUS}" "${corpus_file}")
        string(REGEX MATCH "^(pass|fail)/[^/]+" corpus_case "${corpus_relative}")
        list(APPEND corpus_cases "${corpus_case}")
    endforeach()
    list(REMOVE_DUPLICATES corpus_cases)
    list(LENGTH corpus_cases case_count)
    list(LENGTH corpus_files file_count)
    if(NOT case_count EQUAL EXPECT_CASES OR NOT file_count EQUAL EXPECT_FILES)
        message(FATAL_ERROR "the corpus has ${case_count} cases in ${file_count} .nex files, "
            "expected ${EXPECT_CASES} cases in ${EXPECT_FILES} files")
    endif()
    message(STATUS "the corpus has ${case_count} cases in ${file_count} .nex files")
    return()
endif()

foreach(name NEX VALIDATOR DUMP SCHEMA CASE WORK_DIR)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "run_corpus_case.cmake: ${name} is not defined")
    endif()
endforeach()

# Runs the command after the first two arguments twice, and requires both runs to give the same
# exit status and byte-identical standard output and standard error. The status of the first run
# is set in the variable named by status_var. The streams are kept in stem.1.stdout, stem.1.stderr,
# and the same with 2 for the second run. what names the file in a failure message.
function(run_twice status_var what stem)
    set(statuses "")
    foreach(run IN ITEMS 1 2)
        execute_process(COMMAND ${ARGN}
            RESULT_VARIABLE run_status
            OUTPUT_FILE "${stem}.${run}.stdout"
            ERROR_FILE "${stem}.${run}.stderr")
        list(APPEND statuses "${run_status}")
    endforeach()
    list(GET statuses 0 first_status)
    list(GET statuses 1 second_status)
    if(NOT first_status STREQUAL second_status)
        message(FATAL_ERROR "${what}: the two runs exit ${first_status} and ${second_status}")
    endif()
    foreach(channel IN ITEMS stdout stderr)
        file(SHA256 "${stem}.1.${channel}" first_digest)
        file(SHA256 "${stem}.2.${channel}" second_digest)
        if(NOT first_digest STREQUAL second_digest)
            message(FATAL_ERROR "${what}: the two runs differ in ${channel}")
        endif()
    endforeach()
    set(${status_var} "${first_status}" PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${WORK_DIR}")

# The case: its kind, which is the name of its parent (pass or fail), and its files in byte order.
get_filename_component(case_parent "${CASE}" DIRECTORY)
get_filename_component(case_kind "${case_parent}" NAME)
if(IS_DIRECTORY "${CASE}")
    file(GLOB_RECURSE case_files "${CASE}/*.nex")
    list(SORT case_files)
else()
    set(case_files "${CASE}")
endif()
list(LENGTH case_files file_count)
if(file_count EQUAL 0)
    message(FATAL_ERROR "${CASE} holds no .nex file")
endif()

# The expectation, from the header file: the first file of the case. The header is the run of
# "//! " lines at its start, and its expect line is the one that gives the value.
list(GET case_files 0 header_file)
# A UTF-8 byte order mark at the start of a file is ignored (conformance-corpus contract).
file(READ "${header_file}" header_start HEX LIMIT 3)
if(header_start STREQUAL "efbbbf")
    file(READ "${header_file}" header_text OFFSET 3)
else()
    file(READ "${header_file}" header_text)
endif()
string(REGEX MATCH "^(//! [^\r\n]*(\r?\n|$))*" header_block "${header_text}")
string(REGEX MATCH "//! expect: ([^\r\n]*)" expect_match "${header_block}")
if(expect_match STREQUAL "")
    message(FATAL_ERROR "${header_file}: its header has no //! expect: line")
endif()
string(STRIP "${CMAKE_MATCH_1}" expected)
set(expect_ok FALSE)
set(expect_path "")
set(expect_code "")
set(expect_number "")
set(named_file "")
if(expected STREQUAL "ok")
    set(expect_ok TRUE)
elseif(expected MATCHES "^(NX[0-9][0-9][0-9][0-9]) line ([0-9]+)$")
    set(expect_code "${CMAKE_MATCH_1}")
    set(expect_number "${CMAKE_MATCH_2}")
    if(IS_DIRECTORY "${CASE}")
        message(FATAL_ERROR "${CASE}: a directory case names its file as <path>:N")
    endif()
    set(named_file "${CASE}")
elseif(expected MATCHES "^(NX[0-9][0-9][0-9][0-9]) (.+):([0-9]+)$")
    set(expect_code "${CMAKE_MATCH_1}")
    set(expect_path "${CMAKE_MATCH_2}")
    set(expect_number "${CMAKE_MATCH_3}")
    if(NOT IS_DIRECTORY "${CASE}")
        message(FATAL_ERROR "${CASE}: a single-file case names its line as NXnnnn line N")
    endif()
    set(named_file "${CASE}/${expect_path}")
else()
    message(FATAL_ERROR "${header_file}: expect value '${expected}' is not ok, NXnnnn line N "
        "or NXnnnn <path>:N")
endif()
if(case_kind STREQUAL "pass" AND NOT expect_ok)
    message(FATAL_ERROR "${CASE}: a pass/ case must expect ok")
elseif(NOT case_kind STREQUAL "pass" AND expect_ok)
    message(FATAL_ERROR "${CASE}: a fail/ case must expect a code")
endif()

# A syntax program gives one diagnostic, on its named file. Any other file of it, and every file
# of a semantic case or a pass/ case, is clean.
set(is_syntax FALSE)
if(expect_code MATCHES "^NX010[1-3]$")
    set(is_syntax TRUE)
endif()
set(named_seen FALSE)
set(index 0)
foreach(case_file IN LISTS case_files)
    math(EXPR index "${index} + 1")
    set(stem "${WORK_DIR}/file${index}")
    set(what "${case_file}")
    set(must_report FALSE)
    if(is_syntax AND case_file STREQUAL named_file)
        set(must_report TRUE)
        set(named_seen TRUE)
    endif()
    if(must_report)
        set(expect_status 1)
    else()
        set(expect_status 0)
    endif()

    run_twice(check_status "${what} (nex check --json)" "${stem}.check"
        "${NEX}" check --json "${case_file}")
    file(READ "${stem}.check.1.stdout" document)
    file(READ "${stem}.check.1.stderr" check_errors)
    if(NOT check_status EQUAL expect_status)
        message(FATAL_ERROR "${what}: nex check --json exits ${check_status}, "
            "expected ${expect_status}\n${document}${check_errors}")
    endif()

    execute_process(COMMAND "${VALIDATOR}" "${SCHEMA}" "${stem}.check.1.stdout"
        RESULT_VARIABLE validation_status
        OUTPUT_VARIABLE validation_output
        ERROR_VARIABLE validation_errors)
    if(NOT validation_status EQUAL 0)
        message(FATAL_ERROR "${what}: the JSON document is not valid:\n"
            "${validation_output}${validation_errors}")
    endif()

    string(JSON diagnostic_count LENGTH "${document}" diagnostics)
    if(must_report)
        if(NOT diagnostic_count EQUAL 1)
            message(FATAL_ERROR "${what}: ${diagnostic_count} diagnostics, expected 1\n${document}")
        endif()
        string(JSON found_code GET "${document}" diagnostics 0 code)
        if(NOT found_code STREQUAL expect_code)
            message(FATAL_ERROR "${what}: the code is ${found_code}, expected ${expect_code}")
        endif()
        string(JSON found_line GET "${document}" diagnostics 0 location range start line)
        if(NOT found_line EQUAL expect_number)
            message(FATAL_ERROR "${what}: the diagnostic is on line ${found_line}, "
                "expected ${expect_number}")
        endif()
    elseif(NOT diagnostic_count EQUAL 0)
        message(FATAL_ERROR "${what}: ${diagnostic_count} diagnostics, expected none\n${document}")
    endif()

    run_twice(dump_status "${what} (nex_syntax_dump)" "${stem}.dump" "${DUMP}" "${case_file}")
    if(NOT dump_status EQUAL 0)
        message(FATAL_ERROR "${what}: nex_syntax_dump exits ${dump_status}, expected 0")
    endif()
endforeach()

if(is_syntax AND NOT named_seen)
    message(FATAL_ERROR "${CASE}: the file '${expect_path}' that its header names is not "
        "one of its files")
endif()
message(STATUS "${CASE}: ${file_count} file(s), expect ${expected}")
