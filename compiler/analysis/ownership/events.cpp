#include "analysis/ownership/events.hpp"

#include "analysis/codes.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

using flow::Instruction;
using flow::LocalId;

bool is_payload_move(const flow::Read& read) noexcept {
    return read.access == flow::Access::move && !read.place.projections.empty() &&
           read.place.projections.back().kind == flow::ProjectionKind::payload;
}

ValueEvents::ValueEvents(const flow::Graph& graph, const std::vector<bool>& reached,
                         std::optional<ViewTypes> views)
    : graph_{graph}, rules_{graph}, last_(graph.locals.size() + graph.temps.size()) {
    for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
        if (reached[block]) {
            read(block);
        }
    }
    events_ = {last_.size(), found_};
    if (views) {
        std::ranges::move(held_views(graph, *views, reached), std::back_inserter(rejected_));
    }
}

std::vector<Violation> ValueEvents::rejected() const {
    const auto held = [](const Violation& violation) {
        return violation.code == analysis::detail::kHeldView;
    };
    std::vector<Violation> moves = rejected_;
    std::ranges::stable_sort(moves, {}, [&held](const Violation& violation) {
        return std::tuple{violation.at.begin, violation.at.end, held(violation), violation.code};
    });
    const auto repeated =
        std::ranges::unique(moves, [&held](const Violation& first, const Violation& next) {
            return first.at.begin == next.at.begin && first.at.end == next.at.end &&
                   (first.code == next.code || held(next));
        });
    moves.erase(repeated.begin(), repeated.end());
    return moves;
}

ValueEvent& ValueEvents::event_in(std::size_t slot, Point point) {
    std::size_t& last = last_[slot];
    if (last == 0 || found_[last - 1].second.point != point) {
        found_.emplace_back(static_cast<std::uint32_t>(slot), ValueEvent{.point = point});
        last = found_.size();
    }
    return found_[last - 1].second;
}

void ValueEvents::read(std::uint32_t block) {
    const flow::Block& from = graph_.get().blocks[block];
    Point point{.block = block, .at = 0};
    for (const Instruction& instruction : from.instructions) {
        read(instruction, point);
        ++point.at;
    }
    const flow::detail::Mentions mentions =
        flow::detail::mentions_of(graph_.get(), from.terminator);
    mark_all(mentions.read, point, &ValueEvent::uses);
    mark_all(mentions.locals, point, &ValueEvent::uses);
}

void ValueEvents::read(const Instruction& instruction, Point point) {
    const flow::detail::Mentions mentions = flow::detail::mentions_of(instruction);
    // Init and a store to a bare local name one local, which they initialise.
    const auto* store = std::get_if<flow::Store>(&instruction.data);
    const bool whole = std::holds_alternative<flow::Init>(instruction.data) ||
                       (store != nullptr && store->place.projections.empty());
    mark_all(mentions.read, point, &ValueEvent::uses);
    mark_all(mentions.locals, point, whole ? &ValueEvent::initialises : &ValueEvent::uses);
    consumed_.clear();
    flow::consumed_into(instruction, consumed_);
    mark_all(consumed_, point, &ValueEvent::moves);
    if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
        const bool bare = read->access == flow::Access::move && read->place.projections.empty() &&
                          std::holds_alternative<LocalId>(read->place.root);
        if (std::optional<Violation> broken = rules_.rejected(*read, instruction.span)) {
            rejected_.push_back(std::move(*broken));
        } else if (bare || is_payload_move(*read)) {
            mark_item(read->place.root, point, &ValueEvent::moves);
        }
    }
    if (mentions.defined) {
        mark(*mentions.defined, point, &ValueEvent::initialises);
    }
    if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
        mark_item(begin->item, point, &ValueEvent::begins);
    }
    if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
        mark_item(end->item, point, &ValueEvent::ends);
    }
}

}  // namespace nex::analysis::ownership::detail
