// The depth guard of the parser: one counter, shared by every recursive parsing function.
//
// The convention, written once; cpp-style.md, architecture.md and the parser point here:
//   - A function takes a DepthGuard, and names a DepthSite, where a level of nesting opens. Not
//     every recursive function does: misc-no-recursion reports each function of a recursive cycle,
//     so each carries the suppression line, but a function in a cycle may take no guard of its
//     own. What is required is that every cycle contains at least one guarded function.
//   - The depth of a position is the number of live guards of any site, its own included. The
//     leaf of a nest is a level too: a function that parses a leaf takes its guard like any other.
//   - The limit is kMaxDepth: 256 live guards are fine, and the 257th is too deep. It reports
//     NX0104 once, at its first token, and the parse stops there, so there is no cascade.
//   - The counter does not tell sites apart. A DepthSite only names the guard of a function, for
//     the tests and the inventory: depth_inventory_test checks that every suppression of
//     the parser has a row of kSuppressedFunctions and the other way round, that every DepthSite
//     has a guard and every guard names one, that a function that holds a guard holds one of the
//     site of its row (parse_unary, with its prefix guard, is the one exception), that the site of
//     every row is the site of a guard held in its cycle, and that no cycle is without a guard.
//
// This bounds the number of guarded frames on the stack at once, whichever functions they are in,
// not the tree's own height and not the stack use of one frame, which differs between functions.
// The limit is a limit of this compiler, not a rule of the language.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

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

// The enumerators count from zero with no gaps, so the last one plus one is their number. An
// enumerator inserted before `pattern` with no row in kDepthSites does not compile. One added
// after `pattern` is not caught here (`pattern` is then not the last): this line is then edited
// with it, and depth_inventory_test compares the enumerators of this file, read as text, with
// kDepthSites.
static_assert(kDepthSites.size() == static_cast<std::size_t>(DepthSite::pattern) + 1U,
              "every DepthSite is listed in kDepthSites, and `pattern` is the last one");

// The functions of the parser that carry the misc-no-recursion suppression, and the guard that
// bounds the cycle each is in. The cycles close at blocks: an expression can hold a block (a catch
// handler, a match arm), a block holds statements, and a statement holds expressions, types and
// blocks.
//   type site      parse_type, finish_array_type, parse_annotation. A type in an annotation of a
//                  statement is in the cycle through the block of the statement.
//   expression     parse_expression, parse_binary, parse_catch_head, parse_block_expression,
//                  parse_unary, parse_postfix, parse_suffix, parse_call, parse_index,
//                  parse_subscript, parse_bound, parse_primary, parse_path_or_struct_literal,
//                  parse_struct_literal, parse_paren, parse_array_literal, parse_match, parse_arm.
//                  Every cycle that runs through an expression passes parse_expression, the one
//                  guarded function of the expression levels, or parse_unary, which takes the
//                  prefix guard after a prefix operator.
//   block site     parse_block, parse_block_step, parse_statement, parse_binding,
//                  parse_const_statement,
//                  parse_const_binding, parse_discard, parse_return, parse_throw,
//                  parse_comptime_condition, parse_expression_statement, parse_if, parse_if_part,
//                  parse_else_block, parse_for. Every cycle of statements passes parse_block.
//   pattern site   parse_pattern, parse_case_pattern, parse_pattern_payload. A pattern holds only
//                  patterns (parse_pattern calls no function of an expression), so its cycle is
//                  its own, bounded by parse_pattern's guard.
// A chain of "else if", the arms of a match, the operators of a chain and the suffixes of a
// postfix expression are loops and open no level. The blocks, expressions and patterns that they
// hold do.
//
// The same list as data, so that a test can compare it with the suppression lines of the parser.
// bounded_by is the site of the guard that bounds the cycle of the function. It is verified for a
// function that holds a guard, and for the others it is verified only to be the site of some guard
// held in their cycle: which guard bounds a given path is for the reader.
struct SuppressedFunction {
    std::string_view name;
    DepthSite bounded_by;
};

inline constexpr std::array kSuppressedFunctions{
    SuppressedFunction{.name = "parse_type", .bounded_by = DepthSite::type},
    SuppressedFunction{.name = "finish_array_type", .bounded_by = DepthSite::type},
    SuppressedFunction{.name = "parse_annotation", .bounded_by = DepthSite::type},
    SuppressedFunction{.name = "parse_expression", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_binary", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_catch_head", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_block_expression", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_unary", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_postfix", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_suffix", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_call", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_index", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_subscript", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_bound", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_primary", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_path_or_struct_literal", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_struct_literal", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_paren", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_array_literal", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_match", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_arm", .bounded_by = DepthSite::expression},
    SuppressedFunction{.name = "parse_block", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_block_step", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_statement", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_binding", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_const_statement", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_const_binding", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_discard", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_return", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_throw", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_comptime_condition", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_expression_statement", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_if", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_if_part", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_else_block", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_for", .bounded_by = DepthSite::block},
    SuppressedFunction{.name = "parse_pattern", .bounded_by = DepthSite::pattern},
    SuppressedFunction{.name = "parse_case_pattern", .bounded_by = DepthSite::pattern},
    SuppressedFunction{.name = "parse_pattern_payload", .bounded_by = DepthSite::pattern},
};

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
