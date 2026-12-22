# Checks one case of the conformance corpus (slice 3, step 13; slice 4, task 9), or counts the
# corpus.
#
# Case mode. CASE is a case of tests/conformance/pass or fail: a .nex file, or a directory of them.
#   NEX          the nex driver, run as nex check --json <path>
#   DUMP         nex_syntax_dump, run as nex_syntax_dump <file>
#   VALIDATOR    nex_json_validate, which checks the JSON document against SCHEMA
#   WORK_DIR     a directory for the captured streams (created here)
#   PENDING      optional: ok, for a fail/ case that expects an ownership code (NX02xx) which nex
#                check does not yet give for this case (corpus_pending.cmake). Every run of it
#                must be clean
# The header file is the first .nex file of the case in byte order of its path below CASE. The
# run of "//! " lines at its start holds "//! expect: <value>", and the value is one of:
#   ok                 a pass/ case: the case is clean
#   NXnnnn line N      a single-file case
#   NXnnnn <path>:N    a directory case, <path> is the file that gives the diagnostic
#   NX0306 <path>      a directory case: the diagnostic is at <path> with a null range
# A case is checked as packages. A single-file case is one run, nex check --json <CASE>. A
# directory case is one run of its directory, or, when it has rev1/, one run of <CASE>/rev1 and one
# of <CASE>/rev2.
# The reported codes are those that a case can require of nex check: the syntax codes NX0101 to
# NX0103, the ownership codes NX0201 to NX0211 (nex check gives some of them today, and a case of
# another one is pending), the name codes NX0301 to NX0306 and the type, result, generic and constant
# codes NX04xx, NX05xx, NX06xx and NX07xx (NX0104, NX0408 and NX0605 are limits of this compiler, not
# rules of the language, so no corpus program expects them). A case that expects one gives, in the
# run that holds the named file, exactly one diagnostic with that code, of severity error, on line N
# (with a null range for NX0306), at the path <run argument>/<path inside the run> (<CASE> itself for
# a single file), and nex check exits 1.
# Every other run, and every run of a pending case or of one that expects ok, is clean: an empty
# document and exit 0. Each run is made twice and must give the same exit status and
# byte-identical standard output and standard error, and its JSON document validates. For every
# file of the case nex_syntax_dump also runs twice with the same requirement, exits 0 and prints a
# tree (its output starts with the header line "tree file="): a tool that prints nothing has not
# dumped the file. A run that gets to its end writes WORK_DIR/ran.stamp, "case=<id> runs=<runs>
# files=<dumps>", which nex_corpus_executed (check_corpus_gate.cmake) reads; a run that stops
# leaves none.
#
# Count mode. CORPUS is tests/conformance, EXPECT_CASES and EXPECT_FILES are the counts. A case is
# an entry of pass/ or fail/ that holds a .nex file, so the counts are the number of such entries
# and the number of .nex files.
#
# Run as: cmake -DNEX=... -DVALIDATOR=... -DDUMP=... -DSCHEMA=... -DCASE=... -DWORK_DIR=...
#                -P run_corpus_case.cmake
#     or: cmake -DCORPUS=... -DEXPECT_CASES=137 -DEXPECT_FILES=152 -P run_corpus_case.cmake
# Any mismatch stops with FATAL_ERROR. CMakeLists.txt registers one test per case.
cmake_minimum_required(VERSION 3.28)

include("${CMAKE_CURRENT_LIST_DIR}/corpus_cases.cmake")

