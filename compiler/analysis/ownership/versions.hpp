// The holders of a graph as one walk down the dominator tree makes them, with the versions of the
// bindings. Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/compact_optional.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

struct Versions {
    HolderGraph nodes;
    std::vector<CompactOptional<std::uint32_t>> of_temp;  // by TempId: its holder
    // Of each argument that its call may store: the holder of what is stored, by TempId.
    std::vector<std::pair<flow::TempId, std::uint32_t>> of_stored;
    LocalTracks tracks;
    // By LocalId: the version that a parameter starts with, if it may hold views.
    std::vector<std::optional<std::uint32_t>> given;
};

// The arguments must outlive the call only.
[[nodiscard]] Versions versions_of(const flow::Graph& graph, const Roots& roots,
                                   const Edges& edges);

}  // namespace nex::analysis::ownership::detail
