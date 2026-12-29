// The order in which holders spread what they have along the edges between them. Internal to
// nex_analysis.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

// ----- The order of a spread -----

// What holders have to spread goes along edges, a batch of bits at a time. Taken in this order,
// each holder before those that it leads to, cycles apart, what comes to a holder has mostly
// gathered there before it goes on. Were the last to wait taken first, each bit of a batch would go
// round a cycle on its own.
class SpreadOrder {
public:
    // Of no holder, until one of holders is assigned.
    SpreadOrder() = default;

    // Of the holders that a walk from the roots reaches, a root being one that root() takes.
    // next(holder, visit) calls visit with each holder that the holder leads to.
    SpreadOrder(std::size_t count, const auto& root, const auto& next) : rank_(count) {
        std::vector<bool> seen(count);
        // A holder that is waiting, and whether what it leads to is done.
        std::vector<std::pair<std::uint32_t, bool>> walk;
        const auto visit = [&seen, &walk](std::uint32_t holder) {
            if (!seen[holder]) {
                walk.emplace_back(holder, false);
            }
        };
        for (std::uint32_t at = 0; at < count; ++at) {
            if (!root(at)) {
                continue;
            }
            visit(at);
            while (!walk.empty()) {
                const auto [holder, done] = walk.back();
                walk.pop_back();
                if (done) {
                    order_.push_back(holder);
                } else if (!seen[holder]) {
                    seen[holder] = true;
                    walk.emplace_back(holder, true);
                    next(holder, visit);
                }
            }
        }
        std::ranges::reverse(order_);
        for (std::uint32_t rank = 0; rank < order_.size(); ++rank) {
            rank_[order_[rank]] = rank;
        }
    }

    // Adds a holder that the walk reached, which does not wait already.
    void push(std::uint32_t holder) { waiting_.push(rank_[holder]); }

    [[nodiscard]] bool empty() const noexcept { return waiting_.empty(); }

    // Takes the first of those that wait.
    [[nodiscard]] std::uint32_t pop() {
        const std::uint32_t holder = order_[waiting_.top()];
        waiting_.pop();
        return holder;
    }

private:
    std::vector<std::uint32_t> order_;  // the holders, by rank
    std::vector<std::uint32_t> rank_;   // by holder: its place in order_
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> waiting_;
};

}  // namespace nex::analysis::ownership::detail
