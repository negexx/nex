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
};

// Every DepthSite, in declaration order.
inline constexpr std::array kDepthSites{DepthSite::type, DepthSite::expression, DepthSite::prefix,
                                        DepthSite::block};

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
