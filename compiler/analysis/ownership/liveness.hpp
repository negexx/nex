// Where each of up to kBatch values is live, block by block. Internal to nex_analysis.
#pragma once

#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/walk.hpp"

#include <cstdint>
#include <functional>
#include <queue>
#include <span>
#include <vector>

namespace nex::analysis::ownership::detail {

// ----- Where a value is live -----

// The blocks that each of up to kBatch values is live into and out of. The state is kept from
// batch to batch, and only what a batch wrote is cleared. Each value has one bit.
class Liveness {
public:
    explicit Liveness(const Edges& edges) : edges_{edges}, blocks_(edges.successors.size()) {}

    void run(std::span<const Track> batch);

    [[nodiscard]] std::uint64_t entering(std::uint32_t block) const {
        return blocks_[block].enters;
    }

    [[nodiscard]] std::uint64_t leaving(std::uint32_t block) const { return blocks_[block].leaves; }

    // The blocks where some value of the batch is used, made or live.
    [[nodiscard]] std::span<const std::uint32_t> touched() const noexcept { return touched_; }

private:
    struct State {
        std::uint64_t defines{};
        std::uint64_t enters{};
        std::uint64_t leaves{};
        std::uint64_t fresh{};  // of what enters, what is not spread yet
        bool touched{};
    };

    [[nodiscard]] State& state_of(std::uint32_t block);
    void enter(std::uint32_t block, std::uint64_t live);

    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;  // by BlockId
    std::vector<std::uint32_t> touched_;
    std::priority_queue<std::uint32_t> waiting_;
};

}  // namespace nex::analysis::ownership::detail
