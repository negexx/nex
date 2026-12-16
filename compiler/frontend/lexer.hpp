// The lexer: one eager pass over one file of the source map. The result holds every token, ending
// with one eof token, and every lexical diagnostic. A malformed token has one error token and at
// most one diagnostic of its own. The file's first ill-formed UTF-8 sequence always has its
// diagnostic, at its lead byte, even inside a token that has a problem of its own, and no later
// one has a diagnostic.
//
// A line break yields an nl token unless a rule of the reference's "Newlines and statement
// continuation" suppresses it (ADR 0005). The lexer applies them with a stack of the open brackets,
// the token before the break and the token after it. An nl spans the first line break of its run of
// breaks, blanks and comments: an LF, or a CR LF. A CR with no LF is not a line break.
//
// With a limit (LexOptions::max_diagnostics), only the first diagnostics in ascending order of
// begin offset are kept, and one NX0105 note follows them (diagnostic_list.hpp). The limit changes
// nothing else.
//
// Recovery rule R (ADR 0005, the amendment of 14 December 2026) applies to invalid input only.
// With a line break pending, no brace or match body open and an item keyword next, the lexer pops
// every open ( and [, forgets the match keywords that wait for a brace, and emits the nl that rule
// 2 or rule 4 would have suppressed. It adds no token but that nl, which stands for a real line
// break. On a valid program it never acts, so the tokens are the same with and without it.
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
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
    // Pushes and pops of the bracket stack that happened: one for each ( [ or { and one for each
    // bracket that a closer popped. A closer that pops nothing counts none.
    std::uint64_t bracket_operations{};
    // How often recovery rule R acted: at a line break before an item keyword with no brace open,
    // it emitted an nl that rule 2 or rule 4 would have suppressed, or forgot a match keyword that
    // was still waiting for its brace. Each line break counts once. Always 0 for a valid program.
    std::uint64_t recovery_breaks{};
};

// What the lexer may do. The default is what every caller wants.
struct LexOptions {
    // Recovery rule R. Off only for tests that compare the tokens with and without the rule.
    bool recovery = true;
    // The most diagnostics to keep, the NX0105 note not counted (kNoDiagnosticLimit: all).
    std::size_t max_diagnostics = kDefaultMaxDiagnostics;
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
// what it holds); parse sorts them. When the limit leaves some out, those kept do ascend.
[[nodiscard]] std::expected<LexResult, SourceError> lex(const SourceMap& map, FileId file,
                                                        LexOptions options = {});

// lex, with the diagnostics offered to `diagnostics`: the result's own list is empty. parse uses
// it, so that lexical and syntax diagnostics share one list and one limit.
[[nodiscard]] std::expected<LexResult, SourceError>
lex_into(const SourceMap& map, FileId file, bool recovery, DiagnosticList& diagnostics);

}  // namespace nex
