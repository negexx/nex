#include "analysis/ownership/roots.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/syntax.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::Access;
using flow::LocalId;
using flow::Place;
using flow::ProjectionKind;
using flow::TempId;

[[nodiscard]] constexpr bool is_view(TypeKind kind) noexcept {
    return is_shared_view(kind) || kind == TypeKind::view_mut;
}

}  // namespace

// ----- The field paths -----

PathId Paths::of(std::span<const flow::Projection> projections) {
    PathId path{};
    for (const flow::Projection& step : projections) {
        if (step.kind != ProjectionKind::field && step.kind != ProjectionKind::open_field) {
            break;
        }
        const auto next = PathId{.index = static_cast<std::uint32_t>(nodes_.size())};
        const auto [child, added] = children_.try_emplace({path, step.name}, next);
        if (added) {
            nodes_.push_back({.parent = path, .depth = nodes_[path.index].depth + 1});
        }
        path = child->second;
    }
    return path;
}

PathId Paths::cut(PathId id, std::uint32_t depth) const {
    while (nodes_[id.index].depth > depth) {
        id = parent(id);
    }
    return id;
}

PathId Paths::common(PathId a, PathId b) const {
    const std::uint32_t depth = std::min(nodes_[a.index].depth, nodes_[b.index].depth);
    a = cut(a, depth);
    b = cut(b, depth);
    while (a != b) {
        a = parent(a);
        b = parent(b);
    }
    return a;
}

bool Paths::disjoint(PathId a, PathId b) const {
    const std::uint32_t depth = std::min(nodes_[a.index].depth, nodes_[b.index].depth);
    return cut(a, depth) != cut(b, depth);
}

Roots::Roots(const flow::Graph& graph, const Analysis& analysis, const Edges& edges,
             Classify classify)
    : graph_{graph}, analysis_{analysis}, facts_{analysis}, held_(graph.temps.size()),
      sources_(graph.temps.size()), static_(graph.temps.size()), joined_(graph.locals.size()),
      begins_(count()), classify_{classify} {
    sets_.add({});
    // Of two begins on one way, the first comes first in this order too.
    std::uint32_t at = 0;
    for (const flow::BlockId block : edges.blocks) {
        for (const flow::Instruction& instruction : graph.blocks[block.index].instructions) {
            note(instruction);
            note_begin(instruction, ++at);
        }
    }
}

// The storage of the locals, then that of the temporaries, then what the locals view.
Root Roots::root(RootId id) const noexcept {
    const std::size_t locals = graph_.get().locals.size();
    const std::size_t temps = graph_.get().temps.size();
    if (id.index < locals) {
        return {.kind = RootKind::local, .index = id.index};
    }
    if (id.index < locals + temps) {
        return {.kind = RootKind::temporary,
                .index = static_cast<std::uint32_t>(id.index - locals)};
    }
    return {.kind = RootKind::opaque,
            .index = static_cast<std::uint32_t>(id.index - locals - temps)};
}

RootId Roots::storage(LocalId local) noexcept { return {.index = local.index}; }

RootId Roots::storage(TempId temp) const noexcept {
    return {.index = static_cast<std::uint32_t>(graph_.get().locals.size() + temp.index)};
}

RootId Roots::viewed(LocalId local) const noexcept {
    return {.index = static_cast<std::uint32_t>(graph_.get().locals.size() +
                                                graph_.get().temps.size() + local.index)};
}

std::size_t Roots::count() const noexcept {
    return (2 * graph_.get().locals.size()) + graph_.get().temps.size();
}

bool Roots::is_temporary(RootId id) const {
    const Root of = root(id);
    return of.kind == RootKind::temporary ||
           (of.kind == RootKind::local && is_passing(graph_.get().locals[of.index].kind));
}

bool Roots::is_lent(RootId id) const {
    const Root of = root(id);
    if (of.kind != RootKind::local) {
        return false;
    }
    const flow::Local& local = graph_.get().locals[of.index];
    return (local.kind == flow::LocalKind::parameter || local.kind == flow::LocalKind::self) &&
           local.mode != AccessMode::take;
}

// ----- What the types say -----

TypeKind Roots::kind_of(TypeRef type) const { return analysis_.get().types.get(type).kind; }

TypeKind Roots::unwrapped_kind_of(TypeRef type) const {
    while (kind_of(type) == TypeKind::option || kind_of(type) == TypeKind::result) {
        type = analysis_.get().types.argument(type, 0);
    }
    return kind_of(type);
}

