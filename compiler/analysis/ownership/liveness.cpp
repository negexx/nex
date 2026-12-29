#include "analysis/ownership/liveness.hpp"

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/walk.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace nex::analysis::ownership::detail {

using flow::BlockId;

void Liveness::run(std::span<const Track> batch) {
    for (const std::uint32_t block : touched_) {
        blocks_[block] = {};
    }
    touched_.clear();
    for (std::size_t at = 0; at < batch.size(); ++at) {
        for (const Point def : batch[at].defs) {
            state_of(def.block).defines |= bit_of(at);
        }
    }
    for (std::size_t at = 0; at < batch.size(); ++at) {
        const Track& track = batch[at];
        for (const Point use : track.uses) {
            const std::span<const Point> before = in_block(track.defs, use.block);
            if (before.empty() || before.front().at >= use.at) {
                enter(use.block, bit_of(at));
            }
        }
    }
    // The last blocks first, so that a block waits for what is after it and is mostly visited
    // once. Each value crosses each edge once.
    while (!waiting_.empty()) {
        const std::uint32_t block = edges_.get().blocks[waiting_.top()].index;
        waiting_.pop();
        const std::uint64_t live = std::exchange(blocks_[block].fresh, 0);
        for (const BlockId from : edges_.get().predecessors[block]) {
            State& state = state_of(from.index);
            state.leaves |= live;
            enter(from.index, live & ~state.defines);
        }
    }
}

Liveness::State& Liveness::state_of(std::uint32_t block) {
    State& state = blocks_[block];
    if (!state.touched) {
        state.touched = true;
        touched_.push_back(block);
    }
    return state;
}

void Liveness::enter(std::uint32_t block, std::uint64_t live) {
    State& state = state_of(block);
    const std::uint64_t added = live & ~state.enters;
    if (added == 0) {
        return;
    }
    if (state.fresh == 0) {
        waiting_.push(edges_.get().order[block]);
    }
    state.enters |= added;
    state.fresh |= added;
}

}  // namespace nex::analysis::ownership::detail
