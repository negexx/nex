// Checks of a syntax tree and of its diagnostics, and the structural digest of a tree (slice 3,
// step 4b). They are test support and have no contract.
//
// validate_syntax reads the tree through the public accessors only (items(), the per-category
// accessors, list(), contains(), file(), the node counts and mark()) and returns one message per
// problem, empty when the tree is valid. A message names the node kind, its index and the offset
// of the problem, so a test can tell the faults apart. The rules are:
//   - every span names the tree's file and lies inside the text, and begins no later than it ends;
//   - every begin and end lies on a token boundary (a begin or end of a token), except one byte
//     into a >= token that the parser split: that offset may end a node only when a type with type
//     arguments ends there (the closing > of its list), and may begin only an error node;
//   - children lie inside their parent, and siblings are in source order and disjoint;
//   - an error node covers at least one byte, its skipped range;
//   - every node reachable from items() is reached exactly once, and the arenas hold no other node;
//   - every list lies inside its pool, no two nodes share an element, and every element of every
//     pool is named by a node.
//
// validate_diagnostics checks that each span of a diagnostic and of its related locations lies in
// the text on a token boundary, one byte into a split >=, or inside a malformed token (the lexer
// points at a backslash or at a lead byte inside one). The ill-formed UTF-8 diagnostic is the one
// exception: it is one non-ASCII byte, wherever the lexer found it, comments included.
//
// digest and diagnostics_digest are a 64-bit rolling hash (FNV-1a) of the kind, span, ID and child
// order of every node, reached in the same order as validate_syntax, and of the diagnostics. They
// are stable for a tree that a test builds in the same way.
//
// Everything here walks with an explicit stack and uses no recursion, so a 255-level nesting and a
// 10,000-item file are the same work as a flat file.
#pragma once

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
// parsed from and tokens are the tokens of that source (the lexer's, in order, ending with eof).
[[nodiscard]] std::vector<std::string> validate_syntax(const nex::SyntaxTree& tree,
                                                       std::string_view text,
                                                       std::span<const nex::Token> tokens);

// The problems of the spans of diagnostics, as messages. Empty means every span is valid.
[[nodiscard]] std::vector<std::string>
validate_diagnostics(std::string_view text, std::span<const nex::Token> tokens,
                     std::span<const nex::Diagnostic> diagnostics);

// A structural digest of a tree: its counts, then every node reached from items() in pre-order,
// with the kind, span, ID and children (and the list elements) of each.
[[nodiscard]] std::uint64_t digest(const nex::SyntaxTree& tree);

// A digest of diagnostics: code, severity, message, primary span and the counts of the related
// locations and of help.
[[nodiscard]] std::uint64_t diagnostics_digest(std::span<const nex::Diagnostic> diagnostics);

}  // namespace nex_test
