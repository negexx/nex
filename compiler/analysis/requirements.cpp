// Required constants: the module constants, the field defaults and the lengths of declarations,
// typed and evaluated in the order that they need each other, then array lengths and comptime
// assert (spec, Constants; R12). needs.hpp says the order, and typing corrects it: what is read
// before it is typed becomes a need, and all is typed again (analyze.cpp). A component of needs is
// typed in the order of its hard arcs, and its constants are evaluated afterwards, so that only an
// evaluation that reads itself is a cycle there. The walk of the graph of needs is iterative, so a
// chain of constants costs no depth.
#include "analysis/requirements.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/handling.hpp"
#include "analysis/needs.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// The first member of a cycle of one kind in diagnostic order, where its diagnostic is.
struct CyclePlace {
    ModuleId module;
    Span at;
    NeedNode node;
};

[[nodiscard]] bool comes_before(const CyclePlace& left, const CyclePlace& right) noexcept {
    return std::tuple{left.module.index, left.at.begin} <
           std::tuple{right.module.index, right.at.begin};
}

// The initializer of a constant, or the length of a unit; nullopt for another node. The type of a
// constant whose annotation evaluates a length stands for the constant: a cycle of its length
// alone is one of the constant.
[[nodiscard]] std::optional<CyclePlace> cycle_place(const Context& context, NeedNode node) {
    if (node.kind == NeedKind::constant || node.kind == NeedKind::constant_type) {
        const auto site = constant_site(context, SymbolId{.index = node.id});
        if (!site) {
            return std::nullopt;
        }
        const SyntaxTree& syntax = tree(context, site->module);
        if (node.kind == NeedKind::constant_type &&
            !(site->annotation && first_length(syntax, *site->annotation))) {
            return std::nullopt;
        }
        return CyclePlace{.module = site->module,
                          .at = syntax.span(syntax.expr(site->init).span),
                          .node = {.kind = NeedKind::constant, .id = node.id}};
    }
    if (node.kind != NeedKind::length_unit) {
        return std::nullopt;
    }
    const LengthUnit& unit = context.units[node.id];
    const SyntaxTree& syntax = tree(context, unit.module);
    const std::optional<ExprId> length = first_length(syntax, unit.type);
    if (!length) {
        return std::nullopt;
    }
    return CyclePlace{
        .module = unit.module, .at = syntax.span(syntax.expr(*length).span), .node = node};
}

// The fields of the struct that have a default, in order.
void add_field_defaults(const Context& context, ModuleId module, StructId structure,
                        std::vector<NeedNode>& roots) {
    const SyntaxTree& syntax_tree = tree(context, module);
    for (const MemberId member : syntax_tree.list(syntax_tree.struct_decl(structure).members)) {
        const auto* field = std::get_if<Field>(&syntax_tree.member(member).data);
        if (field == nullptr || !field->default_value) {
            continue;
        }
        if (const auto symbol = context.queries.declared(module, SymbolKind::field, member)) {
            roots.push_back(NeedNode{.kind = NeedKind::field_default, .id = symbol->index});
        }
    }
}

// The module constants and the fields that have a default, in diagnostic order.
[[nodiscard]] std::vector<NeedNode> constant_nodes(const Context& context) {
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    std::vector<NeedNode> roots;  // in diagnostic order
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax_tree = tree(context, module);
        for (const DeclId item : syntax_tree.items()) {
            const DeclId id = syntax_tree.declaration_of(item);
            const DeclData& data = syntax_tree.decl(id).data;
            if (std::holds_alternative<ConstDecl>(data)) {
                if (const auto symbol =
                        context.queries.declared(module, SymbolKind::constant, id)) {
                    roots.push_back(NeedNode{.kind = NeedKind::constant, .id = symbol->index});
                }
            } else if (const auto* structure = std::get_if<StructId>(&data)) {
                add_field_defaults(context, module, *structure, roots);
            }
        }
    }
    return roots;
}

// The lengths first, whose types the others are checked against.
[[nodiscard]] constexpr int typing_rank(NeedKind kind) noexcept {
    switch (kind) {
        case NeedKind::length_unit:
            return 0;
        case NeedKind::constant_type:
            return 1;
        case NeedKind::constant:
            return 2;
        default:
            return 3;
    }
}

