// Where holders are used next, for 64 starts at a time. Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/walk.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace nex::analysis::ownership::detail {

// ----- Where a holder is used next -----

// From where the next use of a track is wanted.
struct Start {
    Point from;
    Track track;
};

// Walks forward from up to kBatch starts at a time, each of them up to the first use or new value
// on each way. The state is kept from batch to batch, as that of Liveness is.
class NextUses {
public:
    NextUses(const flow::Graph& graph, const Edges& edges)
        : graph_{graph}, edges_{edges}, blocks_(edges.successors.size()) {}

    // The first use in the source for each, as the point of its instruction. The starts of one
    // track are beside one another.
    [[nodiscard]] std::vector<std::optional<Point>> run(std::span<const Start> batch);

private:
    struct State {
        std::uint64_t entered{};
        std::uint64_t fresh{};  // of what entered and goes on, what is not spread yet
        std::uint64_t stops{};  // it is used or made there
        bool touched{};
    };

    struct Group {
        Track track;
        std::uint64_t starts{};
    };

    struct Next {
        Point use;
        std::uint64_t starts{};
    };

    [[nodiscard]] static std::vector<Group> groups_of(std::span<const Start> batch);
    [[nodiscard]] State& state_of(std::uint32_t block);
    void leave(std::uint32_t block, std::uint64_t starts);
    [[nodiscard]] static bool has_def_after(Track track, Point from);

    // The next use in the block, with no new value before it.
    [[nodiscard]] static std::optional<Point> first_use(Track track, Point from);

    // The first use of each block that the starts of the group enter.
    void note_entered(const Group& group, std::vector<Next>& found) const;

    [[nodiscard]] std::vector<std::optional<Point>> first_of(std::vector<Next> found,
                                                             std::size_t count) const;

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;  // by BlockId
    std::vector<std::uint32_t> touched_;
    std::vector<std::uint32_t> waiting_;
};

}  // namespace nex::analysis::ownership::detail
