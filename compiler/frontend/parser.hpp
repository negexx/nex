// The parser: one pass over the tokens of one file of the source map.
//
// parse lexes the file, parses the tokens and returns the tree with the lexical and the syntax
// diagnostics together, stably sorted by begin offset (a lexical diagnostic comes before a syntax
// one at the same offset). The parse is a pure function of the text: no global state, so two
// calls give equal results.
//
// Until recovery exists (slice 3, step 10), the first syntax error ends the parse: it gets one
// diagnostic, and the rest of the file, from the first token that no completed item holds, up to
// the last token before the end of the file, becomes one error declaration, the last item of the
// tree. The nodes that the failed item made are removed from the tree first, so the tree holds
// only nodes that items() reaches. The skipped tokens are all counted in
// ParseStats::tokens_skipped, the ones that the failed item had already read included.
#pragma once

#include "frontend/lexer.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <vector>

namespace nex {

// What the parser did, in plain counts that are the same on every machine and every run.
struct ParseStats {
    // Calls of the token cursor: each peek, advance and split of a >= counts one. Linear in the
    // number of tokens: a token is looked at a small, fixed number of times.
    std::uint64_t cursor_steps{};
    // Nodes created, of every category: the work done, not what the tree holds. A failed item's
    // nodes are rolled back out of the tree and stay counted. Equal to the number of nodes in the
    // tree when no item failed, and at least that many when one did.
    std::uint64_t nodes_created{};
    // The tokens of the error declaration, not counting the end of the file. Zero when the parse
    // found no syntax error.
    std::uint64_t tokens_skipped{};
};

struct ParseResult {
    SyntaxTree tree;
    std::vector<Diagnostic> diagnostics;
    LexStats lex_stats;
    ParseStats parse_stats;
};

// Parses the current text of file. A file id that names no current snapshot gives its error.
// Scanning and parsing are linear in the size of the text. Merging and ordering the diagnostics is
// O(d log d) in their number d, which the counters of LexStats and ParseStats do not cover.
[[nodiscard]] std::expected<ParseResult, SourceError> parse(const SourceMap& map, FileId file);

}  // namespace nex