// The places of the members that are preferred first: lengths, then constants, each in diagnostic
// order. An evaluation starts at a length, so what it reaches is typed before it where it can be.
[[nodiscard]] std::vector<std::uint32_t> preferred_order(const Context& context,
                                                         std::span<const NeedNode> members) {
    using Key = std::tuple<int, std::uint32_t, std::size_t, std::uint32_t>;
    std::vector<Key> keys;
    keys.reserve(members.size());
    for (std::uint32_t at = 0; at < members.size(); ++at) {
        const std::optional<CyclePlace> place = cycle_place(context, members[at]);
        keys.emplace_back(typing_rank(members[at].kind), place ? place->module.index : 0,
                          place ? place->at.begin : 0, at);
    }
    std::ranges::sort(keys);
    std::vector<std::uint32_t> order;
    order.reserve(keys.size());
    std::ranges::transform(keys, std::back_inserter(order),
                           [](const Key& key) { return std::get<3>(key); });
    return order;
}

// The arcs among the members, which order numbers; only the hard ones where hard says so.
[[nodiscard]] Graph graph_of(std::span<const NeedNode> members,
                             std::span<const std::vector<NeedArc>* const> arcs,
                             std::span<const std::uint32_t> order, bool hard) {
    using Numbered = std::pair<NeedNode, std::uint32_t>;
    std::vector<Numbered> numbers;  // sorted by node
    numbers.reserve(order.size());
    for (std::uint32_t at = 0; at < order.size(); ++at) {
        numbers.emplace_back(members[order[at]], at);
    }
    std::ranges::sort(numbers);
    Graph graph(order.size());
    for (std::uint32_t at = 0; at < order.size(); ++at) {
        for (const NeedArc& arc : *arcs[order[at]]) {
            if (const auto found = std::ranges::lower_bound(numbers, arc.to, {}, &Numbered::first);
                found != numbers.end() && found->first == arc.to && !(hard && arc.soft)) {
                graph[at].push_back(found->second);
            }
        }
    }
    return graph;
}

// The members of a component in groups, each after those that typing it reads. Among those with no
// such order, what is reached through soft arcs comes first: the search over all arcs lists a
// node after what it reaches, as far as the arcs have no cycle.
[[nodiscard]] std::vector<NeedGroup>
typing_order(const Context& context, std::span<const NeedNode> members,
             std::span<const std::vector<NeedArc>* const> arcs) {
    // One member is a group by itself, broken where it has a hard arc to itself: there is nothing
    // to order.
    if (members.size() == 1) {
        const NeedNode node = members.front();
        std::vector<NeedGroup> alone(1);
        alone.front().members.push_back(node);
        alone.front().broken = std::ranges::any_of(
            *arcs.front(), [node](const NeedArc& arc) { return !arc.soft && arc.to == node; });
        return alone;
    }
    const std::vector<std::uint32_t> preferred = preferred_order(context, members);
    std::vector<std::uint32_t> order;
    order.reserve(members.size());
    for (const std::vector<std::uint32_t>& component :
         strongly_connected(graph_of(members, arcs, preferred, false))) {
        for (const std::uint32_t at : component) {
            order.push_back(preferred[at]);
        }
    }
    const Graph hard = graph_of(members, arcs, order, true);
    std::vector<NeedGroup> groups;
    for (const std::vector<std::uint32_t>& component : strongly_connected(hard)) {
        NeedGroup& group = groups.emplace_back();
        group.broken = is_cycle(hard, component);
        group.members.reserve(component.size());
        for (const std::uint32_t at : component) {
            group.members.push_back(members[order[at]]);
        }
        std::ranges::stable_sort(group.members, {},
                                 [](NeedNode node) { return typing_rank(node.kind); });
    }
    return groups;
}

