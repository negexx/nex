#include "analysis/ownership/loan_scan.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/syntax.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::Graph;
using flow::Instruction;
using flow::LocalId;
using flow::TempId;

[[nodiscard]] bool overlaps(const Passed& passed, const Paths& paths, PathId path) {
    if (passed.through.contains(path)) {
        return true;
    }
    while (!passed.exact.contains(path)) {
        if (path == PathId{}) {
            return false;
        }
        path = paths.parent(path);
    }
    return true;
}

void note_passed(Passed& passed, const Paths& paths, PathId path) {
    passed.exact.insert(path);
    while (passed.through.insert(path).second && path != PathId{}) {
        path = paths.parent(path);
    }
}

[[nodiscard]] constexpr bool only_reads(flow::Access access) noexcept {
    return access == flow::Access::copy || access == flow::Access::borrow_read ||
           access == flow::Access::view_read;
}

// The operands that the instruction keeps lent while its other operands are evaluated: every
// argument of a call, the base of an index, a range or a write, and the source of a spread.
[[nodiscard]] std::vector<TempId> lent_to(const Instruction& instruction) {
    const auto root_of = [](const flow::Place& place) {
        const auto* temp = std::get_if<TempId>(&place.root);
        return temp != nullptr ? std::vector{*temp} : std::vector<TempId>{};
    };
    if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
        return call->arguments | std::views::transform(&flow::Argument::value) |
               std::ranges::to<std::vector>();
    }
    if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
        return root_of(store->place);
    }
    if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
        return root_of(read->place);
    }
    if (const auto* range = std::get_if<flow::Subview>(&instruction.data)) {
        return {range->base};
    }
    if (const auto* made = std::get_if<flow::Aggregate>(&instruction.data)) {
        // No literal has a view beside another operand: the fields of a struct, the payload of an
        // enum and the elements of an array hold none (NX0208), and a case of Option or Result has
        // one payload.
        return made->parts | std::views::filter(&flow::Part::spread) |
               std::views::transform(&flow::Part::value) | std::ranges::to<std::vector>();
    }
    return {};
}

}  // namespace

const flow::Instruction& instruction_at(const flow::Graph& graph, Point point) {
    return graph.blocks[point.block].instructions[point.at];
}

Scan::Scan(const Graph& graph, Roots& roots, const std::vector<bool>& reached, FieldMoves fields)
    : graph_{graph}, roots_{roots}, rules_{graph, fields}, first_(graph.blocks.size() + 1),
      made_(graph.temps.size()) {
    // What an operand is made by may stand in a later block than what takes it.
    for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
        note_made(block);
    }
    for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
        first_[block] = accesses_.size();
        if (reached[block]) {
            read(block);
        }
    }
    first_.back() = accesses_.size();
}

std::vector<Access> Scan::take_all_accesses() {
    std::vector<Access> all;
    all.reserve(accesses_.size() + reads_.size());
    std::ranges::merge(accesses_, reads_, std::back_inserter(all), {}, &Access::point,
                       &Access::point);
    std::vector<Access>{}.swap(reads_);
    return all;
}

std::vector<Loan> Scan::loans() const {
    std::vector<Loan> sorted = loans_;
    std::ranges::stable_sort(sorted, {}, [this](const Loan& loan) {
        return graph_.get().temps[loan.value.index].span.begin;
    });
    return sorted;
}

void Scan::note_made(std::uint32_t block) {
    Point point{.block = block, .at = 0};
    for (const Instruction& instruction : graph_.get().blocks[block].instructions) {
        if (const auto made = flow::detail::mentions_of(instruction).defined) {
            made_[made->index] = point;
        }
        ++point.at;
    }
}

void Scan::read(std::uint32_t block) {
    Point point{.block = block, .at = 0};
    std::optional<TempId> lent_to_edit;  // what a pattern is binding, once it did so to edit
    for (const Instruction& instruction : graph_.get().blocks[block].instructions) {
        const std::optional<TempId> matched = matched_by(instruction);
        const bool beside = matched && matched == lent_to_edit;
        const bool edits = lends_to_edit(instruction);
        if (!beside) {
            for (const TempId lent : lent_to(instruction)) {
                lend(lent, point);
            }
        }
        if (!beside || !edits) {
            note_access(instruction, point);
        }
        if (edits) {
            lent_to_edit = matched;
        } else if (!beside && !std::holds_alternative<flow::Begin>(instruction.data)) {
            lent_to_edit.reset();
        }
        ++point.at;
    }
}

bool Scan::lends_to_edit(const Instruction& instruction) const {
    const auto* init = std::get_if<flow::Init>(&instruction.data);
    if (init == nullptr) {
        return false;
    }
    const flow::Local& local = graph_.get().locals[init->local.index];
    return local.kind == flow::LocalKind::lent && local.mode == AccessMode::edit;
}

