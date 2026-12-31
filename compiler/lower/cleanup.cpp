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
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

using analysis::ownership::Flagged;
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
    analysis::ownership::detail::FieldMoves fields =
        analysis::ownership::detail::field_moves_of(analysis_);
    fields.tracked = fields.tracked || track_field_moves_;
    plan_ = analysis::ownership::plan_cleanup(graph, cleanup_types_, fields);
    flags_.clear();
    flag_changes_.clear();
    if (plan_.flagged().empty()) {
        return;
    }
    const analysis::ownership::detail::ValueEvents events{graph, flow::reachable(graph), fields,
                                                          std::nullopt};
    const std::size_t first_field = graph.locals.size() + graph.temps.size();
    const auto row_of = [&](const Flagged& of) -> std::size_t {
        if (const auto* temp = std::get_if<flow::TempId>(&of.item)) {
            return graph.locals.size() + temp->index;
        }
        const auto local = std::get<flow::LocalId>(of.item);
        if (!of.field) {
            return local.index;
        }
        const std::string_view name = names::symbol(resolution_.get(), *of.field).name;
        const auto found = std::ranges::find_if(events.fields(), [&](const auto& field) {
            return field.local == local && field.field == name;
        });
        return first_field + static_cast<std::size_t>(found - events.fields().begin());
    };
    for (const Flagged& of : plan_.flagged()) {
        flags_.emplace(of, new_slot(module_.types.of(ir::TypeKind::boolean)));
        for (const auto& event : events.all()[row_of(of)]) {
            const bool held = event.initialises || (event.begins && is_taken(graph, of.item));
            if (held || event.moves || event.begins) {
                flag_changes_[{event.point.block, event.point.at}].emplace_back(of, held);
            }
        }
    }
    block_ = {.index = 0};
    span_ = graph.span;
    for (const Flagged& of : plan_.flagged()) {
        set_flag(of, false);
    }
}

void Lowerer::set_flag(const Flagged& of, bool held) {
    if (const auto flag = flags_.find(of); flag != flags_.end()) {
        emit(ir::Const{.dst = flag->second, .value = held});
    }
}

void Lowerer::update_flags(Point point) {
    if (const auto changes = flag_changes_.find({point.block, point.at});
        changes != flag_changes_.end()) {
        for (const auto& [of, held] : changes->second) {
            set_flag(of, held);
        }
    }
}

std::optional<ir::BlockId> Lowerer::guard(Held held, const Flagged& of) {
    if (held != Held::maybe) {
        return std::nullopt;
    }
    const ir::BlockId holds = new_block();
    const ir::BlockId after = new_block();
    end_block(ir::Branch{.condition = flags_.at(of), .on_true = holds, .on_false = after});
    block_ = holds;
    return after;
}

void Lowerer::join(std::optional<ir::BlockId> after) {
    if (after) {
        end_block(ir::Jump{.target = *after});
        block_ = *after;
    }
}

// The flag of the whole stays as it is where only fields are dropped: a store to a field leaves the
// value held, and after any other such drop nothing asks before the value is made anew.
void Lowerer::drop(std::span<const PlannedDrop> drops, const ir::Place& whole) {
    const Flagged value{.item = drops.front().item};
    if (drops.front().held == Held::empty) {
        return;
    }
    const std::optional<ir::BlockId> after = guard(drops.front().held, value);
    for (const PlannedDrop& planned : drops) {
        if (!planned.field) {
            emit(ir::Drop{whole});
            set_flag(value, false);
            continue;
        }
        const Flagged field{.item = planned.item, .field = planned.field->symbol};
        ir::Place place = whole;
        place.steps.push_back(
            {.kind = ir::StepKind::field, .index = field_index(planned.field->symbol)});
        const std::optional<ir::BlockId> next = guard(planned.field->held, field);
        emit(ir::Drop{std::move(place)});
        set_flag(field, false);
        join(next);
    }
    join(after);
}

void Lowerer::drop_all(std::span<const PlannedDrop> drops) {
    while (!drops.empty()) {
        const flow::Item item = drops.front().item;
        const auto other = std::ranges::find_if(
            drops, [&item](const PlannedDrop& planned) { return planned.item != item; });
        const auto count = static_cast<std::size_t>(other - drops.begin());
        const auto* local = std::get_if<flow::LocalId>(&item);
        if (local == nullptr) {
            drop(drops.first(count), at_slot(slot_of(std::get<flow::TempId>(item))));
        } else if (const std::optional<ir::SlotId> slot = locals_[local->index]) {
            drop(drops.first(count), at_slot(*slot));
        } else {
            fault(std::format("{} drops a local of void", body_.name));
        }
        drops = drops.subspan(count);
    }
}

void Lowerer::emit_drops(Point point) { drop_all(plan_.before(point)); }

// The new value is complete in its temporary before the old one is dropped. What a part holds, or
// what a loan leads to, is always held, but for a field that may be moved out.
void Lowerer::store(const flow::Store& store, Point point) {
    if (is_void(store.value)) {
        return;
    }
    ir::Place target = place(store.place);
    const auto* local = std::get_if<flow::LocalId>(&store.place.root);
    if (const auto fields = plan_.replaced_fields(point)) {
        drop_all(*fields);
    } else if (local != nullptr && store.place.projections.empty()) {
        const PlannedDrop old{.item = *local, .held = plan_.old_value(point)};
        drop({&old, 1}, target);
    } else if (cleanup_types_.needs(graph_->temps[store.value.index].type)) {
        emit(ir::Drop{target});
    }
    put(std::move(target), store.value);
}

}  // namespace nex::lower::detail
