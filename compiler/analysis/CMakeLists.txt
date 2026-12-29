# The type checker (slice 5): the types of declarations and bodies, patterns, results and required
# constants. It depends on name resolution, the front end, nex_support and nex_options only, and it
# never touches the file system. Headers are included as "analysis/<name>.hpp" from the include
# root compiler/.
add_library(nex_analysis STATIC
    aggregates.cpp
    analyze.cpp
    arrays.cpp
    bindings.cpp
    block_endings.cpp
    calls.cpp
    components.cpp
    conditions.cpp
    conformance.cpp
    constant_table.cpp
    constants.cpp
    constraints.cpp
    containment.cpp
    context.cpp
    copy_types.cpp
    declarations.cpp
    exhaustiveness.cpp
    expressions.cpp
    flow/builder.cpp
    flow/dominators.cpp
    flow/facts.cpp
    flow/lower.cpp
    flow/lower_aggregates.cpp
    flow/lower_control.cpp
    flow/lower_index.cpp
    flow/lower_values.cpp
    flow/mentions.cpp
    flow/modes.cpp
    flow/print.cpp
    flow/verify.cpp
    generics.cpp
    handling.cpp
    instances.cpp
    integer.cpp
    literals.cpp
    member_tables.cpp
    needs.cpp
    operators.cpp
    ownership/cleanup.cpp
    ownership/events.cpp
    ownership/handovers.cpp
    ownership/holders.cpp
    ownership/liveness.cpp
    ownership/loan_cover.cpp
    ownership/loan_reports.cpp
    ownership/loan_scan.cpp
    ownership/loans.cpp
    ownership/matching.cpp
    ownership/moves.cpp
    ownership/mutability.cpp
    ownership/next_uses.cpp
    ownership/ownership.cpp
    ownership/places.cpp
    ownership/roots.cpp
    ownership/versions.cpp
    ownership/walk.cpp
    patterns.cpp
    persistent_arrays.cpp
    requirements.cpp
    results.cpp
    signatures.cpp
    sources.cpp
    statements.cpp
    storage.cpp
    substitution.cpp
    types.cpp
    units.cpp
    view_headers.cpp
    walker.cpp
    written_types.cpp)
target_include_directories(nex_analysis PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_analysis PUBLIC nex_names nex_frontend nex_support nex_options)
