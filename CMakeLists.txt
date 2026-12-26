cmake_minimum_required(VERSION 3.28)

project(Nex VERSION 0.0.0 LANGUAGES CXX)

# The only two configuration switches. See docs/architecture.md#checker-build.
option(NEX_BUILD_TESTS "Build and register the compiler tests" ON)
option(NEX_ENABLE_LLVM "Build the native backend (slice 10)" OFF)

if(NEX_ENABLE_LLVM)
    # The checker build never looks for LLVM. The native backend arrives in slice 10.
    message(FATAL_ERROR
        "NEX_ENABLE_LLVM=ON needs the native backend, which arrives in slice 10 "
        "(docs/architecture.md#native-build). Configure with -DNEX_ENABLE_LLVM=OFF.")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(NexOptions)
include(NexQuality)

add_subdirectory(compiler/support)
add_subdirectory(compiler/ir)
add_subdirectory(compiler/frontend)
add_subdirectory(compiler/names)
add_subdirectory(compiler/analysis)
add_subdirectory(compiler/lower)
add_subdirectory(tools/nex)
# Measurement programs: never built by default (bench/CMakeLists.txt).
add_subdirectory(bench)

if(NEX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
