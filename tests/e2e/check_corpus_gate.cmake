# The gate on the corpus tests themselves (slice 4 corrective work, B2). run_corpus_case.cmake shows
# that a case that ran is right. This script shows that every case has its test and that every test
# ran, so a case that is not registered, or a test that did not run to its end, fails the full run
# instead of leaving it green. The truth about the corpus is always read again from the disk, never
# from a value that CMake fixed at configure time.
#
#   MODE=registered  the tests that CTest has registered are exactly the cases on the disk.
#     CORPUS           tests/conformance
#     EXPECT_CASES, EXPECT_FILES  the counts of cases and of .nex files that the corpus has today
#     CTEST, BINARY_DIR  the ctest command and the build directory, which it is asked for its tests
#                        (ctest --show-only=json-v1); or TEST_LIST, a file that holds such a list,
#                        for the negative controls
#     Every case has one test, named as corpus_cases.cmake says, that runs that case (-DCASE=), no
#     other test runs it, and no test is disabled or expected to fail. A test whose name starts
#     with nex_corpus_ is a case test, which runs a case that is on the disk, or one of the checks
#     that this file and run_corpus_case.cmake make.
#   MODE=setup       removes the stamps of an earlier run, so that a stamp that is found later was
#     written by this run.
#     WORK_ROOT        the directory that holds the working directory of each case test
#   MODE=executed    every case on the disk has a stamp, which says that its test ran to its end
#     with the runs and the files that the case has (run_corpus_case.cmake writes it last).
#     CORPUS, WORK_ROOT
#
# Run as: cmake -DMODE=... -D... -P check_corpus_gate.cmake
# Any problem stops with FATAL_ERROR, which lists each problem on a line of its own.
cmake_minimum_required(VERSION 3.28)

include("${CMAKE_CURRENT_LIST_DIR}/corpus_cases.cmake")

# The names of the checks of the corpus: the tests of the prefix that run no case.
set(nex_corpus_checks nex_corpus_count nex_corpus_registered nex_corpus_setup nex_corpus_executed)

foreach(name MODE)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "check_corpus_gate.cmake: ${name} is not defined")
    endif()
endforeach()

# Adds a line to the problems: the arguments, joined.
function(problem)
    string(CONCAT line ${ARGN})
    string(APPEND problems "\n  ${line}")
    set(problems "${problems}" PARENT_SCOPE)
endfunction()

# Sets the variable named by out to the id of each case on the disk, and the count of .nex files.
function(scan_corpus corpus cases_var files_var)
    file(GLOB_RECURSE files "${corpus}/pass/*.nex" "${corpus}/fail/*.nex")
    nex_corpus_cases_of("${corpus}" "${files}" cases)
    list(LENGTH files file_count)
    set(${cases_var} "${cases}" PARENT_SCOPE)
    set(${files_var} "${file_count}" PARENT_SCOPE)
endfunction()

set(problems "")

if(MODE STREQUAL "setup")
    foreach(name WORK_ROOT)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "check_corpus_gate.cmake: ${name} is not defined")
        endif()
    endforeach()
    file(GLOB stamps "${WORK_ROOT}/nex_corpus_*/ran.stamp")
    list(LENGTH stamps stamp_count)
    if(stamp_count GREATER 0)
        file(REMOVE ${stamps})
    endif()
    message(STATUS "removed ${stamp_count} stamp(s) of an earlier run")
    return()
endif()

foreach(name CORPUS)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "check_corpus_gate.cmake: ${name} is not defined")
    endif()
endforeach()
file(TO_CMAKE_PATH "${CORPUS}" corpus)
scan_corpus("${corpus}" disk_cases disk_file_count)
list(LENGTH disk_cases disk_case_count)
if(disk_case_count EQUAL 0)
    problem("${corpus} holds no case: an empty corpus verifies nothing")
endif()

