// The depth guard of the parser: one counter, shared by every recursive parsing function.
//
// The convention, written once (docs/architecture.md#syntax-tree-and-recovery repeats it):
//   - Every recursive function takes one DepthGuard first, at the point where a level of nesting
//     opens, and names its own DepthSite.
//   - The depth of a position is the number of live guards of any site, its own included. The
//     leaf of a nest is a level too: a function that parses a leaf takes its guard like any other.
//   - The limit is kMaxDepth: 256 live guards are fine, and the 257th is too deep. It reports
//     NX0104 once, at its first token, and the parse stops there, so there is no cascade.
//   - The counter does not tell sites apart. A DepthSite only names the guard of a function, for
//     the tests and the inventory: depth_inventory_test (slice 3, step 11) counts the
//     misc-no-recursion suppression lines of parser.cpp, its DepthGuard constructions and the
//     DepthSite values, and requires the three to be equal.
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
};

// Every DepthSite, in declaration order.
inline constexpr std::array kDepthSites{DepthSite::type};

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
