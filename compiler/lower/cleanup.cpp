// The drops of a body and the stores that replace a value (reference, Cleanup order). What is
// dropped, where and in which order is the cleanup plan. A value that is held on some paths only
// has a flag, a bool slot that is true while the value is held.
#include "analysis/ownership/cleanup.hpp"

#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/events.hpp"
#include "analysis/ownership/places.hpp"
#include "frontend/syntax.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

using analysis::ownership::Held;
using analysis::ownership::PlannedDrop;

[[nodiscard]] ir::Place at_slot(ir::SlotId slot) { return {.root = slot, .steps = {}}; }

// Whether the item is a parameter that holds its value from where its storage begins.
[[nodiscard]] bool is_taken(const flow::Graph& graph, const flow::Item& item) {
    const auto* local = std::get_if<flow::LocalId>(&item);
    return local != nullptr && graph.locals[local->index].mode == AccessMode::take;
}

}  // namespace

// The events are those that the plan was made from, so a flag says what the plan reckons with.
void Lowerer::plan_drops(const flow::Graph& graph) {
    const analysis::ownership::detail::FieldMoves fields =
        analysis::ownership::detail::field_moves_of(analysis_);
    plan_ = analysis::ownership::plan_cleanup(graph, cleanup_types_, fields);
    flags_.clear();
    flag_changes_.clear();
    if (plan_.flagged().empty()) {
        return;
    }
    const analysis::ownership::detail::ValueEvents events{graph, flow::reachable(graph), fields,
                                                          std::nullopt};
    for (const flow::Item& item : plan_.flagged()) {
        flags_.emplace(item, new_slot(module_.types.of(ir::TypeKind::boolean)));
        const auto* temp = std::get_if<flow::TempId>(&item);
        const std::size_t row = temp != nullptr ? graph.locals.size() + temp->index
                                                : std::get<flow::LocalId>(item).index;
        for (const auto& event : events.all()[row]) {
            const bool held = event.initialises || (event.begins && is_taken(graph, item));
            if (held || event.moves || event.begins) {
                flag_changes_[{event.point.block, event.point.at}].emplace_back(item, held);
            }
        }
    }
    block_ = {.index = 0};
    span_ = graph.span;
    for (const flow::Item& item : plan_.flagged()) {
        set_flag(item, false);
    }
}

void Lowerer::set_flag(flow::Item item, bool held) {
    if (const auto flag = flags_.find(item); flag != flags_.end()) {
        emit(ir::Const{.dst = flag->second, .value = held});
    }
}

void Lowerer::update_flags(Point point) {
    if (const auto changes = flag_changes_.find({point.block, point.at});
        changes != flag_changes_.end()) {
        for (const auto& [item, held] : changes->second) {
            set_flag(item, held);
        }
    }
}

void Lowerer::drop(const PlannedDrop& planned, ir::Place place) {
    if (planned.held == Held::empty) {
        return;
    }
    if (planned.held == Held::held) {
        emit(ir::Drop{std::move(place)});
        set_flag(planned.item, false);
        return;
    }
    const ir::BlockId holds = new_block();
    const ir::BlockId after = new_block();
    end_block(
        ir::Branch{.condition = flags_.at(planned.item), .on_true = holds, .on_false = after});
    block_ = holds;
    emit(ir::Drop{std::move(place)});
    set_flag(planned.item, false);
    end_block(ir::Jump{.target = after});
    block_ = after;
}

void Lowerer::emit_drops(Point point) {
    for (const PlannedDrop& planned : plan_.before(point)) {
        const auto* local = std::get_if<flow::LocalId>(&planned.item);
        if (local == nullptr) {
            drop(planned, at_slot(slot_of(std::get<flow::TempId>(planned.item))));
        } else if (const std::optional<ir::SlotId> slot = locals_[local->index]) {
            drop(planned, at_slot(*slot));
        } else {
            fault(std::format("{} drops a local of void", body_.name));
        }
    }
}

// The new value is complete in its temporary before the old one is dropped. What a part holds, or
// what a loan leads to, is always held.
void Lowerer::store(const flow::Store& store, Point point) {
    if (is_void(store.value)) {
        return;
    }
    ir::Place target = place(store.place);
    const auto* local = std::get_if<flow::LocalId>(&store.place.root);
    if (local != nullptr && store.place.projections.empty()) {
        drop({.item = *local, .held = plan_.old_value(point)}, target);
    } else if (cleanup_types_.needs(graph_->temps[store.value.index].type)) {
        emit(ir::Drop{target});
    }
    put(std::move(target), store.value);
}

}  // namespace nex::lower::detail
