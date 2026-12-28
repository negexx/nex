# Configured by the test nex_native_wrong_llvm, never built: LLVM_DIR names this folder, which holds
# a package of another version. NexLlvm.cmake must stop here.
cmake_minimum_required(VERSION 3.28)
project(NexWrongLlvm LANGUAGES NONE)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/NexLlvm.cmake")