if(DEFINED CORPUS)
    foreach(name EXPECT_CASES EXPECT_FILES)
        if(NOT DEFINED ${name})
            message(FATAL_ERROR "run_corpus_case.cmake: ${name} is not defined")
        endif()
    endforeach()
    file(GLOB_RECURSE corpus_files "${CORPUS}/pass/*.nex" "${CORPUS}/fail/*.nex")
    nex_corpus_cases_of("${CORPUS}" "${corpus_files}" corpus_cases)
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
file(REMOVE "${WORK_DIR}/ran.stamp")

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
elseif(expected MATCHES "^(NX0306) ([^ :]+)$")
    set(expect_code "${CMAKE_MATCH_1}")
    set(expect_path "${CMAKE_MATCH_2}")
    if(NOT IS_DIRECTORY "${CASE}")
        message(FATAL_ERROR "${CASE}: only a directory case expects ${expect_code}")
    endif()
    set(named_file "${CASE}/${expect_path}")
else()
    message(FATAL_ERROR "${header_file}: expect value '${expected}' is not ok, NXnnnn line N, "
        "NXnnnn <path>:N or NX0306 <path>")
endif()
if(expect_code STREQUAL "NX0306" AND NOT expect_number STREQUAL "")
    message(FATAL_ERROR "${CASE}: NX0306 has no line, it is expected as NX0306 <path>")
endif()
if(case_kind STREQUAL "pass" AND NOT expect_ok)
    message(FATAL_ERROR "${CASE}: a pass/ case must expect ok")
elseif(NOT case_kind STREQUAL "pass" AND expect_ok)
    message(FATAL_ERROR "${CASE}: a fail/ case must expect a code")
endif()

# The runs: the arguments that nex check gets.
if(IS_DIRECTORY "${CASE}/rev1")
    set(runs "${CASE}/rev1" "${CASE}/rev2")
else()
    set(runs "${CASE}")
endif()

# A case that expects a reported code gives one diagnostic, in the run that holds the named file and
# at the path of that file in that run. named_run stays empty for every other case, and for a pending
# one.
set(named_run "")
set(named_path "")
if(DEFINED PENDING)
    if(NOT PENDING STREQUAL "ok")
        message(FATAL_ERROR "${CASE}: PENDING is '${PENDING}', not ok")
    endif()
    if(NOT case_kind STREQUAL "fail" OR NOT expect_code MATCHES "^NX02[0-9][0-9]$")
        message(FATAL_ERROR "${CASE}: only a fail/ case that expects NX02xx can be pending")
    endif()
elseif(expect_code MATCHES "^NX(010[1-3]|020[1-9]|021[01]|030[1-6]|0[4-7][0-9][0-9])$")
    if(NOT named_file IN_LIST case_files)
        message(FATAL_ERROR "${CASE}: the file '${expect_path}' that its header names is not "
            "one of its files")
    endif()
    if(NOT IS_DIRECTORY "${CASE}")
        set(named_run "${CASE}")
        set(named_path "${CASE}")
    elseif(NOT IS_DIRECTORY "${CASE}/rev1")
        set(named_run "${CASE}")
        set(named_path "${named_file}")
    elseif(expect_path MATCHES "^(rev[12])/(.+)$")
        set(named_run "${CASE}/${CMAKE_MATCH_1}")
        set(named_path "${named_run}/${CMAKE_MATCH_2}")
    else()
        message(FATAL_ERROR "${CASE}: the file '${expect_path}' is not under rev1/ or rev2/")
    endif()
endif()

