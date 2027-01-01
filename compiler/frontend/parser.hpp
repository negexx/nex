// The parser: one pass over the tokens of one file of the source map.
//
// parse lexes the file, parses the tokens and returns the tree with the lexical and the syntax
// diagnostics together, stably sorted by begin offset (a lexical diagnostic comes before a syntax
// one at the same offset). The parse is a pure function of the text: no global state, so two
// calls give equal results. With a limit, only the first diagnostics of that order are kept and one
// NX0105 note follows them (diagnostic_list.hpp); the tree and the counts are the same at every
// limit.
//
// A syntax error is recovered from (slice 3, step 10b). The item or the statement that holds it is
// rolled back, one syntax diagnostic is reported for the region, and an error node stands for the
// skipped tokens: an ErrorDecl among the items, an ErrorStmt in a block. Parsing goes on at the
// next item start (a token that starts an item, at depth 0 counted from the first token of the item
// that failed) or at the next statement boundary (a line break at the block's own depth, or the
// closing brace of the block, which stays). A body that is not closed ends at a token that cannot
// belong to it and unambiguously starts an item, with one diagnostic and no inserted token; the
// declaration that holds it is then an ErrorDecl up to that token. A malformed token of the lexer
// stands for one operand, name, type or pattern and causes no syntax diagnostic of its own: its
// NX0101 is the one diagnostic of the lexical error. The recovery is described in
// docs/architecture.md and parser_recovery.hpp.
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <vector>

namespace nex {

// What the parser did, in plain counts that are the same on every machine and every run.
struct ParseStats {
    // Calls of the token cursor: each peek, advance and split of a >= counts one. Linear in the
    // number of tokens at a fixed depth: a token is looked at a few times, and a region that fails
    // inside another failing region is scanned again by each enclosing one, up to about 249 steps
    // per token at the depth cap (docs/decisions/0010-syntax-tree-and-recovery.md, topic 11).
    std::uint64_t cursor_steps{};
    // Nodes created, of every category: the work done, not what the tree holds. A failed item's
    // nodes are rolled back out of the tree and stay counted. Equal to the number of nodes in the
    // tree when no item failed, and at least that many when one did.
    std::uint64_t nodes_created{};
    // The tokens that error nodes stand for, counted once: every token inside the span of an
    // ErrorDecl or an ErrorStmt of the tree, line breaks inside the span included, and none that a
    // rolled-back region held. Zero when the parse found no syntax error.
    std::uint64_t tokens_skipped{};
    // The recovery regions entered, the ones that an enclosing region later swallowed included.
    // Each has at most one syntax diagnostic, and none when its failure was at a malformed token or
    // at an end of file that already had one, so the syntax diagnostics are at most this many, and
    // the error nodes of the tree at most this many.
    std::uint64_t error_regions{};
    // Of those, the regions that began at a token that cannot follow an item or a statement that
    // held a region of its own already (a diagnostic or a malformed token), and have no diagnostic
    // for that reason: the rest of the
    // same mistake, as the `garbage` of `fn a() { let = 1 }  garbage`. A region with no diagnostic
    // otherwise holds a malformed token, whose NX0101 is the diagnostic.
    std::uint64_t silent_regions{};
};

// Whether a `drop` block is NX0102, as it is until its ownership rules are checked (ADR 0057, task
// 6.2). Test-only: nothing but a test may accept one.
enum class DropBlocks : std::uint8_t { refused, accepted };

struct ParseResult {
    SyntaxTree tree;
    std::vector<Diagnostic> diagnostics;
    LexStats lex_stats;
    ParseStats parse_stats;
};

// Parses the current text of file. A file id that names no current snapshot gives its error.
// max_diagnostics is the most diagnostics to keep, the note not counted (kNoDiagnosticLimit: all).
// Scanning and parsing are linear in the size of the text. Ordering the diagnostics is O(d log d)
// in the number d of those kept, which the counters of LexStats and ParseStats do not cover.
[[nodiscard]] std::expected<ParseResult, SourceError>
parse(const SourceMap& map, FileId file, std::size_t max_diagnostics = kDefaultMaxDiagnostics,
      DropBlocks drop_blocks = DropBlocks::refused);

}  // namespace nex
