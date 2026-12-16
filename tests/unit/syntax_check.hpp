// Checks of a syntax tree and of its diagnostics, and the structural digest of a tree (slice 3,
// step 4b). They are test support and have no contract.
//
// validate_syntax reads the tree through the public accessors only (items(), the per-category
// accessors, list(), span(), contains(), file(), the node counts and mark()) and returns one
// message per problem, empty when the tree is valid. A message names the node kind, its index and
// the offset of the problem, so a test can tell the faults apart. The token list is checked first:
// when it is not in order, is empty, has an empty token, or does not end with an eof at the end of
// the text, its messages are the only ones returned. The rules are:
//   - the tree's file is the source's (a node holds no file of its own: SyntaxTree::span builds
//   each
//     span with the tree's), every span lies inside the text, and begins no later than it ends;
//   - a node begins at the begin of a token that is not a line break or the end of the file, and
//     ends at the end of such a token: never inside a token, never on a line break, and never after
//     the spaces or the comment before one. Two split offsets are also allowed, one byte into a >=
//     (the parser splits it): an error node may begin there, and a type with type arguments may
//     end there (the closing > of its list), each only when such a type ends at that offset;
//   - a name (a name of a declaration, an alias, an import item, a path segment) is exactly one
//     identifier token;
//   - children lie inside their parent, siblings are in source order and disjoint, and a path has
//     at least one segment and an import list at least one item;
//   - an error node covers at least one byte, its skipped range, and holds no child; a malformed
//     token that stands for an operand, a type or a pattern is a node of exactly that token, and a
//     name may be a malformed token;
//   - every node reachable from items() is reached exactly once, and the arenas hold no other node;
//   - every list lies inside its pool, no two nodes share an element, and every element of every
//     pool is named by a node.
//
// validate_diagnostics checks that each span of a diagnostic and of its related locations lies in
// the text on a token boundary, one byte into a split >=, or inside a malformed token (the lexer
// points at a backslash or at a lead byte inside one). The ill-formed UTF-8 diagnostic is the one
// exception: it is one non-ASCII byte, wherever the lexer found it, comments included.
//
// validate_recovery checks what step 10b adds to a parse: the error nodes (ErrorDecl and ErrorStmt)
// are in ascending order and disjoint; the tokens they span, line breaks inside them included, are
// exactly ParseStats::tokens_skipped; there are no more error nodes and no more syntax diagnostics
// (NX0102, NX0103, NX0104) than ParseStats::error_regions; every syntax diagnostic lies inside an
// error node, or at the first token after one (the line break or the token that ended its region),
// and none is at the begin of a malformed token; and the diagnostics are in ascending order. The
// inverse holds too: a tree with an error node of any kind has a diagnostic, and each error node
// (ErrorDecl, ErrorStmt) holds a malformed token or a syntax diagnostic, or is one of the
// ParseStats::silent_regions (the rest of a mistake that the region before it reported), of which
// there are no more than error nodes with a diagnostic or a malformed token.
//
// digest and diagnostics_digest are a 64-bit rolling hash (FNV-1a) of the tree and of the
// diagnostics. The digest of a tree is the counts, then each node reached from items() in
// pre-order and source order, with its kind (the alternative index), its span, its ID and its
// fields, and then the list elements it names. Its byte stream is the one that alloc_count_test
// pins. validate_syntax visits the tree in its own order and reports its messages in that order.
//
// Everything here walks with an explicit stack and uses no recursion, so a 255-level nesting and a
// 10,000-item file are the same work as a flat file.
#pragma once

#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex_test {

// The problems of a tree, as messages. Empty means the tree is valid. text is the source it was
// parsed from, tokens are the tokens of that source (the lexer's, in order, ending with eof), and
// source_file is the file of that source: the tree must have been made for it.
[[nodiscard]] std::vector<std::string> validate_syntax(const nex::SyntaxTree& tree,
                                                       std::string_view text,
                                                       std::span<const nex::Token> tokens,
                                                       nex::FileId source_file);

// The problems of the spans of diagnostics, as messages. Empty means every span is valid.
[[nodiscard]] std::vector<std::string>
validate_diagnostics(std::string_view text, std::span<const nex::Token> tokens,
                     std::span<const nex::Diagnostic> diagnostics);

// The problems of the error nodes and of the diagnostics of a parse together, as messages.
[[nodiscard]] std::vector<std::string>
validate_recovery(const nex::SyntaxTree& tree, std::span<const nex::Token> tokens,
                  std::span<const nex::Diagnostic> diagnostics, const nex::ParseStats& stats);

// A structural digest of a tree: its counts, then every node reached from items() in pre-order,
// with the kind, span, ID and children (and the list elements) of each.
[[nodiscard]] std::uint64_t digest(const nex::SyntaxTree& tree);

// A digest of diagnostics: code, severity, message, primary span and the counts of the related
// locations and of help.
[[nodiscard]] std::uint64_t diagnostics_digest(std::span<const nex::Diagnostic> diagnostics);

// ----- Helpers for a tree that a test builds by hand -----

// The span of a node, or of a name that a node holds, as the tree stores it: the two offsets. Its
// file is the tree's, which SyntaxTree::span adds.
[[nodiscard]] constexpr nex::LocalSpan range_in(std::uint32_t begin, std::uint32_t end) noexcept {
    return nex::LocalSpan{.begin = begin, .end = end};
}

// A path of the segments, each the LocalSpan of an identifier token. They are added to the tree's
// segment pool as Spans of the tree's own file. The segments are a vector, not a span: the callers
// pass braced lists, which std::span does not take in C++23.
[[nodiscard]] inline nex::Path path_of(nex::SyntaxTree& tree,
                                       const std::vector<nex::LocalSpan>& segments) {
    std::vector<nex::Span> spans;
    spans.reserve(segments.size());
    for (const nex::LocalSpan segment : segments) {
        spans.emplace_back(tree.span(segment));
    }
    return nex::Path{.segments = tree.add_list<nex::SegmentKind>(spans)};
}

}  // namespace nex_test
