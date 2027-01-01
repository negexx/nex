# One executable per unit, named <unit>_test, discovered by CTest through GoogleTest.
function(nex_add_unit_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_support nex_options GTest::gtest_main)
    gtest_discover_tests(${name} PROPERTIES LABELS "${nex_frontend_test_labels}")
endfunction()

nex_add_unit_test(std_features_test std_features_test.cpp)
nex_add_unit_test(utf8_test utf8_test.cpp)
nex_add_unit_test(source_map_test source_map_test.cpp)
nex_add_unit_test(diagnostic_test diagnostic_test.cpp)
nex_add_unit_test(text_render_test text_render_test.cpp)
nex_add_unit_test(json_render_test json_render_test.cpp)
target_link_libraries(json_render_test PRIVATE nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)

nex_add_unit_test(check_command_test check_command_test.cpp)
target_link_libraries(check_command_test PRIVATE nex_cli nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)
# nex check on a package directory (slice 4, task 8). It shares temp_directory.hpp with
# check_command_test.
nex_add_unit_test(package_command_test package_command_test.cpp)
target_link_libraries(package_command_test PRIVATE nex_cli nlohmann_json::nlohmann_json)
# nex build (slice 10). What it says depends on whether the native backend is built in, so CMake
# writes that into a header for the test.
if(NEX_ENABLE_LLVM)
    set(nex_built_with_llvm true)
    set(nex_build_refusal "nex: missing file")
else()
    set(nex_built_with_llvm false)
    set(nex_build_refusal "nex: build needs the native backend")
endif()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/native_build_config.hpp" @ONLY CONTENT
"#pragma once