// Numbers the node and puts it on both stacks.
void enter(NeedSearch& search, NeedNode node, std::vector<NeedArc> arcs) {
    const auto number = static_cast<std::uint32_t>(search.nodes.size());
    search.numbers.insert(need_key(node), number);
    search.nodes.push_back(node);
    search.reached.push_back(
        NeedSearch::Reached{.arcs = std::move(arcs), .next = 0, .lowest = number});
    search.open.push_back(number);
    search.path.push_back(number);
}

void lower(NeedSearch& search, std::uint32_t at, std::uint32_t to) {
    search.reached[at].lowest = std::min(search.reached[at].lowest, to);
}

// Ends the call of the top node, whose lowest its caller takes.
void leave(NeedSearch& search) {
    const std::uint32_t at = search.path.back();
    search.path.pop_back();
    if (!search.path.empty()) {
        lower(search, search.path.back(), search.reached[at].lowest);
    }
}

// Gives each reader a hard arc to what it read early, where it has none, so that the order of the
// component puts that first, and the first node of the component a soft one, so that the search
// reaches it. False where every reader had its arc. Arcs are only added, and there are only so
// many, so typing again ends.
[[nodiscard]] bool learn_arcs(NeedSearch& search, std::uint32_t first, const Misses& missed) {
    std::map<std::uint32_t, std::set<NeedNode>> hard;  // of each reader, by its number
    bool added = false;
    for (const auto& [reader, node] : missed) {
        const std::optional<std::uint32_t> number = search.numbers.find(need_key(reader));
        if (!number) {
            throw std::logic_error{"a node of a component has no number"};
        }
        const std::uint32_t at = *number;
        const auto [known, fresh] = hard.try_emplace(at);
        if (fresh) {
            for (const NeedArc& arc : search.reached[at].arcs) {
                if (!arc.soft) {
                    known->second.insert(arc.to);
                }
            }
        }
        if (!known->second.insert(node).second) {
            continue;
        }
        search.reached[at].arcs.push_back(NeedArc{.to = node});
        if (at != first) {
            search.reached[first].arcs.push_back(NeedArc{.to = node, .soft = true});
        }
        added = true;
    }
    return added;
}

struct CyclePlaces {
    std::optional<CyclePlace> constant;
    std::optional<CyclePlace> length;
    bool holds_unit{};
};

// The first constant and the first length of a cycle in diagnostic order.
[[nodiscard]] CyclePlaces cycle_places(const Context& context, std::span<const NeedNode> members,
                                       bool cyclic) {
    CyclePlaces found;
    for (const NeedNode node : members) {
        found.holds_unit = found.holds_unit || node.kind == NeedKind::length_unit;
        const std::optional<CyclePlace> place = cyclic ? cycle_place(context, node) : std::nullopt;
        if (!place) {
            continue;
        }
        std::optional<CyclePlace>& first =
            place->node.kind == NeedKind::constant ? found.constant : found.length;
        if (!first || comes_before(*place, *first)) {
            first = place;
        }
    }
    return found;
}

void report_cycle(Context& context, const CyclePlaces& places) {
    if (places.constant) {
        const SymbolId symbol{.index = places.constant->node.id};
        // Another group can have said it. What this one adds is only that it is in a signature.
        if (!context.said_cycles.insert(symbol.index).second) {
            context.result.signatures_rejected =
                context.result.signatures_rejected || places.holds_unit;
            return;
        }
        detail::report(context, places.constant->module, kNotConstant, places.constant->at,
                       std::format("`{}` is in a cycle of constants",
                                   names::symbol(context.resolution, symbol).name),
                       places.holds_unit ? Placement::signature : Placement::other);
    } else if (places.length) {
        detail::report(context, places.length->module, kNotConstant, places.length->at,
                       "this length is in a cycle: it needs the declaration that holds it",
                       Placement::signature);
    }
}

}  // namespace

void Walker::await_constants() {
    Context& context = context_;
    for (const NeedNode node : constant_nodes(context)) {
        if (node.kind == NeedKind::constant) {
            ++context.early.pending[node.id];
        } else {
            context.early.unchecked[node.id] = true;
        }
    }
}

void Walker::check_constants() { require_needs(constant_nodes(context_)); }

