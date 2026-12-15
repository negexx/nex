// A test-only generator of valid Nex programs, derived from the grammar of
// docs/language/reference.md (slice 3, step 9). The generator is seeded: the same seed gives the
// same program on every standard library, because its random numbers come from std::mt19937_64
// reduced by remainder (a standard distribution is not specified to the bit).
//
// How it works. The grammar is the table of derivations in program_generator.cpp: each rule is
// written from the productions of the reference and expands one nonterminal into tokens and other
// nonterminals. An explicit stack holds what is still to be expanded, so the generator has no
// recursion. The text is made by an emitter that decides the white space, the comments and the
// line breaks, within the newline rules of the reference: a line break only where the grammar
// takes an NL, after a continuation token, or inside ( or [.
//
// The bounds. One item (a declaration, with everything in it) is derived from about
// kMaxNodesPerItem node-creating expansions, plus the finishing expansions: past the budget the
// derivation takes only the smallest alternative of each rule, so the item ends, and those few
// expansions come after the 200. The test allows a quarter more (250); the largest item of its
// 2,000 programs uses 214. A recursive nonterminal (an expression, a type, a
// pattern, a block) opens at most kMaxDepth levels inside the item; the item itself is level 0.
// A program has 1 to kMaxItemsPerProgram items (six weights, so the small counts are the more
// common ones).
//
// Every use of a production is counted in a Coverage, by the production's enumerator, so a test
// can require that each production of the grammar appears in the generated programs. The one
// production that no valid program holds is reserved_word: a reserved word outside a comment or a
// string is an error.
#pragma once

#include "grammar_productions.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace nex_test {

inline constexpr std::size_t kMaxNodesPerItem = 200;
inline constexpr unsigned kMaxDepth = 6;
inline constexpr std::size_t kMaxItemsPerProgram = 6;

// How many times each production was used, at the index of its enumerator.
struct Coverage {
    std::array<std::uint64_t, kProductionCount> uses{};
};

struct GeneratedProgram {
    std::string text;
    std::uint64_t seed;
    std::size_t items;
    // The deepest level a recursive nonterminal opened, and the most node-creating expansions that
    // one item used: the two bounds of the header, as the generator kept them.
    unsigned max_depth;
    std::size_t max_spend;
};

// The program of a seed. Its uses of the productions are added to the coverage.
[[nodiscard]] GeneratedProgram generate_program(std::uint64_t seed, Coverage& coverage);

// Whether a valid program can hold the production.
[[nodiscard]] constexpr bool valid_programs_hold(Production production) noexcept {
    return production != Production::reserved_word;
}

}  // namespace nex_test
