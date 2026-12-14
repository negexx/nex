// The lexer: one eager pass over one file of the source map. The result holds every token, ending
// with one eof token, and every lexical diagnostic. A malformed token has one error token. It has
// one diagnostic too, with two exceptions: ill-formed UTF-8, where only the first sequence of a
// file has a diagnostic, and a string or character literal, which reports only its first problem
// that has one.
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
    // A count of scan steps, not of bytes: every read of a source byte counts one, so a byte that
    // is read twice counts twice. A non-ASCII lead byte is counted by the byte read and again, with
    // the rest of its sequence, by the UTF-8 adapter; an ill-formed sequence counts one for the
    // adapter. The count is the same on every machine and run, and at most a small constant times
    // the file size, which is what a linear-time test needs.
    std::uint64_t bytes_examined{};
    // Pushes and pops of the bracket stack. Always 0 until the lexer has a bracket stack (step 3).
    std::uint64_t bracket_operations{};
};

struct LexResult {
    FileId file{};
    std::vector<Token> tokens;
    std::vector<Diagnostic> diagnostics;
    LexStats stats;
};

// Lexes the current text of file. A file id that names no current snapshot gives its error. Time is
// linear in the size of the text. The diagnostics of the result come in the order the lexer found
// them, which is not promised to ascend by offset (an unterminated block comment is reported after
// what it holds); parse sorts them.
[[nodiscard]] std::expected<LexResult, SourceError> lex(const SourceMap& map, FileId file);

}  // namespace nex