void Walker::resolve_lengths() {
    Context& context = context_;
    std::vector<NeedNode> roots;
    for (std::uint32_t unit = 0; unit < context.units.size(); ++unit) {
        roots.push_back(NeedNode{.kind = NeedKind::length_unit, .id = unit});
        if (const auto owner = context.units[unit].owner) {
            ++context.early.pending[owner->index];
        }
    }
    require_needs(roots);
}

std::vector<NeedArc> Walker::arcs_of(NeedNode node) {
    std::vector<NeedArc> arcs;
    needs_.arcs(node, arcs);
    // And what typing has shown that it needs.
    for (auto arc = learned_.get().lower_bound({node, NeedNode{}});
         arc != learned_.get().end() && arc->first == node; ++arc) {
        arcs.push_back(NeedArc{.to = arc->second});
    }
    return arcs;
}

// Tarjan's algorithm with its own stack, over arcs that are found as it goes: each component is
// typed after what its nodes need. A component is typed while its nodes are still open, so that a
// need that only its typing shows becomes an arc of its first node, which can join it to what is
// below. Every node that is reached and not typed is open.
void Walker::require_needs(std::span<const NeedNode> roots) {
    // What was read before now was not read by the typing of a node, and is no need of one.
    Context& context = context_;
    context.early.types.clear();
    context.early.defaults.clear();
    context.early.values.clear();

    NeedSearch search;
    for (const NeedNode root : roots) {
        if (!typed_.find(need_key(root))) {
            enter(search, root, arcs_of(root));
        }
        while (!search.path.empty()) {
            const std::uint32_t at = search.path.back();
            NeedSearch::Reached& top = search.reached[at];
            if (top.next < top.arcs.size()) {
                const NeedNode needed = top.arcs[top.next++].to;
                if (typed_.find(need_key(needed))) {
                    continue;
                }
                if (const auto found = search.numbers.find(need_key(needed))) {
                    lower(search, at, *found);
                } else {
                    enter(search, needed, arcs_of(needed));
                }
                continue;
            }
            if (top.lowest == at && !type_component(search, at)) {
                continue;  // typed again once what it missed is, or with it
            }
            leave(search);
        }
    }
}

bool Walker::type_component(NeedSearch& search, std::uint32_t at) {
    const auto first = std::ranges::lower_bound(search.open, at);
    std::vector<NeedNode> members;
    std::vector<const std::vector<NeedArc>*> arcs;
    for (auto member = first; member != search.open.end(); ++member) {
        members.push_back(search.nodes[*member]);
        arcs.push_back(&search.reached[*member].arcs);
    }
    const Misses missed = process_component(typing_order(context_, members, arcs));
    if (learn_arcs(search, at, missed)) {
        missed_ = true;  // and the try is dropped, with all that it reported
        return false;
    }
    // A node is searched only while it is not typed, so none is kept twice.
    for (const NeedNode node : members) {
        typed_.insert(need_key(node), true);
    }
    search.open.erase(first, search.open.end());
    return true;
}

// R12: a cycle of constants is NX0701 once, at the initializer of the first constant on it in
// diagnostic order; a cycle of lengths with no constant, at its first length. Here are the cycles
// of what typing needs: their constants have no value, and one without annotation has no type, so
// that nothing else says it. A cycle of values is one only where the evaluation reads it, which
// reports it. A cycle of defaults alone is none: a default is evaluated only where a constant reads
// it.
//
// Where the typing read what was not typed and is not of a broken group, it gives that, and what it
// wrote is forgotten: the component is to be typed again.
Misses Walker::process_component(std::span<const NeedGroup> groups) {
    Context& context = context_;
    context.written.expressions.clear();
    context.written.types.clear();
    context.written.defaults.clear();
    Misses missed;
    std::vector<NeedNode> members;
    std::vector<NeedNode> released;  // those that are typed, and no longer read early
    // A read of one of a cycle by another shows no need that is not known.
    std::set<NeedNode> cycle;
    for (const NeedGroup& group : groups) {
        members.insert(members.end(), group.members.begin(), group.members.end());
        if (group.broken) {
            cycle.insert(group.members.begin(), group.members.end());
        }
    }
    // A cycle of lengths and defaults alone is said at a constant of the component where it has
    // one: that constant is what reads them.
    std::optional<CyclePlace> reader =
        cycle.empty() ? std::nullopt : cycle_places(context, members, true).constant;
    for (const NeedGroup& group : groups) {
        if (group.broken) {
            CyclePlaces places = cycle_places(context, group.members, true);
            if (!places.constant && places.length) {
                places.constant = std::exchange(reader, std::nullopt);
            }
            report_cycle(context, places);
            declare_broken(group.members, cycle, missed);
        }
        for (const NeedNode node : group.members) {
            type_node(node, !group.broken);
            note_missed(node, cycle, missed);
        }
        // A group that is not broken is one node: what comes after it reads it as typed.
        if (!group.broken) {
            set_pending(group.members, false);
            released.insert(released.end(), group.members.begin(), group.members.end());
        }
    }
    if (missed.empty()) {
        const std::vector<NeedNode> broken{cycle.begin(), cycle.end()};
        set_pending(broken, false);
        released.insert(released.end(), broken.begin(), broken.end());
        evaluate_constants(members, cycle, missed);
    }
    if (!missed.empty()) {
        set_pending(released, true);
        forget(members);
    }
    return missed;
}

