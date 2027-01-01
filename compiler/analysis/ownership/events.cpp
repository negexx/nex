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
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

using flow::Instruction;
using flow::LocalId;

namespace {

[[nodiscard]] constexpr bool is_field(const flow::Projection& step) noexcept {
    return step.kind == flow::ProjectionKind::field ||
           step.kind == flow::ProjectionKind::open_field;
}

}  // namespace

bool is_payload_move(const flow::Read& read) noexcept {
    return read.access == flow::Access::move && !read.place.projections.empty() &&
           read.place.projections.back().kind == flow::ProjectionKind::payload;
}

ValueEvents::ValueEvents(const flow::Graph& graph, const std::vector<bool>& reached,
                         FieldMoves fields, std::optional<ViewTypes> views)
    : graph_{graph}, rules_{graph, fields} {
    find_fields(reached);
    last_.resize(field_slot(fields_.size()));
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
        return std::tuple{span_key(violation.at), held(violation), violation.code};
    });
    const auto repeated = std::ranges::unique(moves, [&held](const Violation& first,
                                                             const Violation& next) {
        return span_key(first.at) == span_key(next.at) && (first.code == next.code || held(next));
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
    if (const auto* test = std::get_if<flow::CaseTest>(&from.terminator);
        test != nullptr && !fields_.empty()) {
        mark_fields(graph_.get().case_subjects[test->subject].place, point, &ValueEvent::uses);
    }
}

void ValueEvents::read(const Instruction& instruction, Point point) {
    const flow::detail::Mentions mentions = flow::detail::mentions_of(instruction);
    // Init and a store to a bare local name one local, which they initialise.
    const auto* store = std::get_if<flow::Store>(&instruction.data);
    const bool whole = std::holds_alternative<flow::Init>(instruction.data) ||
                       (store != nullptr && store->place.projections.empty());
    mark_all(mentions.read, point, &ValueEvent::uses);
    if (const auto* unpack = std::get_if<flow::Unpack>(&instruction.data)) {
        read(*unpack, point);
    } else {
        mark_all(mentions.locals, point, whole ? &ValueEvent::initialises : &ValueEvent::uses);
    }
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
    if (!fields_.empty()) {
        note_fields(instruction, point);
    }
}

// An Unpack uses its source and leaves it moved, and initialises each binding (ADR 0056, row 25).
void ValueEvents::read(const flow::Unpack& unpack, Point point) {
    mark(unpack.source, point, &ValueEvent::uses);
    mark(unpack.source, point, &ValueEvent::moves);
    for (const flow::Unpacked& part : unpack.parts) {
        if (part.binding) {
            mark(*part.binding, point, &ValueEvent::initialises);
        }
    }
}

void ValueEvents::find_fields(const std::vector<bool>& reached) {
    for (std::uint32_t block = 0; block < graph_.get().blocks.size(); ++block) {
        if (!reached[block]) {
            continue;
        }
        for (const Instruction& instruction : graph_.get().blocks[block].instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read == nullptr) {
                continue;
            }
            const std::optional<MovedField> moved = rules_.field_move(*read);
            if (moved &&
                field_named_
                    .try_emplace(std::pair{moved->local.index, moved->field}, fields_.size())
                    .second) {
                fields_of_.resize(graph_.get().locals.size());
                fields_of_[moved->local.index].push_back(fields_.size());
                fields_.push_back(*moved);
            }
        }
    }
}

void ValueEvents::mark_fields(LocalId local, Point point, bool ValueEvent::* what) {
    for (const std::size_t field : fields_of_[local.index]) {
        event_in(field_slot(field), point).*what = true;
    }
}

void ValueEvents::mark_fields(const flow::Place& place, Point point, bool ValueEvent::* what) {
    const auto* local = std::get_if<LocalId>(&place.root);
    if (local == nullptr) {
        return;
    }
    if (place.projections.empty() || !is_field(place.projections.front())) {
        mark_fields(*local, point, what);
        return;
    }
    const auto named = field_named_.find({local->index, place.projections.front().name});
    if (named != field_named_.end()) {
        event_in(field_slot(named->second), point).*what = true;
    }
}

// A store to a field alone fills it again; one to a part of it needs it.
void ValueEvents::note_fields(const Instruction& instruction, Point point) {
    if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
        mark_fields(read->place, point, &ValueEvent::uses);
        if (rules_.field_move(*read)) {
            mark_fields(read->place, point, &ValueEvent::moves);
        }
    } else if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
        const std::vector<flow::Projection>& way = store->place.projections;
        const bool fills = way.empty() || (way.size() == 1 && is_field(way.front()));
        mark_fields(store->place, point, fills ? &ValueEvent::initialises : &ValueEvent::uses);
    } else if (const auto* init = std::get_if<flow::Init>(&instruction.data)) {
        mark_fields(init->local, point, &ValueEvent::initialises);
    } else if (const auto* unpack = std::get_if<flow::Unpack>(&instruction.data)) {
        for (const flow::Unpacked& part : unpack->parts) {
            if (part.binding) {
                mark_fields(*part.binding, point, &ValueEvent::initialises);
            }
        }
    } else if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
        if (const auto* local = std::get_if<LocalId>(&begin->item)) {
            mark_fields(*local, point, &ValueEvent::begins);
        }
    } else if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
        if (const auto* local = std::get_if<LocalId>(&end->item)) {
            mark_fields(*local, point, &ValueEvent::ends);
        }
    }
}

}  // namespace nex::analysis::ownership::detail
