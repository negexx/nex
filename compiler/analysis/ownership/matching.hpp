// Which accesses a live view of a named holder blocks. Internal to nex_analysis.
#pragma once

#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/compact_optional.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nex::analysis::ownership::detail {

// What Holders::live_at gives, of holders and accesses that are not empty.
[[nodiscard]] std::vector<LiveView>
match_views(const HolderGraph& nodes, std::span<const CompactOptional<std::uint32_t>> of_temp,
            const Roots& roots, const Edges& edges, std::span<const Access> accesses,
            std::optional<PathId> overlapping);

}  // namespace nex::analysis::ownership::detail