if(MODE STREQUAL "registered")
    foreach(name EXPECT_CASES EXPECT_FILES)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "check_corpus_gate.cmake: ${name} is not defined")
        endif()
    endforeach()
    if(NOT disk_case_count EQUAL EXPECT_CASES OR NOT disk_file_count EQUAL EXPECT_FILES)
        problem("the corpus has ${disk_case_count} cases in ${disk_file_count} .nex files, "
            "expected ${EXPECT_CASES} cases in ${EXPECT_FILES} files")
    endif()

    if(DEFINED TEST_LIST)
        file(READ "${TEST_LIST}" list_json)
    elseif(DEFINED CTEST AND DEFINED BINARY_DIR)
        execute_process(COMMAND "${CTEST}" --test-dir "${BINARY_DIR}" --show-only=json-v1
            -R "^nex_corpus_"
            RESULT_VARIABLE list_status
            OUTPUT_VARIABLE list_json
            ERROR_VARIABLE list_errors)
        if(NOT list_status EQUAL 0)
            message(FATAL_ERROR "ctest cannot list the tests, exit ${list_status}:\n${list_errors}")
        endif()
    else()
        message(FATAL_ERROR "check_corpus_gate.cmake: TEST_LIST, or CTEST and BINARY_DIR, "
            "is not defined")
    endif()

    # The registered tests whose name starts with nex_corpus_: for each, its name, the case that
    # it runs ("-" for a check) and whether a property makes it not count.
    string(JSON registered_count LENGTH "${list_json}" tests)
    set(registered_names "")
    set(registered_cases "")
    set(index 0)
    while(index LESS registered_count)
        string(JSON test GET "${list_json}" tests ${index})
        math(EXPR index "${index} + 1")
        string(JSON name GET "${test}" name)
        if(NOT name MATCHES "^nex_corpus_")
            continue()
        endif()
        # "-" is no path, so it stands for the test of no case (a list cannot hold an empty item).
        set(run_case "-")
        string(JSON arguments ERROR_VARIABLE no_command LENGTH "${test}" command)
        if(no_command STREQUAL "NOTFOUND")
            set(argument_index 0)
            while(argument_index LESS arguments)
                string(JSON argument GET "${test}" command ${argument_index})
                math(EXPR argument_index "${argument_index} + 1")
                if(argument MATCHES "^-DCASE=(.*)$")
                    set(run_case "${CMAKE_MATCH_1}")
                endif()
            endwhile()
        endif()
        string(JSON property_count ERROR_VARIABLE no_properties LENGTH "${test}" properties)
        if(no_properties STREQUAL "NOTFOUND")
            set(property_index 0)
            while(property_index LESS property_count)
                string(JSON property_name GET "${test}" properties ${property_index} name)
                string(JSON property_value GET "${test}" properties ${property_index} value)
                math(EXPR property_index "${property_index} + 1")
                if(property_name STREQUAL "DISABLED" AND property_value)
                    problem("${name} is disabled, so its case does not run")
                elseif(property_name STREQUAL "WILL_FAIL" AND property_value)
                    problem("${name} is marked WILL_FAIL, so a failing case passes")
                endif()
            endwhile()
        endif()
        list(APPEND registered_names "${name}")
        list(APPEND registered_cases "${run_case}")
    endwhile()

    # Each name once.
    set(seen "")
    foreach(name IN LISTS registered_names)
        if(name IN_LIST seen)
            continue()
        endif()
        list(APPEND seen "${name}")
        set(times 0)
        foreach(other IN LISTS registered_names)
            if(other STREQUAL name)
                math(EXPR times "${times} + 1")
            endif()
        endforeach()
        if(times GREATER 1)
            problem("the test ${name} is registered ${times} times")
        endif()
    endforeach()

    # Each case has one test of its name, which runs it, and no other test runs it.
    foreach(case IN LISTS disk_cases)
        nex_corpus_test_name("${case}" test_name)
        list(FIND registered_names "${test_name}" position)
        if(position EQUAL -1)
            problem("${case}: no test is registered for it, expected ${test_name}")
        else()
            list(GET registered_cases ${position} test_case)
            if(NOT test_case STREQUAL "${corpus}/${case}")
                problem("${test_name} runs '${test_case}', not ${corpus}/${case}")
            endif()
        endif()
        set(runners "")
        set(position 0)
        foreach(test_case IN LISTS registered_cases)
            if(test_case STREQUAL "${corpus}/${case}")
                list(GET registered_names ${position} runner)
                list(APPEND runners "${runner}")
            endif()
            math(EXPR position "${position} + 1")
        endforeach()
        list(LENGTH runners runner_count)
        if(runner_count GREATER 1)
            list(JOIN runners ", " runner_list)
            problem("${case} is run by ${runner_count} tests: ${runner_list}")
        endif()
    endforeach()

    # No test of the prefix that is neither of a case on the disk nor a check.
    set(position 0)
    foreach(name IN LISTS registered_names)
        list(GET registered_cases ${position} test_case)
        math(EXPR position "${position} + 1")
        if(test_case STREQUAL "-")
            if(NOT name IN_LIST nex_corpus_checks)
                problem("${name} runs no case and is not one of the checks of the corpus")
            endif()
            continue()
        endif()
        set(case "")
        string(FIND "${test_case}" "${corpus}/" at)
        if(at EQUAL 0)
            string(LENGTH "${corpus}/" prefix_length)
            string(SUBSTRING "${test_case}" ${prefix_length} -1 case)
        endif()
        if(NOT at EQUAL 0 OR NOT case IN_LIST disk_cases)
            problem("${name} runs ${test_case}, which is not a case on the disk")
        endif()
    endforeach()