// Each when it is first read, or else here, in diagnostic order.
void Walker::evaluate_constants(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                                Misses& missed) {
    std::vector<CyclePlace> constants;
    for (const NeedNode node : members) {
        const std::optional<CyclePlace> place =
            node.kind == NeedKind::constant ? cycle_place(context_, node) : std::nullopt;
        if (place) {
            constants.push_back(*place);
        }
    }
    std::ranges::sort(constants, comes_before);
    for (const CyclePlace& constant : constants) {
        evaluator_.force(SymbolId{.index = constant.node.id});
        note_missed(constant.node, cycle, missed);
    }
}

void Walker::declare_broken(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                            Misses& missed) {
    Context& context = context_;
    // The others of the cycle see the annotations, and no type where there is none.
    for (const NeedNode node : members) {
        const SymbolId symbol{.index = node.id};
        const auto site =
            node.kind == NeedKind::constant ? constant_site(context, symbol) : std::nullopt;
        if (site) {
            context.declared.symbols[symbol.index] =
                site->annotation
                    ? type_of_written(context, site->module, *site->annotation, Placement::other)
                    : of(TypeKind::error);
            note_missed(node, cycle, missed);
        }
    }
}

void Walker::type_node(NeedNode node, bool evaluated) {
    Context& context = context_;
    if (node.kind == NeedKind::length_unit) {
        resolve_unit(context, context.units[node.id]);
    } else if (node.kind == NeedKind::constant) {
        check_constant(SymbolId{.index = node.id}, evaluated);
    } else if (node.kind == NeedKind::constant_type) {
        const auto site = constant_site(context, SymbolId{.index = node.id});
        if (site && site->annotation) {
            context.declared.symbols[node.id] =
                type_of_written(context, site->module, *site->annotation, Placement::other);
        }
    } else if (node.kind == NeedKind::field_default) {
        if (const auto site = default_site(context, SymbolId{.index = node.id})) {
            check_field_default(site->module, site->member, site->value);
        }
    }
}

void Walker::set_pending(std::span<const NeedNode> members, bool pending) {
    Context& context = context_;
    const auto count = [pending](std::uint32_t& left) { pending ? ++left : --left; };
    for (const NeedNode node : members) {
        switch (node.kind) {
            case NeedKind::constant:
                count(context.early.pending[node.id]);
                break;
            case NeedKind::field_default:
                context.early.unchecked[node.id] = pending;
                break;
            case NeedKind::length_unit:
                if (const auto& owner = context.units[node.id].owner) {
                    count(context.early.pending[owner->index]);
                }
                break;
            case NeedKind::constant_type:
            case NeedKind::default_range:
            case NeedKind::unit_group:
                break;  // which type no constant and no default
        }
    }
}