namespace nex_test {
inline constexpr bool kBuiltWithLlvm = @nex_built_with_llvm@;
}  // namespace nex_test
")
nex_add_unit_test(build_command_test build_command_test.cpp)
target_include_directories(build_command_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(build_command_test PRIVATE nex_cli)
# The driver hands the build command to run_build, which only the nex binary itself shows.
add_test(NAME BuildCommand.TheNexBinaryRunsBuild COMMAND ${CMAKE_COMMAND}
    "-DNEX=$<TARGET_FILE:nex>" -DVALIDATOR= -DSCHEMA= -DNEX_ARGS=build -DEXPECT_STATUS=2
    -DEXPECT_STDOUT=empty "-DEXPECT_STDERR=${nex_build_refusal}"
    "-DOUT_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/nex_build_refusal"
    -P "${PROJECT_SOURCE_DIR}/tests/e2e/run_nex_check.cmake")
# Reading the files of a package one by one or ahead by other threads (ADR 0016).
nex_add_unit_test(package_load_parallel_test package_load_parallel_test.cpp)
target_link_libraries(package_load_parallel_test PRIVATE nex_cli)

# The IR (slice 9) on hand-built modules (ir_fixture.hpp).
nex_add_unit_test(ir_print_test ir_print_test.cpp)
target_link_libraries(ir_print_test PRIVATE nex_ir)
nex_add_unit_test(ir_verify_test ir_verify_test.cpp)
target_link_libraries(ir_verify_test PRIVATE nex_ir)
# The C header of the exports of a module.
nex_add_unit_test(c_header_test c_header_test.cpp)
target_link_libraries(c_header_test PRIVATE nex_ir)
nex_add_unit_test(ir_layout_test ir_layout_test.cpp)
target_link_libraries(ir_layout_test PRIVATE nex_ir)
# The test interpreter (tests/ir/). A run that did not stop would run past the timeout.
nex_add_unit_test(vec_growth_test vec_growth_test.cpp)
target_include_directories(vec_growth_test PRIVATE "${PROJECT_SOURCE_DIR}")
add_executable(ir_eval_test ir_eval_test.cpp)
target_link_libraries(ir_eval_test PRIVATE nex_ir_eval nex_options GTest::gtest_main)
gtest_discover_tests(ir_eval_test PROPERTIES TIMEOUT 60)
# The lowering of checked bodies (slice 9), run in the interpreter (lower_fixture.hpp).
add_executable(lower_scalars_test lower_scalars_test.cpp)
target_link_libraries(lower_scalars_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_scalars_test PROPERTIES TIMEOUT 60)
add_executable(lower_aggregates_test lower_aggregates_test.cpp)
target_link_libraries(lower_aggregates_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_aggregates_test PROPERTIES TIMEOUT 60)
add_executable(lower_cleanup_test lower_cleanup_test.cpp)
target_link_libraries(lower_cleanup_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_cleanup_test PROPERTIES TIMEOUT 60)
add_executable(lower_builtins_test lower_builtins_test.cpp)
target_link_libraries(lower_builtins_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_builtins_test PROPERTIES TIMEOUT 60)
# What a lowering for nex build does more: it finds main and leaves the test blocks out.
add_executable(lower_entry_test lower_entry_test.cpp)
target_link_libraries(lower_entry_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_entry_test PROPERTIES TIMEOUT 60)
# The @export(C) functions of a build: what is recorded for C, and each rejection.
add_executable(lower_exports_test lower_exports_test.cpp)
target_link_libraries(lower_exports_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(lower_exports_test PROPERTIES TIMEOUT 60)
# The methods of an enum body, from names to the lowering (ADR 0039).
add_executable(enum_methods_test enum_methods_test.cpp)
target_link_libraries(enum_methods_test PRIVATE nex_lower nex_ir_eval nex_options
    GTest::gtest_main)
gtest_discover_tests(enum_methods_test PROPERTIES TIMEOUT 60)
# The corpus in the IR. It links nex_cli for the package loader.
add_executable(lower_corpus_test lower_corpus_test.cpp)
target_link_libraries(lower_corpus_test PRIVATE nex_lower nex_ir_eval nex_cli
    nex_syntax_test_support nex_options GTest::gtest_main)
gtest_discover_tests(lower_corpus_test PROPERTIES TIMEOUT 60)

# Front end tests link nex_frontend. They find docs/ and tests/conformance/ through repo_root() in
# repo_root.hpp, not through the working directory: a WORKING_DIRECTORY on gtest_discover_tests
# makes CMake write its discovery JSON into that directory, the source tree.
# nex_frontend_test_labels, when set around a call, labels every test of that executable. The
# slow ones (100,000-level and 100,000-term inputs, the oracle) carry `slow`: ctest -LE slow skips
# them, and a plain ctest runs them.
function(nex_add_frontend_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_frontend nex_options GTest::gtest_main)
    gtest_discover_tests(${name} PROPERTIES LABELS "${nex_frontend_test_labels}")
endfunction()

# Names tests link nex_names, which brings in the front end. Labels as for the front end tests.
function(nex_add_names_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_names nex_options GTest::gtest_main)
    gtest_discover_tests(${name} PROPERTIES LABELS "${nex_frontend_test_labels}")
endfunction()

# Checker tests link nex_analysis, which brings in name resolution. Labels as for the front end
# tests.
function(nex_add_analysis_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE nex_analysis nex_options GTest::gtest_main)
    gtest_discover_tests(${name} PROPERTIES LABELS "${nex_frontend_test_labels}")
endfunction()

# The declarations and the exact integers of the checker (slice 5, task 3).
nex_add_analysis_test(analysis_declarations_test analysis_declarations_test.cpp)
nex_add_analysis_test(analysis_integer_test analysis_integer_test.cpp)
# The numbers, flags and spelling of types (slice 5 refactor, step 1).
nex_add_analysis_test(analysis_types_test analysis_types_test.cpp)
# The allocations of analyze (slice 5 refactor, step 1). It replaces the global allocation
# functions, so it is its own executable, as alloc_count_test is.
nex_add_analysis_test(analysis_alloc_test analysis_alloc_test.cpp alloc_counter.cpp)
# Views in declarations and written types (slice 8, part 2).
nex_add_analysis_test(analysis_view_headers_test analysis_view_headers_test.cpp)
# Operators, conversions, conditions and for ranges (slice 5, task 5).
nex_add_analysis_test(analysis_operators_test analysis_operators_test.cpp)
# Structs, enums, members and the deferred lookups (slice 5, task 6).
nex_add_analysis_test(analysis_aggregates_test analysis_aggregates_test.cpp)
# The expression engine (slice 5, task 4). A sum and a chain of constants have 100,000 terms: those
# two tests are slow and the rest run in the quick preset. A test is slow by its name in the filter.
set(nex_slow_expressions
    "AnalysisExpressions.ALongChainOfConstantsIsTyped:AnalysisExpressions.ADeepSumIsChecked")
add_executable(analysis_expressions_test analysis_expressions_test.cpp)
target_link_libraries(analysis_expressions_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(analysis_expressions_test TEST_FILTER "${nex_slow_expressions}"
    PROPERTIES LABELS slow)
gtest_discover_tests(analysis_expressions_test TEST_FILTER "-${nex_slow_expressions}")
# The hash map of the memos of the checker.
nex_add_analysis_test(flat_map_test flat_map_test.cpp)
# The arrays that hold type arguments, and the lists of a TypeTable that are made of them.
nex_add_analysis_test(persistent_arrays_test persistent_arrays_test.cpp)
# The sparse tables of the checker.
nex_add_analysis_test(sparse_runs_test sparse_runs_test.cpp)
# The bindings of a module by their sites (slice 5 refactor, step 7).
nex_add_analysis_test(binding_table_test binding_table_test.cpp)
# The IDs that records keep without the room of a std::optional.
nex_add_analysis_test(compact_optional_test compact_optional_test.cpp)
# Many short lists that share one array.
nex_add_analysis_test(rows_test rows_test.cpp)
# Generic calls: what their arguments fix, and what nothing fixes (slice 5, task 7).
nex_add_analysis_test(analysis_generics_test analysis_generics_test.cpp)
# The recorded type arguments of generic uses (slice 6, task 2).
nex_add_analysis_test(analysis_generic_types_test analysis_generic_types_test.cpp)
# Declared conformances (slice 6, task 10).
nex_add_analysis_test(analysis_conformance_test analysis_conformance_test.cpp)
# Public signatures, impl edges and the checked interface (ADR 0041).
nex_add_analysis_test(analysis_boundary_test analysis_boundary_test.cpp)
# Constraint names, the signatures of interfaces and NX0604 (slice 6, task 9).
nex_add_analysis_test(analysis_constraints_test analysis_constraints_test.cpp)
# What a generic body may do with a type parameter (slice 6, task 12).
nex_add_analysis_test(analysis_generic_bodies_test analysis_generic_bodies_test.cpp)
# A Result as a type argument, through the conditions of the parameters (slice 6, task 13).
nex_add_analysis_test(analysis_generic_results_test analysis_generic_results_test.cpp)
# The numbers of types and lists and the order of instances (slice 6 refactor, step 2).
nex_add_analysis_test(analysis_generics_order_test analysis_generics_order_test.cpp)
# The instances that a package reaches and their listing (slice 6, task 14).
nex_add_analysis_test(analysis_instances_test analysis_instances_test.cpp)
# The drop block: its names, its typed body, and what the later stages make of it (ADR 0057).
nex_add_analysis_test(analysis_drop_block_test analysis_drop_block_test.cpp)
target_link_libraries(analysis_drop_block_test PRIVATE nex_lower nex_ir_eval)
# Arrays, views and indexing (slice 5, task 8).
nex_add_analysis_test(analysis_arrays_test analysis_arrays_test.cpp)
# match, its patterns and exhaustiveness (slice 5, task 9).
nex_add_analysis_test(analysis_match_test analysis_match_test.cpp)
# The control-flow graph: its data model, guard facts, consumption and reachability.
nex_add_analysis_test(flow_graph_test flow_graph_test.cpp)
# The text of a control-flow graph, byte for byte.
nex_add_analysis_test(flow_print_test flow_print_test.cpp)
# The verifier and its dominator tree. A walk that recursed over its long chains would leave the
# stack, and a quadratic one would run past the timeout.
add_executable(flow_verify_test flow_verify_test.cpp)
target_link_libraries(flow_verify_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(flow_verify_test PROPERTIES TIMEOUT 60)
# Access modes and the graph builder. Patching each exit with every hoisted item again would run
# past the timeout.
add_executable(flow_builder_test flow_builder_test.cpp)
target_link_libraries(flow_builder_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(flow_builder_test PROPERTIES TIMEOUT 60)
# The lowering of straight-line bodies: golden graphs from source texts, each verified.
nex_add_analysis_test(flow_lower_test flow_lower_test.cpp)
# The lowering of conditions, if, for and code that cannot run: golden graphs and path traces.
nex_add_analysis_test(flow_control_test flow_control_test.cpp)
# The lowering of struct, array and case literals, field defaults and views of static data.
nex_add_analysis_test(flow_aggregate_test flow_aggregate_test.cpp)
# The lowering of indexing, ranges and assignment.
nex_add_analysis_test(flow_index_test flow_index_test.cpp)
# The lowering of match, ?, catch, throw and test blocks.
nex_add_analysis_test(flow_handling_test flow_handling_test.cpp)
# What a graph says and its text leaves out, and bodies one after another (slice 7 refactor, step 1).
nex_add_analysis_test(flow_fields_test flow_fields_test.cpp)
# The allocations of lowering and of verification (slice 7 refactor, step 1), in its own executable,
# as analysis_alloc_test is.
nex_add_analysis_test(flow_alloc_test flow_alloc_test.cpp alloc_counter.cpp)
# The graphs of every accepted program, of the corpus and of accepted_programs.hpp. It links nex_cli
# for the package loader.
nex_add_analysis_test(flow_closure_test flow_closure_test.cpp)
target_link_libraries(flow_closure_test PRIVATE nex_cli nex_syntax_test_support)
# Moves and use after move (slice 8, step 5): from source texts, and from graphs written by hand.
nex_add_analysis_test(ownership_moves_test ownership_moves_test.cpp)
# What may not be moved: a part of a value, and what is only lent (slice 8, step 6).
nex_add_analysis_test(ownership_places_test ownership_places_test.cpp)
# What may be assigned, edited or viewed by a ViewMut (slice 8, part 2, step 3).
nex_add_analysis_test(ownership_mutability_test ownership_mutability_test.cpp)
# What is edited or moved while the same statement lends it (slice 8, part 2, step 7).
nex_add_analysis_test(ownership_loans_test ownership_loans_test.cpp)
# The counter of conservative rejections, over the corpus too (slice 8, part 2, step 10).
nex_add_analysis_test(ownership_corpus_test ownership_corpus_test.cpp)
target_link_libraries(ownership_corpus_test PRIVATE nex_cli nex_syntax_test_support)
# The cleanup plan (slice 9, step 5), followed along the paths of graphs, those of every accepted
# program among them.
nex_add_analysis_test(ownership_cleanup_test ownership_cleanup_test.cpp)
target_link_libraries(ownership_cleanup_test PRIVATE nex_cli nex_syntax_test_support)
# throws, ?, throw, catch and the return forms (slice 5, task 10).
nex_add_analysis_test(analysis_results_test analysis_results_test.cpp)
# Every Result is handled, and has no members (slice 5, task 11). Loops that were walked again for
# each enclosing loop would run past the timeout.
add_executable(analysis_handling_test analysis_handling_test.cpp)
target_link_libraries(analysis_handling_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(analysis_handling_test PROPERTIES TIMEOUT 60)
# Calls, prints and operator diagnostics at a large size: quadratic work runs past the timeout. The
# longest tests take up to about 40 s in a Debug build by clang-cl while other tests and builds run,
# so 60 s left too little margin and the timeout is 120 s. A Debug build by cl takes twice the time
# for the same linear work, up to 80 s for a test, so cl has a longer timeout still.
add_executable(analysis_scaling_test analysis_scaling_test.cpp)
target_link_libraries(analysis_scaling_test PRIVATE nex_analysis nex_options GTest::gtest_main)
# For <windows.h>, which its peak of memory needs: no min and max macros, and no more than is used.
if(WIN32)
    target_compile_definitions(analysis_scaling_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
set(nex_scaling_timeout 120)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(nex_scaling_timeout 180)
endif()
gtest_discover_tests(analysis_scaling_test PROPERTIES LABELS slow TIMEOUT ${nex_scaling_timeout})
# Lowering, verifying and printing at a large size, with the same limit.
add_executable(flow_scaling_test flow_scaling_test.cpp)
target_link_libraries(flow_scaling_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(flow_scaling_test PROPERTIES LABELS slow TIMEOUT ${nex_scaling_timeout})
# The move checker at a large size (slice 8, step 9), with the same limit.
add_executable(ownership_scaling_test ownership_scaling_test.cpp)
target_link_libraries(ownership_scaling_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(ownership_scaling_test PROPERTIES LABELS slow TIMEOUT ${nex_scaling_timeout})
# Required constants and compile-time assertions (slice 5, task 12). The tests of large inputs,
# chains of up to 100,000 constants among them, are slow and the rest run in the quick preset.
string(CONCAT nex_slow_constants
    "AnalysisConstants.LongChainsOfConstantsAreEvaluated:"
    "AnalysisConstants.ALongChainThroughLengthsIsEvaluated:"
    "AnalysisConstants.ALongConstantExpressionIsEvaluated:"
    "AnalysisConstants.ALongChainOfMissedNeedsIsChecked:"
    "AnalysisConstants.ManyDefaultsThatLiteralsLeaveAreCheap:"
    "AnalysisConstants.AChainOfSpreadConstantsIsChecked")
add_executable(analysis_constants_test analysis_constants_test.cpp)
target_link_libraries(analysis_constants_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(analysis_constants_test TEST_FILTER "${nex_slow_constants}"
    PROPERTIES LABELS slow TIMEOUT 60)
gtest_discover_tests(analysis_constants_test TEST_FILTER "-${nex_slow_constants}"
    PROPERTIES TIMEOUT 60)

# The values of constants and literals that lowering reads. Expanding a spread in its shared chains
# would take more memory than there is, or run past the timeout.
add_executable(constant_table_test constant_table_test.cpp)
target_link_libraries(constant_table_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(constant_table_test PROPERTIES TIMEOUT 60)

# The closure of the tables, their determinism (slice 5, task 13). The corpus is read as the
# driver reads it, so it links nex_cli for the package loader.
nex_add_analysis_test(analysis_closure_test analysis_closure_test.cpp)
target_link_libraries(analysis_closure_test PRIVATE nex_cli nex_syntax_test_support)
# Chains of 100,000 declarations, and a chain of 100,000 ifs, so it is slow. It is registered by
# hand to have a time limit: following a chain again for every element would take far longer.
add_executable(analysis_depth_test analysis_depth_test.cpp)
target_link_libraries(analysis_depth_test PRIVATE nex_analysis nex_options GTest::gtest_main)
gtest_discover_tests(analysis_depth_test PROPERTIES LABELS slow TIMEOUT 300)

# Identifiers, module paths and the manifest (slice 4, task 1).
nex_add_names_test(manifest_test manifest_test.cpp)
nex_add_names_test(module_path_test module_path_test.cpp)
# The built-in table and declaration collection (slice 4, task 2). They share names_fixture.hpp.
nex_add_names_test(names_builtins_test names_builtins_test.cpp)
nex_add_names_test(names_collect_test names_collect_test.cpp)
# Imports, re-exports and import cycles (slice 4, task 3). The depth tests build 100,000 modules, so
# they are slow.
nex_add_names_test(names_import_test names_import_test.cpp)
set(nex_frontend_test_labels slow)
nex_add_names_test(names_import_depth_test names_import_depth_test.cpp)
unset(nex_frontend_test_labels)
# Signatures, types, impls, attributes and the rejected-signature gate (slice 4, task 4). The depth
# test follows chains of 100,000 aliases, so it is slow.
nex_add_names_test(names_signature_test names_signature_test.cpp)
# It is registered by hand to have a time limit: following each chain again for every impl would
# take far longer.
add_executable(names_signature_depth_test names_signature_depth_test.cpp)
target_link_libraries(names_signature_depth_test PRIVATE nex_names nex_options GTest::gtest_main)
gtest_discover_tests(names_signature_depth_test PROPERTIES LABELS slow TIMEOUT 300)

nex_add_frontend_test(lexer_test lexer_test.cpp)
nex_add_frontend_test(parser_test parser_test.cpp)
nex_add_frontend_test(syntax_codes_test syntax_codes_test.cpp)

# The allocation test replaces the global allocation functions to count them, so it is its own
# executable and no other test links alloc_counter.cpp. See alloc_count_test.cpp.
nex_add_frontend_test(alloc_count_test alloc_count_test.cpp alloc_counter.cpp)

# The test support of the syntax tree (slice 3, step 4b): the dump, the validators and the digest.
# It is test-only and has no contract. The tests and nex_syntax_dump share this one library.
add_library(nex_syntax_test_support STATIC syntax_check.cpp syntax_dump.cpp)
target_link_libraries(nex_syntax_test_support PUBLIC nex_frontend nex_options)

# nex_syntax_dump <file> prints the dump of a file's tree (a test-only tool, see syntax_dump_main.cpp).
add_executable(nex_syntax_dump syntax_dump_main.cpp)
target_link_libraries(nex_syntax_dump PRIVATE nex_syntax_test_support nex_options)

nex_add_frontend_test(field_sensitivity_test field_sensitivity_test.cpp)
nex_add_frontend_test(syntax_support_test syntax_support_test.cpp)
target_link_libraries(field_sensitivity_test PRIVATE nex_syntax_test_support)
target_link_libraries(syntax_support_test PRIVATE nex_syntax_test_support)
target_link_libraries(parser_test PRIVATE nex_syntax_test_support)

# Expressions and constants (slice 3, step 5). expression_tools.hpp is shared by these tests.
nex_add_frontend_test(expression_test expression_test.cpp)
target_link_libraries(expression_test PRIVATE nex_syntax_test_support)
set(nex_frontend_test_labels slow)
nex_add_frontend_test(expression_depth_test expression_depth_test.cpp)
target_link_libraries(expression_depth_test PRIVATE nex_syntax_test_support)
nex_add_frontend_test(expression_oracle_test expression_oracle_test.cpp)
target_link_libraries(expression_oracle_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)
target_link_libraries(alloc_count_test PRIVATE nex_syntax_test_support)

# Functions, blocks, simple statements, tests and compile-time asserts (slice 3, step 6). The block
# depth tests build 100,000-level inputs, so they are slow, as the expression depth tests are.
nex_add_frontend_test(statement_test statement_test.cpp)
target_link_libraries(statement_test PRIVATE nex_syntax_test_support)

# If, for, match, patterns, the block of a catch and the head restriction (slice 3, step 7).
nex_add_frontend_test(control_flow_test control_flow_test.cpp)
target_link_libraries(control_flow_test PRIVATE nex_syntax_test_support)
# The depth tests build 100,000-level inputs, so they are slow, as the other depth tests are.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(control_flow_depth_test control_flow_depth_test.cpp)
target_link_libraries(control_flow_depth_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)
set(nex_frontend_test_labels slow)
nex_add_frontend_test(statement_depth_test statement_depth_test.cpp)
target_link_libraries(statement_depth_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)

# nex_syntax_dump: a good file prints its tree and exits 0, a missing file exits 1, and no argument
# exits 2. syntax_dump_check.cmake runs the tool and checks the exit code and the text. The good file
# is written at configure time, in the build directory.
set(nex_dump_good "${CMAKE_CURRENT_BINARY_DIR}/nex_syntax_dump_good.nex")
file(WRITE "${nex_dump_good}" "type T = Option<a.b, [u8; 4]>\n")
set(nex_dump_missing "${CMAKE_CURRENT_BINARY_DIR}/nex_syntax_dump_missing.nex")
set(nex_dump_check "${CMAKE_CURRENT_SOURCE_DIR}/syntax_dump_check.cmake")
add_test(NAME NexSyntaxDump.GoodFileExitsZeroAndPrintsItsTree
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_syntax_dump>" "-DINPUT=${nex_dump_good}"
        -DEXPECT_EXIT=0
        "-DEXPECT_START=tree file=0:1 items=1 decls=1 stmts=0 exprs=1 types=4 patterns=0"
        -P "${nex_dump_check}")
add_test(NAME NexSyntaxDump.MissingFileExitsOne
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_syntax_dump>" "-DINPUT=${nex_dump_missing}"
        -DEXPECT_EXIT=1 "-DEXPECT_ERROR=cannot read"
        -P "${nex_dump_check}")
add_test(NAME NexSyntaxDump.NoArgumentExitsTwo
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_syntax_dump>"
        -DEXPECT_EXIT=2 "-DEXPECT_ERROR=usage: nex_syntax_dump"
        -P "${nex_dump_check}")

# The declaration nodes: structs, enums, interfaces, impls and attributes (slice 3, step 8). The
# tree test builds every node by hand, and the parser test parses programs of them.
nex_add_frontend_test(declaration_tree_test declaration_tree_test.cpp)
target_link_libraries(declaration_tree_test PRIVATE nex_syntax_test_support)
nex_add_frontend_test(declaration_test declaration_test.cpp)
target_link_libraries(declaration_test PRIVATE nex_syntax_test_support)
# The depth test builds 100,000-level inputs, so it is slow, as the other depth tests are.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(declaration_depth_test declaration_depth_test.cpp)
target_link_libraries(declaration_depth_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)

# The grammar and the conformance corpus, in process (slice 3, step 9). grammar_examples_test reads
# docs/reference.md and holds an accepting example for each of its productions;
# corpus_parse_test parses every program of tests/conformance.
nex_add_frontend_test(grammar_examples_test grammar_examples_test.cpp)
target_link_libraries(grammar_examples_test PRIVATE nex_syntax_test_support)
nex_add_frontend_test(corpus_parse_test corpus_parse_test.cpp)
target_link_libraries(corpus_parse_test PRIVATE nex_syntax_test_support)

# Generated programs and their mutations (slice 3, step 9). The generator and the mutator are
# test-only. The test makes thousands of programs and mutants, so it is slow in a Debug build.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(generated_program_test generated_program_test.cpp program_generator.cpp
    program_mutator.cpp)
target_link_libraries(generated_program_test PRIVATE nex_syntax_test_support
    nlohmann_json::nlohmann_json nlohmann_json_schema_validator::validator)
unset(nex_frontend_test_labels)

# Recovery rule R of the lexer (slice 3, step 10a): the token streams of every valid input with and
# without the rule, the pinned cases and the seeded soups. It uses the program generator.
nex_add_frontend_test(lexer_recovery_test lexer_recovery_test.cpp program_generator.cpp)
target_link_libraries(lexer_recovery_test PRIVATE nex_syntax_test_support)

# Recovery of the parser from syntax errors (slice 3, step 10b): item and statement recovery, the
# unclosed body rule, the malformed token of the lexer, linear work and the depth counter.
nex_add_frontend_test(recovery_test recovery_test.cpp)
target_link_libraries(recovery_test PRIVATE nex_syntax_test_support)

# A seeded fuzz of the recovery (slice 3, step 10c): 20,000 random and shuffled inputs. It makes
# tens of thousands of parses, so it is slow in a Debug build.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(recovery_fuzz_test recovery_fuzz_test.cpp program_generator.cpp)
target_link_libraries(recovery_fuzz_test PRIVATE nex_syntax_test_support
    nlohmann_json::nlohmann_json nlohmann_json_schema_validator::validator)
unset(nex_frontend_test_labels)

# Linear work of the recovery on error-dense input (slice 3, step 10c): families of errors, and the
# nested-failure family with its multiplier per depth.
# The flat families parse files of up to 270,000 tokens, so it is slow in a Debug build.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(recovery_scaling_test recovery_scaling_test.cpp)
target_link_libraries(recovery_scaling_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)

# The depth limit audit (slice 3, step 11): the depth tests for each site and for mixed sites, and
# the inventory of the recursive functions of the parser (a scan of the source). The depth test
# builds 100,000-level inputs, so it is slow, as the other depth tests are.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(depth_test depth_test.cpp)
target_link_libraries(depth_test PRIVATE nex_syntax_test_support)
unset(nex_frontend_test_labels)
nex_add_frontend_test(depth_inventory_test depth_inventory_test.cpp)
target_link_libraries(depth_inventory_test PRIVATE nex_syntax_test_support)

# The scaling gate (slice 3, step 14a): the generated families at 200, 2,000 and 20,000 units, the
# work counters against the 1.5 ratio and the 5% slope, and the nested shapes beyond if/else.
# parse_properties.hpp gives the shared bounds, and it needs the JSON schema validator to link.
# The binary takes about 13 s in a Debug build (the linearity of the nested shapes at 288,000
# tokens is the longest test), over the 10 s that the slow label is for, so the test is slow.
set(nex_frontend_test_labels slow)
nex_add_frontend_test(scaling_test scaling_test.cpp)
target_link_libraries(scaling_test PRIVATE nex_syntax_test_support nlohmann_json::nlohmann_json
    nlohmann_json_schema_validator::validator)
unset(nex_frontend_test_labels)

# The bounded diagnostics (slice 3, step 14c): the first ones by offset and the NX0105 note, and
# the same tokens, tree and counts at every limit.
nex_add_frontend_test(diagnostic_limit_test diagnostic_limit_test.cpp program_generator.cpp
    program_mutator.cpp)
target_link_libraries(diagnostic_limit_test PRIVATE nex_syntax_test_support)

# The measurement harness (slice 3, step 14b): nex_frontend_measure lexes and parses one input many
# times and prints times, counts and allocations. It is built with the tests and not registered in
# CTest. The same source is built twice: with the counting allocator (the counts) and with it
# switched off (the times and the peak working set: see measure_frontend.ps1). The test runs the
# functions of measure_core.hpp, so that the harness cannot break unnoticed.
add_executable(nex_frontend_measure measure_frontend.cpp program_generator.cpp alloc_counter.cpp)
target_link_libraries(nex_frontend_measure PRIVATE nex_frontend nex_options)
add_executable(nex_frontend_measure_timing measure_frontend.cpp program_generator.cpp
    alloc_counter_off.cpp)
target_link_libraries(nex_frontend_measure_timing PRIVATE nex_frontend nex_options)
nex_add_frontend_test(measure_frontend_test measure_frontend_test.cpp program_generator.cpp
    alloc_counter.cpp)
target_link_libraries(measure_frontend_test PRIVATE nex_syntax_test_support)

# The exit status of the harness: 0 when it measures, 2 for a usage error. No test times anything.
add_test(NAME NexFrontendMeasure.OneRunExitsZeroAndPrintsItsConfig
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_frontend_measure>"
        "-DINPUT=many-small-items;10;1" -DEXPECT_EXIT=0
        "-DEXPECT_START=config input=many-small-items units=10 phase=both keep=0 counting=1"
        -P "${nex_dump_check}")
add_test(NAME NexFrontendMeasure.NoArgumentExitsTwo
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_frontend_measure>"
        -DEXPECT_EXIT=2 "-DEXPECT_ERROR=usage: nex_frontend_measure"
        -P "${nex_dump_check}")

# The wrapper passes an argument that contains spaces on as one argument. The file is written at
# configure time, in the build directory. The wrapper is for Windows only: it uses psapi.dll.
find_program(nex_powershell NAMES powershell pwsh)
if(WIN32 AND nex_powershell)
    set(nex_measure_spaced "${CMAKE_CURRENT_BINARY_DIR}/nex measure spaced.nex")
    file(WRITE "${nex_measure_spaced}" "type T = u8\n")
    add_test(NAME NexFrontendMeasure.WrapperPassesAPathWithSpaces
        COMMAND "${nex_powershell}" -NoProfile -File
            "${CMAKE_CURRENT_SOURCE_DIR}/measure_frontend.ps1"
            "$<TARGET_FILE:nex_frontend_measure_timing>" --file "${nex_measure_spaced}" 1)
endif()

# The keyword lookup experiment (slice 3, step 14b): the linear search of the lexer against buckets
# by length, generated from the same table. It is built with the tests. Its throughput run is not
# in CTest; its --check mode is, against detail/lexer_words.hpp and a copy of it with one word more,
# which the check must report.
add_executable(nex_keyword_lookup_experiment keyword_lookup_experiment.cpp program_generator.cpp)
target_link_libraries(nex_keyword_lookup_experiment PRIVATE nex_frontend nex_options)
set(nex_lexer_source "${PROJECT_SOURCE_DIR}/compiler/frontend/detail/lexer_words.hpp")
set(nex_lexer_extra_word "${CMAKE_CURRENT_BINARY_DIR}/nex_lexer_with_an_extra_word.txt")
file(READ "${nex_lexer_source}" nex_lexer_text)
file(WRITE "${nex_lexer_extra_word}"
    "${nex_lexer_text}word(\"zzz\", TokenKind::reserved_word),\n")
add_test(NAME NexKeywordLookup.TheCopyIsTheTableOfTheLexer
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_keyword_lookup_experiment>"
        "-DINPUT=--check;${nex_lexer_source}" -DEXPECT_EXIT=0 "-DEXPECT_START=correctness:"
        -P "${nex_dump_check}")
add_test(NAME NexKeywordLookup.AWordThatTheCopyLacksFailsTheCheck
    COMMAND ${CMAKE_COMMAND} "-DDUMP=$<TARGET_FILE:nex_keyword_lookup_experiment>"
        "-DINPUT=--check;${nex_lexer_extra_word}" -DEXPECT_EXIT=1
        "-DEXPECT_ERROR=lexer_words.hpp has a word that the copy lacks: zzz"
        -P "${nex_dump_check}")
# Bodies: scopes, lookup and deferred lookups (slice 4, task 5). The depth test builds bodies of
# 100,000 elements, so it is slow.
nex_add_names_test(names_body_test names_body_test.cpp)
nex_add_names_test(names_messages_test names_messages_test.cpp)
# Generic parameters in bodies, under growth of the symbols (slice 4 corrective work).
nex_add_names_test(names_generic_test names_generic_test.cpp)
# The same with 100,000 generic parameters, so it is slow, and it has a time limit: a scan for each
# name or a copy of the scope for each method would take far longer.
add_executable(names_generic_depth_test names_generic_depth_test.cpp)
target_link_libraries(names_generic_depth_test PRIVATE nex_names nex_options GTest::gtest_main)
gtest_discover_tests(names_generic_depth_test PROPERTIES LABELS slow TIMEOUT 300)
set(nex_frontend_test_labels slow)
nex_add_names_test(names_body_depth_test names_body_depth_test.cpp)
unset(nex_frontend_test_labels)
# Declared types and member lookup on values (slice 4, task 6). The depth test carries a type
# through 100,000 elements, so it is slow, and it has a time limit: ordering the constants or
# reading a chain again for every element would take far longer.
nex_add_names_test(names_declared_type_test names_declared_type_test.cpp)
add_executable(names_declared_type_depth_test names_declared_type_depth_test.cpp)
target_link_libraries(names_declared_type_depth_test PRIVATE nex_names nex_options GTest::gtest_main)
gtest_discover_tests(names_declared_type_depth_test PROPERTIES LABELS slow TIMEOUT 300)
# The read-only lookup interface (slice 5, task 2).
nex_add_names_test(names_queries_test names_queries_test.cpp)
# What is retained of repeated diagnostics (slice 4 corrective work, A3). The depth test names a
# type of 100,000 characters and fails it 100,000 times, so it is slow, and it has a time limit: a
# message built for each repeat would need gigabytes.
nex_add_names_test(names_diagnostic_test names_diagnostic_test.cpp)
add_executable(names_diagnostic_depth_test names_diagnostic_depth_test.cpp)
target_link_libraries(names_diagnostic_depth_test PRIVATE nex_names nex_options GTest::gtest_main)
gtest_discover_tests(names_diagnostic_depth_test PROPERTIES LABELS slow TIMEOUT 300)
# The printed forms (slice 4, task 7). Two tests read programs of the corpus, found through
# repo_root() in repo_root.hpp.
nex_add_names_test(names_render_test names_render_test.cpp)
# The printed forms of 100,000 elements, so it is slow, and it has a time limit: in the alias,
# module and field tests of 100,000 a recursion would overflow the stack, and an alias walk for each
# impl would take far longer. The type and array tests nest 250 deep, as far as the parser allows
# (256), so they pin the output of the iterative rendering and do not test for a stack overflow.
add_executable(names_render_depth_test names_render_depth_test.cpp)
target_link_libraries(names_render_depth_test PRIVATE nex_names nex_options GTest::gtest_main)
gtest_discover_tests(names_render_depth_test PROPERTIES LABELS slow TIMEOUT 300)