std::optional<TypeKind> Roots::kind_at(const Place& place) const {
    const flow::Graph& graph = graph_.get();
    const TypeTable& types = analysis_.get().types;
    const auto* temp = std::get_if<TempId>(&place.root);
    if (place.projections.empty()) {
        return kind_of(temp != nullptr ? graph.temps[temp->index].type
                                       : graph.locals[std::get<LocalId>(place.root).index].type);
    }
    const flow::Projection& last = place.projections.back();
    if (last.kind == ProjectionKind::element && temp != nullptr) {
        const TypeRef base = graph.temps[temp->index].type;
        // The bytes of a `str` have no type of their own.
        return types.arity(base) == 0 ? std::nullopt
                                      : std::optional{kind_of(types.argument(base, 0))};
    }
    if (last.kind == ProjectionKind::field && last.symbol) {
        const std::optional<TypeRef> declared = analysis_.get().declared[last.symbol->index];
        return declared ? std::optional{kind_of(*declared)} : std::nullopt;
    }
    return std::nullopt;
}

std::optional<TempId> Roots::viewed_by(const Place& place) const {
    const auto* temp = std::get_if<TempId>(&place.root);
    return temp != nullptr && through_element(place) &&
                   is_view(kind_of(graph_.get().temps[temp->index].type))
               ? std::optional{*temp}
               : std::nullopt;
}

// An error, an array, a Vec, a user struct or enum and a type argument hold none (NX0208,
// NX0602).
bool Roots::has_view(TypeRef type) const { return is_view(unwrapped_kind_of(type)); }

bool Roots::only_holds_view_mut(TypeRef type) const {
    while (kind_of(type) == TypeKind::option) {
        type = analysis_.get().types.argument(type, 0);
    }
    return kind_of(type) == TypeKind::view_mut;
}

// ----- What each instruction makes -----

void Roots::note(const flow::Instruction& instruction) {
    if (const auto* made = std::get_if<flow::Read>(&instruction.data)) {
        held_[made->result.index] = read(*made, instruction.span);
    } else if (const auto* part = std::get_if<flow::Subview>(&instruction.data)) {
        held_[part->result.index] = range(*part, instruction.span);
    } else if (const auto* called = std::get_if<flow::CallInstr>(&instruction.data)) {
        note_stores(*called);
        if (called->result) {
            held_[called->result->index] = call(*called, *called->result);
        }
    } else if (const auto* whole = std::get_if<flow::Aggregate>(&instruction.data)) {
        const HoldSet views = unite(whole->parts | std::views::transform([this](const auto& of) {
                                        return held_[of.value.index].views;
                                    }) |
                                    std::ranges::to<std::vector>());
        held_[whole->result.index] = {.views = views, .lends = {}};
    } else if (const auto* named = std::get_if<flow::Const>(&instruction.data)) {
        static_[named->result.index] = std::holds_alternative<names::SymbolId>(named->value);
    } else if (const auto* init = std::get_if<flow::Init>(&instruction.data);
               init != nullptr && init->value &&
               is_passing(graph_.get().locals[init->local.index].kind)) {
        joined_[init->local.index].push_back(held_[init->value->index].views);
    }
}

void Roots::note_begin(const flow::Instruction& instruction, std::uint32_t at) {
    if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
        const auto* temp = std::get_if<TempId>(&begin->item);
        const RootId begun =
            temp != nullptr ? storage(*temp) : storage(std::get<LocalId>(begin->item));
        begins_[begun.index] = at;
    }
}

Held Roots::read(const flow::Read& read, Span at) {
    const TypeRef type = graph_.get().temps[read.result.index].type;
    const bool to_edit = kind_of(type) == TypeKind::view_mut;
    Source& source = sources_[read.result.index];
    source.carried = true;
    if (const auto* temp = std::get_if<TempId>(&read.place.root)) {
        const std::optional<TempId> through = viewed_by(read.place);
        source.through = through ? through : std::optional<TempId>{sources_[temp->index].through};
        source.of_lent = sources_[temp->index].of_lent;
    } else {
        const LocalId local = std::get<LocalId>(read.place.root);
        source.of_lent = graph_.get().locals[local.index].kind == flow::LocalKind::lent;
    }
    switch (read.access) {
        case Access::copy:
        case Access::move:
        case Access::transfer_open:
            return {.views = has_view(type) ? views_at(read.place, to_edit, at) : HoldSet{},
                    .lends = {}};
        case Access::view_read:
        case Access::view_edit: {
            const std::optional<TypeKind> viewed = kind_at(read.place);
            if (!viewed || !is_view(*viewed)) {
                const HoldSet views = storage_at(read.place, to_edit, at);
                const std::optional<TempId> through = viewed_by(read.place);
                source.formed = through ? held_[through->index].lends : views;
                source.carried = through.has_value() || source.of_lent;
                return {.views = views, .lends = {}};
            }
            break;
        }
        case Access::borrow_read:
        case Access::borrow_edit:
        case Access::access_open:
            break;
    }
    // A View is what it views. A ViewMut is exclusive, so its binding is lent too, and a view of
    // what it views is formed through it.
    const TypeKind from = kind_at(read.place).value_or(kind_of(type));
    const bool edits = read.access == Access::borrow_edit || read.access == Access::view_edit;
    const HoldSet lends = is_shared_view(from) ? HoldSet{} : storage_at(read.place, edits, at);
    return {.views = has_view(type) ? views_at(read.place, to_edit, at) : HoldSet{},
            .lends = only_holds_view_mut(type) ? marked(lends, &Hold::reborrowed) : lends};
}

