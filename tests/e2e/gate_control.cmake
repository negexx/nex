# A negative control of check_corpus_gate.cmake (slice 4 corrective work, B2). It builds, in
# WORK_DIR, what the gate reads for the small corpus fixtures/corpus (four cases in six files) with
# one defect, runs the gate, and requires it to fail with the message of that defect. DEFECT none
# builds the sound state and requires the gate to pass, so that each defect fails the gate for its
# own sake and not because the state that the control builds is wrong.
#   KIND            registered (the test list that ctest gives) or executed (the stamps)
#   DEFECT          see below
#   EXPECT_MESSAGE  text that the failure must contain; empty for DEFECT none
#   CORPUS          the fixture corpus
#   GATE            check_corpus_gate.cmake
#   WORK_DIR        a directory that this script empties and fills
#   registered: EXPECT_CASES, EXPECT_FILES, the counts to give the gate
#     defects: none, stale-count (the counts are wrong), empty-list, missing, renamed,
#              duplicate-name, duplicate-case, misregistered,
#              disabled, will-fail, stray-case, stray-check, empty-corpus
#   executed: RUNNER, NEX, DUMP, VALIDATOR, SCHEMA, to make the stamps by running the cases
#     defects: none, no-stamps, missing, wrong-runs, wrong-files, wrong-case, empty-corpus
cmake_minimum_required(VERSION 3.28)

include("${CMAKE_CURRENT_LIST_DIR}/corpus_cases.cmake")

foreach(name KIND DEFECT CORPUS GATE WORK_DIR)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "gate_control.cmake: ${name} is not defined")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

file(GLOB_RECURSE fixture_files "${CORPUS}/pass/*.nex" "${CORPUS}/fail/*.nex")
nex_corpus_cases_of("${CORPUS}" "${fixture_files}" fixture_cases)

set(gate_corpus "${CORPUS}")
if(DEFECT STREQUAL "empty-corpus")
    set(gate_corpus "${WORK_DIR}/empty")
    file(MAKE_DIRECTORY "${gate_corpus}/pass" "${gate_corpus}/fail")
endif()
set(gate_arguments "-DCORPUS=${gate_corpus}")

# One test of the list that ctest --show-only=json-v1 gives.
function(test_json out name case properties)
    set(command "\"cmake\", \"-P\", \"run_corpus_case.cmake\"")
    if(NOT case STREQUAL "")
        set(command "\"cmake\", \"-DCASE=${case}\", \"-P\", \"run_corpus_case.cmake\"")
    endif()
    set(${out} "{\"name\": \"${name}\", \"command\": [${command}], \"properties\": [${properties}]}"
        PARENT_SCOPE)
endfunction()

if(KIND STREQUAL "registered")
    foreach(name EXPECT_CASES EXPECT_FILES)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "gate_control.cmake: ${name} is not defined")
        endif()
    endforeach()
    set(tests "")
    set(index 0)
    foreach(case IN LISTS fixture_cases)
        nex_corpus_test_name("${case}" test_name)
        set(test_case "${CORPUS}/${case}")
        set(properties "")
        if(index EQUAL 0)
            if(DEFECT STREQUAL "missing")
                math(EXPR index "${index} + 1")
                continue()
            elseif(DEFECT STREQUAL "renamed")
                set(test_name "nex_corpus_renamed")
            elseif(DEFECT STREQUAL "disabled")
                set(properties "{\"name\": \"DISABLED\", \"value\": true}")
            elseif(DEFECT STREQUAL "will-fail")
                set(properties "{\"name\": \"WILL_FAIL\", \"value\": true}")
            elseif(DEFECT STREQUAL "misregistered")
                list(GET fixture_cases 1 other_case)
                set(test_case "${CORPUS}/${other_case}")
            endif()
        endif()
        math(EXPR index "${index} + 1")
        test_json(json "${test_name}" "${test_case}" "${properties}")
        list(APPEND tests "${json}")
    endforeach()
    if(DEFECT STREQUAL "empty-list")
        set(tests "")
    elseif(DEFECT STREQUAL "duplicate-name")
        list(GET tests -1 last_test)
        list(APPEND tests "${last_test}")
    elseif(DEFECT STREQUAL "duplicate-case")
        list(GET fixture_cases 0 first_case)
        test_json(json "nex_corpus_a_second_test" "${CORPUS}/${first_case}" "")
        list(APPEND tests "${json}")
    elseif(DEFECT STREQUAL "stray-case")
        test_json(json "nex_corpus_fail_ghost.nex" "${CORPUS}/fail/ghost.nex" "")
        list(APPEND tests "${json}")
    elseif(DEFECT STREQUAL "stray-check")
        test_json(json "nex_corpus_extra" "" "")
        list(APPEND tests "${json}")
    endif()
    # The checks of the corpus are in the list too, as in the real one.
    foreach(check IN ITEMS nex_corpus_count nex_corpus_registered nex_corpus_setup
            nex_corpus_executed)
        test_json(json "${check}" "" "")
        list(APPEND tests "${json}")
    endforeach()
    list(JOIN tests ", " tests_json)
    file(WRITE "${WORK_DIR}/tests.json" "{\"version\": {\"major\": 1, \"minor\": 0}, "
        "\"tests\": [${tests_json}]}\n")
    list(APPEND gate_arguments -DMODE=registered "-DTEST_LIST=${WORK_DIR}/tests.json"
        -DEXPECT_CASES=${EXPECT_CASES} -DEXPECT_FILES=${EXPECT_FILES})
