// The lexer: one eager pass over one file of the source map. The result holds every token, ending
// with one eof token, and every lexical diagnostic. Lexical errors are always reported; the one
// exception is ill-formed UTF-8, where only the first sequence of a file has a diagnostic.
#pragma once

#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <vector>

namespace nex {

// What the lexer did, in plain counts that are the same on every machine and every run.
struct LexStats {
    // Source bytes the scanner inspected, counted at each scan step.
    std::uint64_t bytes_examined{};
    // Pushes and pops of the bracket stack.
    std::uint64_t bracket_operations{};
};

struct LexResult {
    FileId file{};
    std::vector<Token> tokens;
    std::vector<Diagnostic> diagnostics;
    LexStats stats;
};

// Lexes the current text of file. A file id that names no current snapshot gives its error. Time is
// linear in the size of the text.
[[nodiscard]] std::expected<LexResult, SourceError> lex(const SourceMap& map, FileId file);

}  // namespace nex