elseif(MODE STREQUAL "executed")
    foreach(name WORK_ROOT)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "check_corpus_gate.cmake: ${name} is not defined")
        endif()
    endforeach()
    set(unstamped 0)
    foreach(case IN LISTS disk_cases)
        nex_corpus_test_name("${case}" test_name)
        set(stamp "${WORK_ROOT}/${test_name}/ran.stamp")
        # What the stamp of a case must say, from the disk: a case with rev1/ is two runs, any other
        # case is one, and each .nex file is dumped.
        if(IS_DIRECTORY "${corpus}/${case}/rev1")
            set(want_runs 2)
        else()
            set(want_runs 1)
        endif()
        if(IS_DIRECTORY "${corpus}/${case}")
            file(GLOB_RECURSE case_files "${corpus}/${case}/*.nex")
            list(LENGTH case_files want_files)
        else()
            set(want_files 1)
        endif()
        set(want "case=${case} runs=${want_runs} files=${want_files}")
        if(NOT EXISTS "${stamp}")
            math(EXPR unstamped "${unstamped} + 1")
            if(unstamped LESS_EQUAL 5)
                problem("${case}: ${test_name} left no stamp, so it did not run to its end")
            endif()
            continue()
        endif()
        file(READ "${stamp}" found)
        string(STRIP "${found}" found)
        if(NOT found STREQUAL want)
            problem("${case}: the stamp says '${found}', expected '${want}'")
        endif()
    endforeach()
    if(unstamped GREATER 0)
        problem("${unstamped} of ${disk_case_count} cases left no stamp (the first are listed): a "
            "run that selects some of the corpus tests, or one that fails or skips some, is not a "
            "run of the corpus")
    endif()
else()
    message(FATAL_ERROR "check_corpus_gate.cmake: MODE is '${MODE}', not registered, setup or "
        "executed")
endif()

if(NOT problems STREQUAL "")
    message(FATAL_ERROR "the corpus tests are not sound (${MODE}):${problems}")
endif()
message(STATUS "${MODE}: ${disk_case_count} cases in ${disk_file_count} .nex files, all sound")