elseif(KIND STREQUAL "executed")
    foreach(name RUNNER NEX DUMP VALIDATOR SCHEMA)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "gate_control.cmake: ${name} is not defined")
        endif()
    endforeach()
    # What the faithful double says of each case: the run, the file and the line of its one
    # diagnostic.
    set(report_pass/clean.nex "")
    set(report_fail/unresolved.nex ",,NX0301,5")
    set(report_fail/directory_case ",src/b.nex,NX0301,2")
    set(report_fail/two_revisions "rev2,src/a.nex,NX0301,2")
    set(report_fail/module_path ",src/my-file.nex,NX0306,")
    foreach(case IN LISTS fixture_cases)
        nex_corpus_test_name("${case}" test_name)
        set(ENV{NEX_DOUBLE_REPORT} "${report_${case}}")
        execute_process(COMMAND "${CMAKE_COMMAND}" "-DNEX=${NEX}" "-DDUMP=${DUMP}"
            "-DVALIDATOR=${VALIDATOR}" "-DSCHEMA=${SCHEMA}" "-DCASE=${CORPUS}/${case}"
            "-DWORK_DIR=${WORK_DIR}/${test_name}" -P "${RUNNER}"
            RESULT_VARIABLE run_status
            OUTPUT_VARIABLE run_output
            ERROR_VARIABLE run_errors)
        if(NOT run_status EQUAL 0)
            message(FATAL_ERROR "the fixture ${case} does not run clean:\n"
                "${run_output}${run_errors}")
        endif()
    endforeach()
    unset(ENV{NEX_DOUBLE_REPORT})
    nex_corpus_test_name("fail/two_revisions" two_revisions_test)
    nex_corpus_test_name("fail/directory_case" directory_test)
    nex_corpus_test_name("pass/clean.nex" clean_test)
    if(DEFECT STREQUAL "no-stamps")
        file(GLOB stamps "${WORK_DIR}/nex_corpus_*/ran.stamp")
        file(REMOVE ${stamps})
    elseif(DEFECT STREQUAL "missing")
        file(REMOVE "${WORK_DIR}/${clean_test}/ran.stamp")
    elseif(DEFECT STREQUAL "wrong-runs")
        file(WRITE "${WORK_DIR}/${two_revisions_test}/ran.stamp"
            "case=fail/two_revisions runs=1 files=2\n")
    elseif(DEFECT STREQUAL "wrong-files")
        file(WRITE "${WORK_DIR}/${directory_test}/ran.stamp"
            "case=fail/directory_case runs=1 files=1\n")
    elseif(DEFECT STREQUAL "wrong-case")
        file(WRITE "${WORK_DIR}/${clean_test}/ran.stamp" "case=pass/other.nex runs=1 files=1\n")
    endif()
    list(APPEND gate_arguments -DMODE=executed "-DWORK_ROOT=${WORK_DIR}")
else()
    message(FATAL_ERROR "gate_control.cmake: KIND is '${KIND}', not registered or executed")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" ${gate_arguments} -P "${GATE}"
    RESULT_VARIABLE gate_status
    OUTPUT_VARIABLE gate_output
    ERROR_VARIABLE gate_errors)
set(streams "\nstdout:\n${gate_output}\nstderr:\n${gate_errors}")
if(DEFECT STREQUAL "none")
    if(NOT gate_status EQUAL 0)
        message(FATAL_ERROR "the gate fails on the sound state (exit ${gate_status})${streams}")
    endif()
    message(STATUS "the gate passes on the sound state")
    return()
endif()
if(NOT DEFINED EXPECT_MESSAGE OR EXPECT_MESSAGE STREQUAL "")
    message(FATAL_ERROR "gate_control.cmake: EXPECT_MESSAGE is not defined for DEFECT ${DEFECT}")
endif()
if(gate_status EQUAL 0)
    message(FATAL_ERROR "the gate passes with the defect ${DEFECT}, but it must fail${streams}")
endif()
# CMake wraps the lines of a message at a space, so each run of white space counts as one space.
string(REGEX REPLACE "[ \t\r\n]+" " " flat_errors "${gate_errors}")
string(FIND "${flat_errors}" "${EXPECT_MESSAGE}" position)
if(NOT gate_status EQUAL 1 OR position EQUAL -1)
    message(FATAL_ERROR "the gate does not fail with '${EXPECT_MESSAGE}' for the defect "
        "${DEFECT}, exit ${gate_status}${streams}")
endif()
message(STATUS "the gate fails with the defect ${DEFECT}: '${EXPECT_MESSAGE}'")
