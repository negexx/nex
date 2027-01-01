#include "analysis/ownership/places.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using analysis::detail::kMoveOfBorrowed;
using analysis::detail::kPartialMove;
using flow::LocalId;
using flow::ProjectionKind;
using flow::TempId;

constexpr std::string_view kOfDropBlock{
    "a field cannot be moved out of a struct with a `drop` block"};

[[nodiscard]] Violation violation(DiagnosticCode code, Span at, std::string message) {
    return {.code = code, .at = at, .message = std::move(message), .related = {}};
}

// The same, of a move out of a place that `replace` could take the value out of.
[[nodiscard]] Violation violation(DiagnosticCode code, const flow::Read& read, Span at,
                                  std::string message) {
    Violation made = violation(code, at, std::move(message));
    made.replaceable = &read;
    return made;
}

// The self of a drop block cannot give a field, nor the payload of one.
[[nodiscard]] Violation out_of_dropped_self(Span at) {
    Violation moved = violation(kPartialMove, at, std::string{kOfDropBlock});
    moved.help = "keep the value in an `Option` field, and take it out with `replace`";
    return moved;
}

}  // namespace

MoveRules::MoveRules(const flow::Graph& graph, FieldMoves fields)
    : graph_{graph}, fields_{fields}, borrowed_(graph.temps.size()) {
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read != nullptr && is_loan(read->result)) {
                borrowed_[read->result.index] = std::cref(read->place);
            }
        }
    }
}

std::optional<MovedField> MoveRules::owned_field(const flow::Read& read) const {
    if (read.access != flow::Access::move || read.place.projections.size() != 1) {
        return std::nullopt;
    }
    const flow::Projection& step = read.place.projections.front();
    const auto* id = std::get_if<LocalId>(&read.place.root);
    if (id == nullptr ||
        (step.kind != ProjectionKind::field && step.kind != ProjectionKind::open_field)) {
        return std::nullopt;
    }
    // A hidden local holds a temporary, out of which no field moves.
    const flow::Local& local = graph_.get().locals[id->index];
    const bool owns =
        local.kind == flow::LocalKind::binding ||
        ((local.kind == flow::LocalKind::parameter || local.kind == flow::LocalKind::self) &&
         local.mode == AccessMode::take);
    if (!owns) {
        return std::nullopt;
    }
    return MovedField{.local = *id, .field = step.name};
}

bool MoveRules::has_drop_block(flow::LocalId local) const {
    return std::ranges::binary_search(fields_.with_drop_block,
                                      graph_.get().locals[local.index].type);
}

std::optional<MovedField> MoveRules::field_move(const flow::Read& read) const {
    std::optional<MovedField> moved = owned_field(read);
    if (moved && has_drop_block(moved->local)) {
        return std::nullopt;
    }
    return moved;
}

std::optional<Violation> MoveRules::rejected(const flow::Read& read, Span at) const {
    if (read.access != flow::Access::move) {
        return std::nullopt;
    }
    const flow::Root& root = read.place.root;
    if (!read.place.projections.empty()) {
        switch (read.place.projections.back().kind) {
            case ProjectionKind::element:
                return violation(kMoveOfBorrowed, read, at,
                                 "an element cannot be moved out of its array or Vec");
            case ProjectionKind::field:
            case ProjectionKind::open_field:
                if (is_dropped_self(graph_, root)) {
                    return out_of_dropped_self(at);
                }
                if (const std::optional<MovedField> moved = owned_field(read)) {
                    if (!has_drop_block(moved->local)) {
                        return std::nullopt;
                    }
                    return violation(kPartialMove, read, at, std::string{kOfDropBlock});
                }
                return violation(kPartialMove, read, at,
                                 "a field cannot be moved out of its value");
            case ProjectionKind::payload:
                break;
        }
        // A pattern lends such a payload or unpacks it, so no source gives one. It is refused all
        // the same, and not taken for one that ? consumes.
        if (read.pattern) {
            return violation(kPartialMove, at,
                             "a pattern cannot move out a payload that is not `Copy`");
        }
        if (is_loan(root)) {
            if (borrows_dropped_self(root)) {
                return out_of_dropped_self(at);
            }
            return violation(kPartialMove, at,
                             "a payload cannot be moved out of a value that is only borrowed here");
        }
        // ? and catch take the payload of a value that they consume.
        return std::nullopt;
    }
    if (is_lent(root)) {
        const flow::Local& local = graph_.get().locals[std::get<LocalId>(root).index];
        if (local.kind == flow::LocalKind::lent) {
            Violation lent = violation(
                kMoveOfBorrowed, at,
                std::format("`{}` is lent by its pattern, so it cannot be moved", local.name));
            lent.help = "`match take` gives the arm the value itself";
            return lent;
        }
        return violation(
            kMoveOfBorrowed, read, at,
            std::format("`{}` is lent to this function, so it cannot be moved", local.name));
    }
    if (is_loan(root)) {
        return violation(code_of_loan(root), read, at,
                         "a borrowed value cannot be moved out of its place");
    }
    return std::nullopt;
}

bool MoveRules::is_loan(const flow::Root& root) const {
    const auto* temp = std::get_if<TempId>(&root);
    return temp != nullptr && graph_.get().temps[temp->index].kind == flow::TempKind::loan;
}

bool MoveRules::is_lent(const flow::Root& root) const {
    const auto* id = std::get_if<LocalId>(&root);
    if (id == nullptr) {
        return false;
    }
    const flow::Local& local = graph_.get().locals[id->index];
    return local.kind == flow::LocalKind::lent ||
           ((local.kind == flow::LocalKind::parameter || local.kind == flow::LocalKind::self) &&
            local.mode != AccessMode::take);
}

// As code_of_loan, this ends.
bool MoveRules::borrows_dropped_self(flow::Root root) const {
    while (const auto* temp = std::get_if<TempId>(&root)) {
        const auto& place = borrowed_[temp->index];
        if (!place || std::ranges::contains(place->get().projections, ProjectionKind::element,
                                            &flow::Projection::kind)) {
            return false;
        }
        root = place->get().root;
    }
    return is_dropped_self(graph_, root);
}

// A loan is defined before it is borrowed from, so this ends.
DiagnosticCode MoveRules::code_of_loan(flow::Root root) const {
    while (const auto* temp = std::get_if<TempId>(&root)) {
        const auto& place = borrowed_[temp->index];
        if (!place) {
            return kPartialMove;
        }
        if (!place->get().projections.empty()) {
            return place->get().projections.back().kind == ProjectionKind::element ? kMoveOfBorrowed
                                                                                   : kPartialMove;
        }
        root = place->get().root;
    }
    return is_lent(root) ? kMoveOfBorrowed : kPartialMove;
}

namespace {

constexpr std::string_view kViewArray{"an array cannot hold views unless it is static data"};

}  // namespace

std::vector<Violation> held_views(const flow::Graph& graph, ViewTypes views,
                                  const std::vector<bool>& reached) {
    std::vector<Violation> found;
    for (std::size_t block = 0; block < graph.blocks.size(); ++block) {
        if (!reached[block]) {
            continue;
        }
        for (const flow::Instruction& instruction : graph.blocks[block].instructions) {
            const auto* made = std::get_if<flow::Aggregate>(&instruction.data);
            if (made != nullptr && made->kind == flow::AggregateKind::array &&
                views.array_of_views(graph.temps[made->result.index].type)) {
                found.push_back(violation(analysis::detail::kHeldView, instruction.span,
                                          std::string{kViewArray}));
            }
        }
    }
    return found;
}

}  // namespace nex::analysis::ownership::detail