std::optional<TempId> Scan::matched_by(const Instruction& instruction) const {
    const auto* read = std::get_if<flow::Read>(&instruction.data);
    if (const auto* init = std::get_if<flow::Init>(&instruction.data);
        init != nullptr && init->value) {
        read = std::get_if<flow::Read>(&instruction_at(graph_, made_at(*init->value)).data);
    }
    const auto* matched = read != nullptr ? std::get_if<TempId>(&read->place.root) : nullptr;
    const bool payload = matched != nullptr && !read->place.projections.empty() &&
                         read->place.projections.front().kind == flow::ProjectionKind::payload;
    return payload ? std::optional{*matched} : std::nullopt;
}

template <class Visit> void Scan::each_hold(TempId temp, Visit visit) const {
    const Held held = roots_.get().held(temp);
    for (const HoldSet set : {held.views, held.lends}) {
        for (const Hold& hold : roots_.get().holds(set)) {
            if (!hold.named) {
                visit(hold);
            }
        }
    }
}

void Scan::lend(TempId temp, Point to) {
    const Point from = made_[temp.index];
    const Held held = roots_.get().held(temp);
    const bool lends = held.views != HoldSet{} || held.lends != HoldSet{};
    const bool idle = from.block == to.block && (accesses_.size() == first_[to.block] ||
                                                 accesses_.back().point.at <= from.at);
    if (lends && !idle) {
        loans_.push_back({.value = temp, .from = from, .to = to});
    }
}

void Scan::note_access(const Instruction& instruction, Point point) {
    if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
        compare(*call, point);
        for (const flow::Argument& argument : call->arguments) {
            if (argument.mode == flow::ArgumentMode::edit) {
                edit(argument.value, point, span_of(argument.value));
            }
            if (roots_.get().storing(argument.value).source) {
                handovers_.push_back({.value = argument.value, .stored = true});
                handed_at_.push_back(point);
            }
        }
    } else if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
        if (const auto* temp = std::get_if<TempId>(&store->place.root)) {
            edit(*temp, point, instruction.span);
            hand_over(store->value, std::nullopt, point);
        } else {
            const LocalId local = std::get<LocalId>(store->place.root);
            accesses_.push_back({.point = point,
                                 .root = Roots::storage(local),
                                 .kind = AccessKind::edit,
                                 .span = instruction.span,
                                 .path = roots_.get().path_of(store->place)});
            hand_over(store->value, local, point);
        }
    } else if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
        // Where the function is left, only its result goes on, which is judged as it is given.
        // So is what outlives a temporary, one that a match gives included.
        const auto* local = std::get_if<LocalId>(&end->item);
        if (local != nullptr && !is_passing(graph_.get().locals[local->index].kind) &&
            !graph_.get().blocks[point.block].chain) {
            reads_.push_back({.point = point,
                              .root = Roots::storage(*local),
                              .kind = AccessKind::end,
                              .span = instruction.span});
        }
    } else if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
        note_read(*read, instruction.span, point);
    } else if (const auto* unpack = std::get_if<flow::Unpack>(&instruction.data)) {
        // The source is consumed, so no view of its storage may be live. What it views goes on to
        // the bindings (versions.cpp).
        accesses_.push_back({.point = point,
                             .root = Roots::storage(unpack->source),
                             .kind = AccessKind::take,
                             .span = instruction.span});
    } else if (const auto* init = std::get_if<flow::Init>(&instruction.data);
               init != nullptr && init->value &&
               !is_passing(graph_.get().locals[init->local.index].kind)) {
        if (const flow::Local& local = graph_.get().locals[init->local.index];
            local.kind == flow::LocalKind::lent) {
            if (local.mode == AccessMode::edit) {
                form(*init->value, roots_.get().held(*init->value).lends, point);
            }
            return;  // its value is a loan, which hands nothing over
        }
        if (roots_.get().kind_of(graph_.get().temps[init->value->index].type) ==
            TypeKind::view_mut) {
            form(*init->value, roots_.get().held(*init->value).views, point);
        }
        const bool returned =
            graph_.get().locals[init->local.index].kind == flow::LocalKind::result;
        hand_over(*init->value, returned ? std::nullopt : std::optional{init->local}, point,
                  returned);
    }
}

void Scan::hand_over(TempId value, std::optional<LocalId> into, Point point, bool returned) {
    if (roots_.get().held(value).views != HoldSet{}) {
        handovers_.push_back({.value = value, .into = into, .returned = returned});
        handed_at_.push_back(point);
    }
}

void Scan::note_range_read(const flow::Read& read, TempId range, Point point) {
    const Instruction& made = instruction_at(graph_, made_at(range));
    if (!only_reads(read.access) || !std::holds_alternative<flow::Subview>(made.data) ||
        roots_.get().kind_of(graph_.get().temps[range.index].type) != TypeKind::view_mut) {
        return;
    }
    for (const Hold& hold : roots_.get().holds(roots_.get().held(range).lends)) {
        if (!hold.named) {
            reads_.push_back({.point = point,
                              .root = hold.root,
                              .kind = AccessKind::read,
                              .span = hold.formed,
                              .path = hold.path});
        }
    }
}