// Enough is forgotten for the component to read again what it read. The try is dropped whatever is
// left, so this does not have to be all.
void Walker::forget(std::span<const NeedNode> members) {
    Context& context = context_;
    for (const auto& [module, expr] : context.written.expressions) {
        ModuleTypes& found = context.result.modules[module.index];
        found.expressions[expr.index].reset();
        found.targets.reset(expr.index);
        found.paths.erase(expr.index);
        found.generic_uses.erase(expr.index);
        sources_[module.index][expr.index] = {};
    }
    for (const auto& [module, type] : context.written.types) {
        context.declared.written[module.index][type.index].reset();
        context.result.modules[module.index].generic_types.erase(type.index);
    }
    for (const SymbolId field : context.written.defaults) {
        evaluator_.forget(field);
    }
    for (const NeedNode node : members) {
        if (node.kind == NeedKind::constant) {
            // The type that the annotation gives stays where it was typed apart.
            if (!typed_.find(need_key({.kind = NeedKind::constant_type, .id = node.id}))) {
                context.declared.symbols[node.id].reset();
            }
            evaluator_.forget(SymbolId{.index = node.id});
        } else if (node.kind == NeedKind::constant_type &&
                   !typed_.find(need_key({.kind = NeedKind::constant, .id = node.id}))) {
            context.declared.symbols[node.id].reset();
        }
    }
}

// What the reader read before it was typed it needs, unless the two are of one cycle.
void Walker::note_missed(NeedNode reader, const std::set<NeedNode>& cycle, Misses& missed) {
    Context& context = context_;
    EarlyReads& early = context.early;
    std::ranges::sort(early.types);
    const auto repeated = std::ranges::unique(early.types);
    early.types.erase(repeated.begin(), repeated.end());
    std::vector<NeedNode> read;
    for (const SymbolId symbol : early.types) {
        needs_.typing(symbol, read);
    }
    for (const SymbolId symbol : early.defaults) {
        read.push_back(NeedNode{.kind = NeedKind::field_default, .id = symbol.index});
    }
    // What led an evaluation to such a read needs what it read, from the next try on.
    const auto node_of = [&context](SymbolId symbol) {
        const bool field =
            names::symbol(context.resolution, symbol).kind == names::SymbolKind::field;
        return NeedNode{.kind = field ? NeedKind::field_default : NeedKind::constant,
                        .id = symbol.index};
    };
    for (const auto& [from, to] : early.values) {
        learned_.get().emplace(node_of(from), node_of(to));
    }
    early.types.clear();
    early.defaults.clear();
    early.values.clear();
    for (const NeedNode node : read) {
        // One that is typed already was not missed. The next try has the arc from the start.
        if (!typed_.find(need_key(node)) && !cycle.contains(node)) {
            learned_.get().emplace(reader, node);
            missed.emplace_back(reader, node);
        }
    }
}

