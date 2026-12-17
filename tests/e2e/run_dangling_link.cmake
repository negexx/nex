# Checks a package that holds a dangling link. Windows only: the link is a directory junction, which
# needs no privilege, and its target is removed. src/a.nex imports a module "gone", so that a link
# that is skipped shows as that import's error.
#   NEX          the built nex binary
#   WORK_DIR     a directory that this script removes and builds the package in
#   LINK         the path of the link inside the package
#   EXPECT_CODE  the code of the one diagnostic, which must be at the link
cmake_minimum_required(VERSION 3.28)

foreach(name NEX WORK_DIR LINK EXPECT_CODE)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "run_dangling_link.cmake: ${name} is not defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${WORK_DIR}/pkg/src/a.nex" "import gone\n")
file(MAKE_DIRECTORY "${WORK_DIR}/target")
file(TO_NATIVE_PATH "${WORK_DIR}/pkg/${LINK}" link)
file(TO_NATIVE_PATH "${WORK_DIR}/target" target)
execute_process(COMMAND cmd /c mklink /J "${link}" "${target}"
    RESULT_VARIABLE made
    OUTPUT_QUIET)
if(NOT made EQUAL 0)
    message(FATAL_ERROR "run_dangling_link.cmake: cannot make the junction ${link}")
endif()
file(REMOVE_RECURSE "${WORK_DIR}/target")

execute_process(COMMAND "${NEX}" check --json "${WORK_DIR}/pkg"
    RESULT_VARIABLE status
    OUTPUT_VARIABLE document)
if(NOT status STREQUAL "1")
    message(FATAL_ERROR "nex check: exit status ${status}, expected 1:\n${document}")
endif()
string(JSON count LENGTH "${document}" diagnostics)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "nex check: ${count} diagnostics, expected 1:\n${document}")
endif()
string(JSON code GET "${document}" diagnostics 0 code)
string(JSON path GET "${document}" diagnostics 0 location path)
if(NOT code STREQUAL EXPECT_CODE OR NOT path STREQUAL "${WORK_DIR}/pkg/${LINK}")
    message(FATAL_ERROR "nex check: expected ${EXPECT_CODE} at ${LINK}:\n${document}")
endif()