void Scan::note_matched(const flow::Read& read, Point point) {
    each_hold(read.result, [this, &read, point](const Hold& hold) {
        // A call that gave it was the edit.
        if (!hold.edited) {
            reads_.push_back({.point = point,
                              .root = hold.root,
                              .kind = AccessKind::read,
                              .span = hold.formed,
                              .by = read.result,
                              .path = hold.path});
        }
    });
}

void Scan::note_read(const flow::Read& read, Span span, Point point) {
    if (read.matched) {
        note_matched(read, point);
        return;
    }
    if (const auto* temp = std::get_if<TempId>(&read.place.root)) {
        note_range_read(read, *temp, point);
        return;
    }
    const auto* local = std::get_if<LocalId>(&read.place.root);
    if (local == nullptr) {
        return;
    }
    switch (read.access) {
        case flow::Access::copy:
        case flow::Access::borrow_read:
        case flow::Access::view_read:
            reads_.push_back({.point = point,
                              .root = Roots::storage(*local),
                              .kind = AccessKind::read,
                              .span = span,
                              .path = roots_.get().path_of(read.place)});
            break;
        case flow::Access::move:
            // What is refused where it stands moves nothing. The move of a field is one of the
            // whole owner (ADR 0055, row 17).
            if ((read.place.projections.empty() && !rules_.rejected(read, span)) ||
                rules_.field_move(read)) {
                accesses_.push_back({.point = point,
                                     .root = Roots::storage(*local),
                                     .kind = AccessKind::take,
                                     .span = span,
                                     .path = roots_.get().path_of(read.place)});
            }
            break;
        case flow::Access::borrow_edit:
        case flow::Access::view_edit:
            // The edit is made by what takes it. Where that is a range which is only read, so
            // is the read.
        case flow::Access::transfer_open:
        case flow::Access::access_open:
            break;
    }
}

void Scan::form(TempId value, HoldSet of, Point point) {
    for (const Hold& hold : roots_.get().holds(of)) {
        if (!hold.named && !hold.edited) {
            accesses_.push_back({.point = point,
                                 .root = hold.root,
                                 .kind = AccessKind::edit,
                                 .span = hold.formed,
                                 .by = value,
                                 .path = hold.path});
        }
    }
}

void Scan::edit(TempId temp, Point point, Span span) {
    each_hold(temp, [this, temp, point, span](const Hold& hold) {
        accesses_.push_back({.point = point,
                             .root = hold.root,
                             .kind = AccessKind::edit,
                             .span = span,
                             .by = temp,
                             .path = hold.path});
    });
}

void Scan::compare(const flow::CallInstr& call, Point point) {
    if (call.arguments.size() < 2 || std::ranges::none_of(call.arguments, edits)) {
        return;
    }
    std::map<RootId, Before> before;
    for (const flow::Argument& argument : call.arguments) {
        if (const std::optional<Clash> clash = clash_of(argument, before, point)) {
            clashes_.push_back(*clash);
        }
        note_before(argument, before);
    }
}

std::optional<Clash> Scan::clash_of(const flow::Argument& argument,
                                    const std::map<RootId, Before>& before, Point point) const {
    const Paths& paths = roots_.get().paths();
    std::optional<Clash> clash;
    each_hold(argument.value, [&](const Hold& hold) {
        const auto known = before.find(hold.root);
        if (known == before.end()) {
            return;
        }
        const auto& other = edits(argument) ? known->second.any : known->second.editing;
        if (!other) {
            return;
        }
        // Conservative only if it splits from each of those that it may conflict with. The
        // whole root splits from nothing.
        const bool apart =
            hold.path != PathId{} &&
            !overlaps(edits(argument) ? known->second.all : known->second.edited, paths, hold.path);
        if (clash) {
            clash->conservative = clash->conservative && apart;
            return;
        }
        clash = Clash{.first = span_of(*other),
                      .second = span_of(argument.value),
                      .access = edits(argument) ? span_of(argument.value) : hold.formed,
                      .root = hold.root,
                      .call = point,
                      .conservative = apart};
    });
    return clash;
}

void Scan::note_before(const flow::Argument& argument, std::map<RootId, Before>& before) const {
    each_hold(argument.value, [&](const Hold& hold) {
        Before& known = before[hold.root];
        known.any = known.any.value_or(argument.value);
        if (edits(argument)) {
            known.editing = known.editing.value_or(argument.value);
        }
        if (roots_.get().classify() == Classify::yes) {
            note_passed(known.all, roots_.get().paths(), hold.path);
            if (edits(argument)) {
                note_passed(known.edited, roots_.get().paths(), hold.path);
            }
        }
    });
}

}  // namespace nex::analysis::ownership::detail