// An annotated constant is checked against its annotation, and one without takes the type of its
// initializer. One with a mistake has no value, so that the mistake is reported once.
void Walker::check_constant(SymbolId constant, bool evaluated) {
    Context& context = context_;
    const std::optional<ConstantSite> site = constant_site(context, constant);
    if (!site) {
        return;
    }
    if (site->annotation) {
        context.declared.symbols[constant.index] =
            type_of_written(context, site->module, *site->annotation, Placement::other);
    }
    const std::size_t reports = context.reports.size();
    body_ = Body{.module = site->module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    std::optional<TypeRef> declared = context.declared.symbols[constant.index];  // its own
    if (site->annotation) {
        const TypeRef expected = declared.value_or(of(TypeKind::error));
        push(site->init, expected);
        run();
        require(type_of(site->init), expected, span_of(site->init), kTypeMismatch);
    } else {
        push_sources(std::array{site->init});
        run();
        push(site->init, untyped_expected(site->init));
        run();
        if (!declared) {
            declared = type_of(site->init);
            context.declared.symbols[constant.index] = *declared;
        }
    }
    check_handling(context_, site->module, FnBody{site->init});
    const bool sound = evaluated && reports == context.reports.size();
    evaluator_.declare(constant, site->module, sound ? std::optional{site->init} : std::nullopt,
                       declared.value_or(of(TypeKind::error)));
}

std::expected<std::uint64_t, TypeKind> Walker::array_length(ModuleId module, ExprId length,
                                                            Placement placement) {
    Context& context = context_;
    // In a body, the statement has typed the length, and this is in the middle of its walk.
    const Body outer = body_;
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = outer.self_type,
                 .kind = BodyKind::constant};
    const std::size_t reports = context.reports.size();
    if (!tables().expressions[length.index]) {
        push_sources(std::array{length});
        run();
        push(length, of(TypeKind::usize));
        run();
    }
    const TypeRef type = type_of(length);
    require(type, of(TypeKind::usize), span_of(length), kTypeMismatch);
    check_handling(context_, module, FnBody{length});
    std::optional<std::uint64_t> result;
    bool left_open = false;
    // One whose typing reported is not evaluated, so that the mistake is reported once.
    const bool sound = reports == context.reports.size() &&
                       !context.mistyped_lengths.contains({module.index, length.index});
    if (sound && goes_with(type, of(TypeKind::usize))) {
        if (const auto value = evaluator_.evaluate(module, length, of(TypeKind::usize))) {
            result = evaluator_.as_unsigned(*value);
        } else {
            left_open = evaluator_.left_open();
        }
    }
    // One that reads what has no type has no value and is not reported here, its own report says
    // so: the array that it makes is handed_off, as the value that it reads is.
    if (!result && !left_open && !context.failed_length) {
        context.failed_length.emplace(module, span_of(length));
    }
    // What is wrong with a length in a signature is wrong with the signature (plan decision D6).
    if (placement == Placement::signature && context.reports.size() != reports) {
        context.result.signatures_rejected = true;
    }
    body_ = outer;
    if (!result) {
        return std::unexpected{left_open ? TypeKind::handed_off : TypeKind::error};
    }
    return *result;
}

bool Walker::awaits_lengths(const StmtWork& work, TypeId written) {
    const Context& context = context_;
    std::vector<ExprId> lengths;
    std::vector<TypeId> types{written};
    while (!types.empty()) {
        const TypeId type = types.back();
        types.pop_back();
        if (context.declared.written[body_.module.index][type.index]) {
            continue;
        }
        const auto& data = syntax().type(type).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            types.push_back(array->element);
            if (!is_literal_length(syntax(), array->length) &&
                !tables().expressions[array->length.index]) {
                lengths.push_back(array->length);
            }
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            std::ranges::copy(syntax().list(named->type_args), std::back_inserter(types));
        }
    }
    if (lengths.empty()) {
        return false;
    }
    work_.emplace_back(work);
    for (const ExprId length : lengths) {
        work_.emplace_back(LengthWork{.length = length, .reports = std::nullopt});
    }
    return true;
}

void Walker::step(const LengthWork& work) {
    Context& context = context_;
    if (!work.reports) {
        work_.emplace_back(LengthWork{.length = work.length, .reports = context.reports.size()});
        push(work.length, of(TypeKind::usize));
    } else if (*work.reports != context.reports.size()) {
        context.mistyped_lengths.emplace(body_.module.index, work.length.index);
    }
}

void Walker::check_assert(ModuleId module, DeclId id, const ComptimeAssert& asserted) {
    const Context& context = context_;
    const std::size_t reports = context.reports.size();
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    push_sources(std::array{asserted.condition});
    run();
    push(asserted.condition, of(TypeKind::boolean));
    run();
    require_condition(asserted.condition);
    check_handling(context_, module, FnBody{asserted.condition});
    if (reports == context.reports.size()) {
        verify_assert(asserted.condition, syntax().span(syntax().decl(id).span));
    }
}

// NX0703 at the comptime that begins the assert.
void Walker::verify_assert(ExprId condition, Span at) {
    const auto value = evaluator_.evaluate(body_.module, condition, of(TypeKind::boolean));
    // One that reads what has no type has no value, and is not reported again.
    if (value && evaluator_.is_false(*value)) {
        constexpr std::uint32_t kKeywordLength = 8;  // comptime
        report(kAssertFalse,
               Span{.file = at.file, .begin = at.begin, .end = at.begin + kKeywordLength},
               "the condition of this `comptime assert` is false");
    }
}

}  // namespace nex::analysis::detail