set(index 0)
foreach(run IN LISTS runs)
    math(EXPR index "${index} + 1")
    set(stem "${WORK_DIR}/run${index}")
    set(must_report FALSE)
    if(run STREQUAL named_run)
        set(must_report TRUE)
    endif()

    run_twice(check_status "${run} (nex check --json)" "${stem}.check"
        "${NEX}" check --json "${run}")
    set(expect_status 0)
    if(must_report)
        set(expect_status 1)
    endif()
    file(READ "${stem}.check.1.stdout" document)
    file(READ "${stem}.check.1.stderr" check_errors)
    if(NOT check_status EQUAL expect_status)
        message(FATAL_ERROR "${run}: nex check --json exits ${check_status}, "
            "expected ${expect_status}\n${document}${check_errors}")
    endif()

    execute_process(COMMAND "${VALIDATOR}" "${SCHEMA}" "${stem}.check.1.stdout"
        RESULT_VARIABLE validation_status
        OUTPUT_VARIABLE validation_output
        ERROR_VARIABLE validation_errors)
    if(NOT validation_status EQUAL 0)
        message(FATAL_ERROR "${run}: the JSON document is not valid:\n"
            "${validation_output}${validation_errors}")
    endif()

    # With --json the diagnostics are in the document, and standard error is for usage errors and
    # internal failures alone.
    if(NOT check_errors STREQUAL "")
        message(FATAL_ERROR "${run}: nex check --json writes to standard error:\n${check_errors}")
    endif()

    string(JSON diagnostic_count LENGTH "${document}" diagnostics)
    if(must_report)
        if(NOT diagnostic_count EQUAL 1)
            message(FATAL_ERROR "${run}: ${diagnostic_count} diagnostics, expected 1\n${document}")
        endif()
        string(JSON found_code GET "${document}" diagnostics 0 code)
        if(NOT found_code STREQUAL expect_code)
            message(FATAL_ERROR "${run}: the code is ${found_code}, expected ${expect_code}\n"
                "${document}")
        endif()
        string(JSON found_severity GET "${document}" diagnostics 0 severity)
        if(NOT found_severity STREQUAL "error")
            message(FATAL_ERROR "${run}: the severity is ${found_severity}, expected error\n"
                "${document}")
        endif()
        string(JSON found_path GET "${document}" diagnostics 0 location path)
        if(NOT found_path STREQUAL named_path)
            message(FATAL_ERROR "${run}: the diagnostic is in ${found_path}, "
                "expected ${named_path}")
        endif()
        if(expect_number STREQUAL "")
            string(JSON range_type TYPE "${document}" diagnostics 0 location range)
            if(NOT range_type STREQUAL "NULL")
                message(FATAL_ERROR "${run}: the diagnostic has a range, expected none\n"
                    "${document}")
            endif()
        else()
            string(JSON found_line GET "${document}" diagnostics 0 location range start line)
            if(NOT found_line EQUAL expect_number)
                message(FATAL_ERROR "${run}: the diagnostic is on line ${found_line}, "
                    "expected ${expect_number}")
            endif()
        endif()
    elseif(NOT diagnostic_count EQUAL 0)
        message(FATAL_ERROR "${run}: ${diagnostic_count} diagnostics, expected none\n${document}")
    endif()
endforeach()
set(check_runs ${index})

set(index 0)
foreach(case_file IN LISTS case_files)
    math(EXPR index "${index} + 1")
    run_twice(dump_status "${case_file} (nex_syntax_dump)" "${WORK_DIR}/file${index}.dump"
        "${DUMP}" "${case_file}")
    if(NOT dump_status EQUAL 0)
        message(FATAL_ERROR "${case_file}: nex_syntax_dump exits ${dump_status}, expected 0")
    endif()
    # A tool that prints nothing proves nothing about the file. Every dump starts with the header
    # line of its tree, so one that does not has not dumped a tree.
    file(READ "${WORK_DIR}/file${index}.dump.1.stdout" dump_text LIMIT 5000)
    if(NOT dump_text MATCHES "^tree file=")
        message(FATAL_ERROR "${case_file}: nex_syntax_dump does not print a tree, standard output "
            "is '${dump_text}'")
    endif()
endforeach()

# What this run did, for nex_corpus_executed: the test that finds out whether every case ran. The
# counts are those of the runs and dumps made above. A failed run stops before it and leaves no
# stamp.
get_filename_component(case_name "${CASE}" NAME)
file(WRITE "${WORK_DIR}/ran.stamp" "case=${case_kind}/${case_name} runs=${check_runs} "
    "files=${index}\n")

message(STATUS "${CASE}: ${file_count} file(s), expect ${expected}")
