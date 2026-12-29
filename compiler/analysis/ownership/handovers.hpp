// Which values that are handed over hold a view of what ends first. Internal to nex_analysis.
#pragma once

#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/roots.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nex::analysis::ownership::detail {

// What Holders::outlived gives, of holders and handovers that are not empty, with the holder of
// each handover.
[[nodiscard]] std::vector<Outlived>
spread_owners(const HolderGraph& nodes, const Roots& roots, std::span<const Handover> handovers,
              std::span<const std::optional<std::uint32_t>> handed);

}  // namespace nex::analysis::ownership::detail
