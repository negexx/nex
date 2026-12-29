#include "analysis/ownership/next_uses.hpp"

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/walk.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::BlockId;

// Whether they are the lists of one holder or local, or both empty.
[[nodiscard]] bool is_same(const Track& a, const Track& b) noexcept {
    return a.uses.data() == b.uses.data() && a.uses.size() == b.uses.size() &&
           a.defs.data() == b.defs.data() && a.defs.size() == b.defs.size();
}

}  // namespace

std::vector<std::optional<Point>> NextUses::run(std::span<const Start> batch) {
    for (const std::uint32_t block : touched_) {
        blocks_[block] = {};
    }
    touched_.clear();
    const std::vector<Group> groups = groups_of(batch);
    for (const Group& group : groups) {
        for (const std::span<const Point> points : {group.track.uses, group.track.defs}) {
            for (const Point point : points) {
                state_of(point.block).stops |= group.starts;
            }
        }
    }
    std::vector<Next> found;
    for (std::size_t at = 0; at < batch.size(); ++at) {
        const auto& [from, track] = batch[at];
        const std::optional<Point> use = first_use(track, from);
        if (use) {
            found.push_back({.use = *use, .starts = bit_of(at)});
        } else if (!has_def_after(track, from)) {
            leave(from.block, bit_of(at));
        }
    }
    while (!waiting_.empty()) {
        const std::uint32_t block = waiting_.back();
        waiting_.pop_back();
        leave(block, std::exchange(blocks_[block].fresh, 0));
    }
    for (const Group& group : groups) {
        note_entered(group, found);
    }
    return first_of(std::move(found), batch.size());
}

std::vector<NextUses::Group> NextUses::groups_of(std::span<const Start> batch) {
    std::vector<Group> groups;
    for (std::size_t at = 0; at < batch.size(); ++at) {
        const Track track = batch[at].track;
        if (groups.empty() || !is_same(groups.back().track, track)) {
            groups.push_back({.track = track});
        }
        groups.back().starts |= bit_of(at);
    }
    return groups;
}

NextUses::State& NextUses::state_of(std::uint32_t block) {
    State& state = blocks_[block];
    if (!state.touched) {
        state.touched = true;
        touched_.push_back(block);
    }
    return state;
}

void NextUses::leave(std::uint32_t block, std::uint64_t starts) {
    for (const BlockId next : edges_.get().successors[block]) {
        State& state = state_of(next.index);
        const std::uint64_t added = starts & ~state.entered;
        state.entered |= added;
        const std::uint64_t onward = added & ~state.stops;
        if (onward != 0 && state.fresh == 0) {
            waiting_.push_back(next.index);
        }
        state.fresh |= onward;
    }
}

bool NextUses::has_def_after(Track track, Point from) {
    const std::span<const Point> defs = in_block(track.defs, from.block);
    return !defs.empty() && defs.back().at > from.at;
}

std::optional<Point> NextUses::first_use(Track track, Point from) {
    const std::span<const Point> uses = in_block(track.uses, from.block);
    const std::span<const Point> defs = in_block(track.defs, from.block);
    const auto use = std::ranges::upper_bound(uses, from.at, {}, &Point::at);
    const auto def = std::ranges::upper_bound(defs, from.at, {}, &Point::at);
    if (use == uses.end() || (def != defs.end() && def->at < use->at)) {
        return std::nullopt;
    }
    return *use;
}

void NextUses::note_entered(const Group& group, std::vector<Next>& found) const {
    std::optional<std::uint32_t> last;
    for (const Point use : group.track.uses) {
        if (last == use.block) {
            continue;
        }
        last = use.block;
        const std::uint64_t entered = blocks_[use.block].entered & group.starts;
        if (entered == 0) {
            continue;
        }
        if (const std::optional<Point> first =
                first_use(group.track, {.block = use.block, .at = 0})) {
            found.push_back({.use = *first, .starts = entered});
        }
    }
}

std::vector<std::optional<Point>> NextUses::first_of(std::vector<Next> found,
                                                     std::size_t count) const {
    for (Next& next : found) {
        --next.use.at;  // that of the instruction
    }
    std::ranges::sort(found, {},
                      [this](const Next& next) { return source_order(graph_, next.use); });
    std::vector<std::optional<Point>> first(count);
    std::uint64_t left = ~std::uint64_t{0};
    for (const Next& next : found) {
        std::uint64_t starts = next.starts & left;
        left &= ~starts;
        while (starts != 0) {
            first[static_cast<std::size_t>(std::countr_zero(starts))] = next.use;
            starts &= starts - 1;
        }
    }
    return first;
}

}  // namespace nex::analysis::ownership::detail
