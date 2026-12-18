# The front end: tokens, the lexer, the syntax tree and the parser. It depends on
# nex_support and nex_options only, never on LLVM. Headers are included as "frontend/<name>.hpp"
# from the include root compiler/.
add_library(nex_frontend STATIC
    lexer.cpp parser.cpp parser_items.cpp parser_members.cpp parser_types.cpp
    parser_expressions.cpp parser_patterns.cpp parser_statements.cpp
    parser_recovery.cpp)
target_include_directories(nex_frontend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_frontend PUBLIC nex_support nex_options)