Held Roots::range(const flow::Subview& range, Span at) {
    const flow::Temp& base = graph_.get().temps[range.base.index];
    Source& source = sources_[range.result.index];
    source.of_lent = sources_[range.base.index].of_lent;
    if (is_view(kind_of(base.type))) {
        source.carried = true;
        return held_[range.base.index];
    }
    const bool to_edit = kind_of(graph_.get().temps[range.result.index].type) == TypeKind::view_mut;
    source.formed = storage_at({.root = range.base, .projections = {}}, to_edit, at);
    source.through = sources_[range.base.index].through;
    source.carried = source.of_lent;
    return {.views = source.formed, .lends = {}};
}

// The argument is read already, so what it lends says whether it is an owner where it stands, a
// temporary, or a copy, which lends nothing. Where its type at this call has no storage, no view
// can be of it, whatever T the callee has for it.
std::optional<HoldSet> Roots::lent_by(TempId argument) {
    const TypeRef type = graph_.get().temps[argument.index].type;
    if (!facts_.may_lend(type)) {
        return std::nullopt;
    }
    // An Option or a Result of a view passes on what that views, and not the storage that it is in:
    // it is of a View or a str, which a pattern copies out of it, as no parameter is one of a
    // ViewMut (NX0208). An error beside it may own storage, which a pattern lends. The elements of
    // a ViewMut can be owners, so its binding goes on.
    const bool only_views = has_view(type) && !is_view(kind_of(type)) && !error_may_lend(type);
    return only_views ? HoldSet{} : held_[argument.index].lends;
}

bool Roots::error_may_lend(TypeRef type) {
    const TypeTable& types = analysis_.get().types;
    while (kind_of(type) == TypeKind::option || kind_of(type) == TypeKind::result) {
        if (kind_of(type) == TypeKind::result && facts_.may_lend(types.argument(type, 1))) {
            return true;
        }
        type = types.argument(type, 0);
    }
    return false;
}

bool Roots::takes_views(const flow::Argument& argument) const {
    const TypeRef type = graph_.get().temps[argument.value.index].type;
    return argument.mode == flow::ArgumentMode::edit && kind_of(type) == TypeKind::view_mut &&
           has_view(analysis_.get().types.argument(type, 0));
}

bool Roots::has_view_mut_elements(TypeRef type) const {
    type = analysis_.get().types.argument(type, 0);
    while (kind_of(type) == TypeKind::option || kind_of(type) == TypeKind::result ||
           kind_of(type) == TypeKind::view) {
        type = analysis_.get().types.argument(type, 0);
    }
    return kind_of(type) == TypeKind::view_mut;
}

void Roots::note_stores(const flow::CallInstr& call) {
    const auto targets = std::ranges::count_if(
        call.arguments, [this](const flow::Argument& argument) { return takes_views(argument); });
    if (targets == 0) {
        return;
    }
    std::size_t sources = 0;
    for (const flow::Argument& argument : call.arguments) {
        Storing& storing = storing_[argument.value];
        storing.target = takes_views(argument);
        storing.exclusive =
            storing.target && has_view_mut_elements(graph_.get().temps[argument.value.index].type);
        storing.edits = argument.mode == flow::ArgumentMode::edit;
        if (!storing.edits && argument.mode != flow::ArgumentMode::read) {
            continue;
        }
        const std::optional<HoldSet> formed = lent_by(argument.value);
        storing.formed = formed.value_or(HoldSet{});
        storing.source = formed && (storing.formed != HoldSet{} ||
                                    held_[argument.value.index].views != HoldSet{});
        sources += storing.source ? 1 : 0;
    }
    // An argument is not stored in itself.
    for (const flow::Argument& argument : call.arguments) {
        Storing& storing = storing_[argument.value];
        const bool source = storing.source;
        storing.source = source && targets > (storing.target ? 1 : 0);
        storing.target = storing.target && sources > (source ? 1U : 0U);
    }
}

