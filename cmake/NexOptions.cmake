# One INTERFACE target that every Nex target links, tests included, so no target can leave out
# the language level or the warning set. The flags are the sets in docs/contracts/cpp-style.md.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # CMake maps cxx_std_23 to /std:c++latest on MSVC, which selects the C++26 draft. The
    # contract allows only C++23, so use the C++23 preview switch. clang-cl takes it as well.
    set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "-std:c++23preview")
    set(CMAKE_CXX23_EXTENSION_COMPILE_OPTION "-std:c++23preview")
endif()

add_library(nex_options INTERFACE)
target_compile_features(nex_options INTERFACE cxx_std_23)

if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(nex_options INTERFACE /EHsc /W4 /WX /permissive- /Zc:__cplusplus /utf-8)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(nex_options INTERFACE
            /w14062 /w14242 /w14263 /w14265 /w14287 /w14296 /w14311 /w14365 /w14555 /w14619
            /w14668)
    else()
        # clang-cl ignores the /w14xxx options and takes the Clang family instead.
        target_compile_options(nex_options INTERFACE
            -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast
            -Woverloaded-virtual -Wnon-virtual-dtor -Wnull-dereference -Wdouble-promotion
            -Wformat=2 -Wimplicit-fallthrough -Wcast-qual -Wextra-semi)
    endif()
    if(NEX_BUILD_TESTS)
        target_compile_definitions(nex_options INTERFACE _MSVC_STL_HARDENING=1)
    endif()
else()
    target_compile_options(nex_options INTERFACE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast
        -Woverloaded-virtual -Wnon-virtual-dtor -Wdouble-promotion -Wformat=2
        -Wimplicit-fallthrough -Wcast-qual -Wextra-semi -Werror)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(nex_options INTERFACE
            -Wcast-align=strict -Wuseless-cast -Wduplicated-cond -Wduplicated-branches
            -Wlogical-op)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(nex_options INTERFACE -Wnull-dereference)
    endif()
    if(MINGW)
        # MinGW g++ 15.2 keeps the terminal helpers of std::print in libstdc++exp
        # (docs/contracts/cpp-style.md, Language level).
        target_link_libraries(nex_options INTERFACE stdc++exp)
        # Link libstdc++ statically so that a different libstdc++-6.dll earlier on PATH
        # (Git for Windows ships one) cannot be loaded by a test or the driver.
        target_link_options(nex_options INTERFACE -static-libstdc++ -static-libgcc)
    endif()
    if(NEX_BUILD_TESTS)
        target_compile_definitions(nex_options INTERFACE _GLIBCXX_ASSERTIONS)
    endif()
endif()
