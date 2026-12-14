// The depth guard of the parser: a count of the live calls of each recursive parsing function.
// Every such function takes one DepthGuard first, and there is one DepthSite for each. At
// kMaxDepth live calls of one site the parser reports NX0104 and stops that path, which bounds the
// nesting that the parser follows by recursion (not the tree's own height, and not the stack use
// of one level, which differs between functions).
//
// The depth of a call is the number of live calls of the same site, itself included, so a leaf
// that is parsed by a guarded function is one level. The limit is a limit of this compiler, not a
// rule of the language (docs/architecture.md#syntax-tree-and-recovery).
//
// Each recursive function of parser.cpp has one NOLINTNEXTLINE(misc-no-recursion) on the line
// before it, one DepthGuard and one DepthSite value: depth_inventory_test (slice 3, step 11)
// counts all three.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <utility>

namespace nex {

// The most live calls of one site. The call after that is too deep.
inline constexpr std::uint32_t kMaxDepth = 256;

// One value for each recursive parser function that takes a guard.
enum class DepthSite : std::ptrdiff_t {
    // parse_type: array types and type argument lists nest through it.
    type,
};

// Every DepthSite, in declaration order.
inline constexpr std::array kDepthSites{DepthSite::type};

// The live calls of each site. The parser holds one.
class DepthState {
public:
    [[nodiscard]] std::uint32_t depth(DepthSite site) const noexcept {
        return *std::next(live_.begin(), std::to_underlying(site));
    }

private:
    friend class DepthGuard;

    // The counter of a site. A site is below kDepthSites.size(), the size of the array.
    [[nodiscard]] std::uint32_t& live(DepthSite site) noexcept {
        return *std::next(live_.begin(), std::to_underlying(site));
    }

    std::array<std::uint32_t, kDepthSites.size()> live_{};
};

// Counts one live call of a site while it exists. It does not stop anything: the function that
// holds it asks too_deep() and returns early.
class DepthGuard {
public:
    DepthGuard(DepthState& state, DepthSite site) noexcept
        : live_{state.live(site)}, depth_{++live_.get()} {}

    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    DepthGuard(DepthGuard&&) = delete;
    DepthGuard& operator=(DepthGuard&&) = delete;

    ~DepthGuard() { --live_.get(); }

    // True when this call is the one past the limit.
    [[nodiscard]] bool too_deep() const noexcept { return depth_ > kMaxDepth; }

private:
    std::reference_wrapper<std::uint32_t> live_;
    std::uint32_t depth_;
};

}  // namespace nex