Held Roots::call(const flow::CallInstr& call, TempId result) {
    const std::vector<flow::Temp>& temps = graph_.get().temps;
    if (!call.origin || !has_view(temps[result.index].type)) {
        return {};
    }
    const TempId origin = call.arguments[*call.origin].value;
    const std::optional<HoldSet> formed = lent_by(origin);
    if (!formed) {
        return {};
    }
    Source& source = sources_[result.index];
    source.carried = true;
    source.formed = *formed;
    const HoldSet views = unite({held_[origin.index].views, source.formed});
    const bool edits = call.arguments[*call.origin].mode == flow::ArgumentMode::edit;
    return {.views = edits ? marked(views, &Hold::edited) : views, .lends = {}};
}

HoldSet Roots::storage_at(const Place& place, bool exclusive, Span at) {
    const flow::Graph& graph = graph_.get();
    const bool reborrowed = kind_at(place) == TypeKind::view_mut;
    if (const auto* local = std::get_if<LocalId>(&place.root)) {
        // The slot of a lent binding is a reference, so the end of the binding ends nothing that is
        // viewed. What may outlive what is the question of the scrutinee, which the view has too.
        const bool refers = graph.locals[local->index].kind == flow::LocalKind::lent;
        return add({.root = storage(*local),
                    .path = path_of(place),
                    .exclusive = exclusive,
                    .reborrowed = reborrowed || refers,
                    .formed = at});
    }
    const TempId id = std::get<TempId>(place.root);
    const flow::Temp& temp = graph.temps[id.index];
    const Held held = held_[id.index];
    if (viewed_by(place)) {
        return unite({held.views, held.lends});
    }
    if (temp.kind != flow::TempKind::value) {
        return held.lends;
    }
    if (static_[id.index]) {
        return {};
    }
    return add(
        {.root = storage(id), .exclusive = exclusive, .reborrowed = reborrowed, .formed = at});
}

HoldSet Roots::views_at(const Place& place, bool exclusive, Span at) {
    const flow::Graph& graph = graph_.get();
    if (const auto* temp = std::get_if<TempId>(&place.root)) {
        return held_[temp->index].views;
    }
    const LocalId local = std::get<LocalId>(place.root);
    if (is_passing(graph.locals[local.index].kind)) {
        std::vector<HoldSet>& sets = joined_[local.index];
        const HoldSet all = unite(std::exchange(sets, {}));
        sets.push_back(all);
        return all;
    }
    return add({.root = viewed(local), .exclusive = exclusive, .named = true, .formed = at});
}

// ----- The sets -----

HoldSet Roots::add(Hold hold) {
    sets_.add({&hold, 1});
    return last_set();
}

HoldSet Roots::last_set() const noexcept {
    return {.index = static_cast<std::uint32_t>(sets_.size() - 1)};
}

HoldSet Roots::marked(HoldSet set, bool Hold::* mark) {
    if (std::ranges::all_of(sets_[set.index], mark)) {
        return set;
    }
    sets_.add_copy_of(set.index);
    for (Hold& hold : sets_[sets_.size() - 1]) {
        hold.*mark = true;
    }
    return last_set();
}

HoldSet Roots::unite(std::vector<HoldSet> sets) {
    std::ranges::sort(sets);
    const auto repeated = std::ranges::unique(sets);
    sets.erase(repeated.begin(), repeated.end());
    std::erase(sets, HoldSet{});
    if (sets.empty()) {
        return {};
    }
    if (sets.size() == 1) {
        return sets.front();
    }
    std::vector<Hold> all;
    for (const HoldSet set : sets) {
        std::ranges::copy(sets_[set.index], std::back_inserter(all));
    }
    std::ranges::stable_sort(all, {}, &Hold::root);
    std::vector<Hold> united;
    for (const Hold& hold : all) {
        if (united.empty() || united.back().root != hold.root) {
            united.push_back(hold);
        } else {
            united.back().path = paths_.common(united.back().path, hold.path);
            united.back().exclusive = united.back().exclusive || hold.exclusive;
            united.back().reborrowed = united.back().reborrowed && hold.reborrowed;
            united.back().edited = united.back().edited && hold.edited;
        }
    }
    sets_.add(united);
    return last_set();
}

}  // namespace nex::analysis::ownership::detail
