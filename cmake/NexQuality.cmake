# format-check and tidy: the C++ gate of docs/contracts/cpp-style.md, as build targets.
# Both tools are pinned to the LLVM release of the verified toolchain because their output
# changes between releases. They are found on PATH.

set(NEX_CLANG_TOOLS_VERSION 23.1.7)

# Every C++ file the project owns, except fixtures (they are test data, not C++).
file(GLOB_RECURSE NEX_CXX_SOURCES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/compiler/*.cpp"
    "${PROJECT_SOURCE_DIR}/runtime/*.cpp"
    "${PROJECT_SOURCE_DIR}/tools/*.cpp"
    "${PROJECT_SOURCE_DIR}/tests/*.cpp")
# Only the measurement programs that the build knows. The folders under bench/ hold one-off
# design benchmarks, which no target compiles.
file(GLOB NEX_BENCH_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/bench/*.cpp")
list(APPEND NEX_CXX_SOURCES ${NEX_BENCH_SOURCES})
file(GLOB_RECURSE NEX_CXX_HEADERS CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/compiler/*.hpp"
    "${PROJECT_SOURCE_DIR}/runtime/*.hpp"
    "${PROJECT_SOURCE_DIR}/tools/*.hpp"
    "${PROJECT_SOURCE_DIR}/tests/*.hpp")
list(FILTER NEX_CXX_SOURCES EXCLUDE REGEX "/fixtures/")
list(FILTER NEX_CXX_HEADERS EXCLUDE REGEX "/fixtures/")

# Defines a target that fails with a reason, so that a missing or wrong tool is never a pass.
function(nex_unavailable_target name reason)
    add_custom_target(${name}
        COMMAND ${CMAKE_COMMAND} -E echo "${name}: ${reason}"
        COMMAND ${CMAKE_COMMAND} -E false
        VERBATIM)
endfunction()

# Sets <result> to the tool's path, or to NOTFOUND with <result>_REASON explaining why.
function(nex_find_clang_tool result tool)
    # Look again on every configure, so that fixing PATH takes effect without --fresh.
    unset(NEX_${tool}_PROGRAM CACHE)
    find_program(NEX_${tool}_PROGRAM NAMES ${tool})
    if(NOT NEX_${tool}_PROGRAM)
        set(${result} NOTFOUND PARENT_SCOPE)
        set(${result}_REASON "${tool} ${NEX_CLANG_TOOLS_VERSION} not found on PATH" PARENT_SCOPE)
        return()
    endif()
    execute_process(COMMAND "${NEX_${tool}_PROGRAM}" --version
        RESULT_VARIABLE version_status
        OUTPUT_VARIABLE version_text OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT version_status EQUAL 0)
        set(${result} NOTFOUND PARENT_SCOPE)
        set(${result}_REASON "${NEX_${tool}_PROGRAM} cannot run (${version_status})" PARENT_SCOPE)
        return()
    endif()
    string(REPLACE "." "\\." version_pattern "${NEX_CLANG_TOOLS_VERSION}")
    if(NOT version_text MATCHES "version ${version_pattern}([^0-9.]|$)")
        set(${result} NOTFOUND PARENT_SCOPE)
        set(${result}_REASON
            "${NEX_${tool}_PROGRAM} is not version ${NEX_CLANG_TOOLS_VERSION}; put that release first on PATH"
            PARENT_SCOPE)
        return()
    endif()
    set(${result} "${NEX_${tool}_PROGRAM}" PARENT_SCOPE)
endfunction()

nex_find_clang_tool(NEX_CLANG_FORMAT clang-format)
if(NEX_CLANG_FORMAT)
    # The paths go through a file, one per line: together they pass the 32,767 characters that
    # Windows allows in a command line. The tidy targets below name one source each.
    set(nex_format_list "${CMAKE_BINARY_DIR}/format-check-files.txt")
    list(JOIN NEX_CXX_SOURCES "\n" nex_format_sources)
    list(JOIN NEX_CXX_HEADERS "\n" nex_format_headers)
    file(WRITE "${nex_format_list}" "${nex_format_sources}\n${nex_format_headers}\n")
    add_custom_target(format-check
        COMMAND "${NEX_CLANG_FORMAT}" --dry-run --Werror "--files=${nex_format_list}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "clang-format --dry-run --Werror on every project source"
        USES_TERMINAL VERBATIM)
else()
    nex_unavailable_target(format-check "${NEX_CLANG_FORMAT_REASON}")
endif()

# clang-tidy reads compile_commands.json, so it needs the compile lines of a Windows-style
# compiler (cl or clang-cl) in a shell where the MSVC environment is set. Use a clang-cl or
# msvc preset. The other presets get a tidy target that says so and fails.
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    nex_find_clang_tool(NEX_CLANG_TIDY clang-tidy)
    # clang-tidy compiles each file it checks, so it cannot check a file of another platform: it is
    # not in the compile database and the host headers lack its names (SIGPIPE on Windows). Such a
    # file keeps format-check, and tidy checks it on its own platform.
    set(NEX_TIDY_SOURCES ${NEX_CXX_SOURCES})
    if(WIN32)
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "_posix\\.cpp$")
    else()
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "_windows\\.cpp$")
    endif()
    # The project path is escaped because a checkout path can contain regex characters such as `.`
    # and `+`.
    string(REGEX REPLACE "([][+.*()^$?{}|\\\\])" "\\\\\\1" project_root_pattern
        "${PROJECT_SOURCE_DIR}")
    # With tests off the test sources are not compiled, so their headers (gtest, json-schema) are
    # missing and tidy cannot parse them. format-check still covers them.
    if(NOT NEX_BUILD_TESTS)
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "^${project_root_pattern}/tests/")
    endif()
    # In the same way, each configuration checks only the backend files that it compiles: the
    # native backend with its linker step, or the driver's *_none.cpp stand-in.
    if(NEX_ENABLE_LLVM)
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "_none\\.cpp$")
    else()
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX
            "^${project_root_pattern}/(compiler/llvm|runtime|tests/native)/")
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "_llvm\\.cpp$")
        list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX
            "^${project_root_pattern}/tools/nex/(process_windows|link)\\.cpp$")
    endif()
    if(NEX_CLANG_TIDY)
        # One target per file, so that the build tool runs the files side by side: clang-tidy
        # checks each file on its own, so the findings are those of one run over all of them.
        # The build tool stops at the first failure unless it is told to go on, so use
        # "cmake --build <preset> --target tidy -- -k 0" to see the findings of every file.
        set(NEX_TIDY_TARGETS "")
        foreach(source IN LISTS NEX_TIDY_SOURCES)
            file(RELATIVE_PATH relative "${PROJECT_SOURCE_DIR}" "${source}")
            string(MAKE_C_IDENTIFIER "tidy_${relative}" file_target)
            add_custom_target(${file_target}
                COMMAND "${NEX_CLANG_TIDY}" -p "${CMAKE_BINARY_DIR}" --quiet "${source}"
                WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                COMMENT "clang-tidy ${relative}"
                VERBATIM)
            list(APPEND NEX_TIDY_TARGETS ${file_target})
        endforeach()
        add_custom_target(tidy COMMENT "clang-tidy on every project source of this platform")
        add_dependencies(tidy ${NEX_TIDY_TARGETS})
    else()
        nex_unavailable_target(tidy "${NEX_CLANG_TIDY_REASON}")
    endif()
else()
    nex_unavailable_target(tidy
        "needs the compile commands of cl or clang-cl; use a clang-cl or msvc preset")
endif()
