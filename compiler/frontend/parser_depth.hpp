// The depth guard of the parser: one counter, shared by every recursive parsing function.
//
// The convention, written once; cpp-style.md, architecture.md and parser.cpp point here:
//   - A function takes a DepthGuard, and names a DepthSite, where a level of nesting opens. Not
//     every recursive function does: misc-no-recursion reports each function of a recursive cycle,
//     so each carries the suppression line, but a function in a cycle may take no guard of its
//     own. What is required is that every cycle contains at least one guarded function.
//   - The depth of a position is the number of live guards of any site, its own included. The
//     leaf of a nest is a level too: a function that parses a leaf takes its guard like any other.
//   - The limit is kMaxDepth: 256 live guards are fine, and the 257th is too deep. It reports
//     NX0104 once, at its first token, and the parse stops there, so there is no cascade.
//   - The counter does not tell sites apart. A DepthSite only names the guard of a function, for
//     the tests and the inventory: depth_inventory_test (slice 3, step 11) checks that the
//     DepthGuard constructions of parser.cpp use the DepthSite values, and lists each suppressed
//     function with the guard that bounds its cycle.
//
// This bounds the number of guarded frames on the stack at once, whichever functions they are in,
// not the tree's own height and not the stack use of one frame, which differs between functions.
// The limit is a limit of this compiler, not a rule of the language.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace nex {

// The most live guards. The one after that is too deep.
inline constexpr std::uint32_t kMaxDepth = 256;

// One value for each recursive parser function that takes a guard.
enum class DepthSite : std::ptrdiff_t {
    // parse_type: array types and type argument lists nest through it.
    type,
    // parse_expression: every expression that sits inside another construct goes through it, so
    // parentheses, call arguments, subscript bounds and array and struct literal elements each
    // open a level here. The leaf of a nest is such an expression. A binary or catch chain is a
    // loop and opens none.
    expression,
    // parse_unary, after a prefix operator: the operand of "-" and "!" is one level deeper.
    prefix,
    // parse_block: a block opens a level, and so does a block in a block (a statement that is a
    // block). The body of a function and of a test are blocks, so they are levels too.
    block,
    // parse_pattern: a pattern nested in the payload of a case pattern is one level deeper, and the
    // leaf of the nest is a level too.
    pattern,
};

// Every DepthSite, in declaration order.
inline constexpr std::array kDepthSites{DepthSite::type, DepthSite::expression, DepthSite::prefix,
                                        DepthSite::block, DepthSite::pattern};

// The functions of parser.cpp that carry the misc-no-recursion suppression, and the guard that
// bounds each cycle (the inventory test of step 11 reads this list against the source). The cycles
// close at blocks: an expression can hold a block (a catch handler, a match arm), a block holds
// statements, and a statement holds expressions, types and blocks.
//   type site      parse_type, finish_array_type, parse_annotation. A type in an annotation of a
//                  statement is in the cycle through the block of the statement.
//   expression     parse_expression, parse_binary, parse_unary, parse_postfix, parse_suffix,
//                  parse_call, parse_index, parse_subscript, parse_bound, parse_primary,
//                  parse_path_or_struct_literal, parse_struct_literal, parse_paren,
//                  parse_array_literal, parse_catch_head, parse_block_expression, parse_match,
//                  parse_arm. Every cycle that runs through an expression passes parse_expression
//                  (the one guarded function of the expression levels), or parse_unary after a
//                  prefix operator.
//   prefix site    parse_unary after a prefix operator.
//   block site     parse_block, parse_statement, parse_binding, parse_const_statement,
//                  parse_const_binding, parse_discard, parse_return, parse_throw,
//                  parse_comptime_condition, parse_expression_statement, parse_if, parse_if_part,
//                  parse_else_block, parse_for. Every cycle of statements passes parse_block.
//   pattern site   parse_pattern, parse_case_pattern, parse_pattern_payload. A pattern is a cycle
//                  of its own, bounded by its guard; a pattern is also in the expression cycle
//                  through parse_arm, which the expression guard bounds.
// A chain of "else if", the arms of a match, the operators of a chain and the suffixes of a
// postfix expression are loops and open no level. The blocks, expressions and patterns that they
// hold do.

// The live guards. The parser holds one.
class DepthState {
private:
    friend class DepthGuard;

    std::uint32_t live_{};
};

// Counts one level while it exists. It stops nothing: the function that holds it asks too_deep()
// and returns early.
class DepthGuard {
public:
    // The site names the function that takes the guard. The counter ignores it.
    DepthGuard(DepthState& state, DepthSite /*site*/) noexcept
        : live_{state.live_}, depth_{++live_.get()} {}

    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    DepthGuard(DepthGuard&&) = delete;
    DepthGuard& operator=(DepthGuard&&) = delete;

    ~DepthGuard() { --live_.get(); }

    // True when this guard is the one past the limit.
    [[nodiscard]] bool too_deep() const noexcept { return depth_ > kMaxDepth; }

private:
    std::reference_wrapper<std::uint32_t> live_;
    std::uint32_t depth_;
};

}  // namespace nex
