// A cycle of containment is a strongly connected component of a graph. The graph of what
// declarations hold has a node for each type as well as for each declaration, so that a type that
// many fields hold is walked once.
#include "analysis/containment.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/context.hpp"
#include "analysis/flat_map.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;

[[nodiscard]] std::span<const Held> members_of(const Nominals& nominals,
                                               const Nominal& nominal) noexcept {
    return std::span{nominals.members}.subspan(nominal.first_member, nominal.member_count);
}

// Gives visit each type argument of the type, in order, after its position.
template <std::invocable<std::size_t, TypeRef> Visit>
void for_each_argument(const TypeTable& types, TypeRef type, const Visit& visit) {
    const ListNode list = types.list_node(types.get(type).arguments);
    if (list.height == 0) {
        for (std::size_t at = 0; at < list.count; ++at) {
            visit(at, value_at(list, at));
        }
        return;
    }
    for (std::size_t at = 0; const TypeRef argument : types.arguments(type)) {
        visit(at++, argument);
    }
}

// An arc of the graph of what is held: from a declaration to the type of a field or a payload, from
// a type to one of its arguments, or from a struct or enum type to its declaration.
struct Link {
    std::uint32_t holder{};
    std::uint32_t held{};
    // Of an argument of a struct or enum: the generic parameter that it is given for. The link
    // counts where the declaration holds that parameter by value.
    CompactOptional<std::uint32_t> parameter;
    bool by_value{};  // not through a view or a Vec
};

// The links by a number that some of them have, such as the node that is held.
class LinkIndex {
public:
    LinkIndex() = default;

    // number_of gives the number of a link, which is below count, or none.
    template <std::invocable<const Link&> NumberOf>
    LinkIndex(std::span<const Link> links, std::size_t count, const NumberOf& number_of)
        : begins_(count + 1) {
        for (const Link& link : links) {
            if (const CompactOptional<std::uint32_t> number = number_of(link)) {
                ++begins_[*number];
            }
        }
        // Each number is made the end of its links, and then moved to their begin as they are
        // placed, the last one first.
        std::uint32_t end = 0;
        for (std::uint32_t& begin : begins_) {
            end += begin;
            begin = end;
        }
        links_.resize(end);
        for (const Link& link : links | std::views::reverse) {
            if (const CompactOptional<std::uint32_t> number = number_of(link)) {
                links_[--begins_[*number]] = link;
            }
        }
    }

    // The links that have the number, in the order given.
    [[nodiscard]] std::span<const Link> of(std::uint32_t number) const noexcept {
        const std::uint32_t begin = begins_[number];
        return std::span{links_}.subspan(begin, begins_[number + 1] - begin);
    }

private:
    std::vector<std::uint32_t> begins_;  // by number, and the end of the last one
    std::vector<Link> links_;
};

// What the structs and enums hold, in one graph for all that is asked of it. Its nodes are the
// declarations, in the order given, and then the types of the table, by their numbers. The table
// and the declarations must outlive it, and no type may be made while it is used.
class HeldTypes {
public:
    // symbols: how many symbols the package has.
    HeldTypes(const TypeTable& types, const Nominals& nominals, std::size_t symbols)
        : types_{types}, nominals_{nominals}, declaration_of_(symbols), reached_(types.size()) {
        const std::span<const Nominal> declarations = nominals.declarations;
        first_parameter_.reserve(declarations.size() + 1);
        std::uint32_t parameters = 0;
        for (std::uint32_t number = 0; number < declarations.size(); ++number) {
            const Nominal& nominal = declarations[number];
            declaration_of_[nominal.symbol.index] = number;
            first_parameter_.push_back(parameters);
            parameters += static_cast<std::uint32_t>(types.arity(nominal.self));
        }
        first_parameter_.push_back(parameters);
        held_parameters_.resize(parameters);

        const std::vector<Link> links = links_of_all();
        by_held_ = LinkIndex{links, node_count(),
                             [](const Link& link) noexcept { return std::optional{link.held}; }};
        if (parameters != 0) {
            find_held_parameters(links);
        }
    }

    // The generic parameters that the declarations hold by value, by their position in each: the
    // least set that is closed under arrays, Option, Result and the structs and enums that hold
    // parameters of their own.
    [[nodiscard]] std::set<std::pair<SymbolId, std::size_t>> parameters() const {
        std::set<std::pair<SymbolId, std::size_t>> found;
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            const std::uint32_t first = first_parameter_[number];
            for (std::uint32_t at = first; at < first_parameter_[number + 1]; ++at) {
                if (held_parameters_[at]) {
                    found.emplace(nominals_.get().declarations[number].symbol, at - first);
                }
            }
        }
        return found;
    }

    // The declarations that hold a type of a kind that is sought in a field or a payload, or a type
    // that holds one or names a struct or enum that does. Of a struct or enum, only the type
    // arguments that it holds by value are looked at.
    // Whether a declaration holds a type of a sought kind at all.
    [[nodiscard]] bool reaches(bool (*sought)(TypeKind)) const {
        return std::ranges::any_of(
            std::views::iota(std::size_t{0}, reached_.size()), [this, sought](std::size_t index) {
                const TypeRef type{.index = static_cast<std::uint32_t>(index)};
                return reached_[index] && sought(types_.get().get(type).kind);
            });
    }

    [[nodiscard]] std::set<SymbolId> holders_of(bool (*sought)(TypeKind)) const {
        std::vector<bool> holds(node_count());
        std::vector<std::uint32_t> pending;
        const auto reach = [&holds, &pending](std::uint32_t node) {
            if (!holds[node]) {
                holds[node] = true;
                pending.push_back(node);
            }
        };
        for (std::uint32_t index = 0; index < reached_.size(); ++index) {
            const TypeRef type{.index = index};
            if (reached_[index] && sought(types_.get().get(type).kind)) {
                reach(node_of(type));
            }
        }
        while (!pending.empty()) {
            const std::uint32_t node = pending.back();
            pending.pop_back();
            for (const Link& link : by_held_.of(node)) {
                if (counts(link)) {
                    reach(link.holder);
                }
            }
        }
        std::set<SymbolId> found;
        for (std::uint32_t index = 0; index < declaration_of_.size(); ++index) {
            const CompactOptional<std::uint32_t> number = declaration_of_[index];
            if (number && holds[*number]) {
                found.emplace_hint(found.end(), SymbolId{.index = index});
            }
        }
        return found;
    }

    // R8: the graph of what is held by value, without the arcs of the nodes that lead to no cycle.
    // nullopt where there is no cycle, as in every program that is accepted.
    [[nodiscard]] std::optional<Graph> cycles() const {
        const std::vector<std::uint32_t> left = links_to_cycles();
        if (std::ranges::all_of(left, [](std::uint32_t links) { return links == 0; })) {
            return std::nullopt;
        }
        Graph graph(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            if (left[node] == 0) {
                continue;
            }
            for (const Link& link : by_held_.of(node)) {
                if (holds_by_value(link)) {
                    graph[link.holder].push_back(node);
                }
            }
        }
        return graph;
    }

    [[nodiscard]] std::uint32_t node_of(TypeRef type) const noexcept {
        return static_cast<std::uint32_t>(declaration_count()) + type.index;
    }

private:
    // That a type holds a generic parameter, and the fact about the same type that was found before
    // it.
    struct Fact {
        std::uint32_t node{};
        std::uint32_t parameter{};
        CompactOptional<std::uint32_t> previous;
    };

    [[nodiscard]] std::size_t declaration_count() const noexcept {
        return nominals_.get().declarations.size();
    }

    [[nodiscard]] std::size_t node_count() const noexcept {
        return declaration_count() + reached_.size();
    }

    [[nodiscard]] bool counts(const Link& link) const {
        return !link.parameter || held_parameters_[*link.parameter];
    }

    [[nodiscard]] bool holds_by_value(const Link& link) const {
        return link.by_value && counts(link);
    }

    // By node: how many of its links by value lead to a cycle or to a node that leads to one. A
    // node with no such link is on no cycle, and its holders are looked at without it.
    [[nodiscard]] std::vector<std::uint32_t> links_to_cycles() const {
        std::vector<std::uint32_t> left(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            for (const Link& link : by_held_.of(node)) {
                left[link.holder] += holds_by_value(link) ? 1U : 0U;
            }
        }
        std::vector<std::uint32_t> ended;
        ended.reserve(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            if (left[node] == 0) {
                ended.push_back(node);
            }
        }
        for (std::size_t next = 0; next < ended.size(); ++next) {
            for (const Link& link : by_held_.of(ended[next])) {
                if (holds_by_value(link) && --left[link.holder] == 0) {
                    ended.push_back(link.holder);
                }
            }
        }
        return left;
    }

    // Reaches every part of every type that a declaration holds.
    [[nodiscard]] std::vector<Link> links_of_all() {
        const Nominals& nominals = nominals_;
        std::vector<Link> links;
        links.reserve(nominals.members.size() + types_.get().size());
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            for (const Held& member : members_of(nominals, nominals.declarations[number])) {
                reached_[member.type.index] = true;
                links.push_back(Link{.holder = number,
                                     .held = node_of(member.type),
                                     .parameter = {},
                                     .by_value = true});
            }
        }
        // A type is made after its arguments, so one that is reached is reached before its turn.
        for (auto index = static_cast<std::uint32_t>(reached_.size()); index-- > 0;) {
            if (reached_[index]) {
                add_links(TypeRef{.index = index}, links);
            }
        }
        return links;
    }

    void add_links(TypeRef type, std::vector<Link>& links) {
        const TypeData& data = types_.get().get(type);
        const std::uint32_t node = node_of(type);
        const CompactOptional<std::uint32_t> named =
            data.symbol ? declaration_of_[data.symbol->index] : std::nullopt;
        if (named) {
            links.push_back(
                Link{.holder = node, .held = *named, .parameter = {}, .by_value = true});
        }
        const bool by_value = named || data.kind == TypeKind::array ||
                              data.kind == TypeKind::option || data.kind == TypeKind::result;
        for_each_argument(types_, type, [&](std::size_t position, TypeRef argument) {
            CompactOptional<std::uint32_t> parameter;
            if (named) {
                parameter = first_parameter_[*named] + static_cast<std::uint32_t>(position);
            }
            reached_[argument.index] = true;
            links.push_back(Link{.holder = node,
                                 .held = node_of(argument),
                                 .parameter = parameter,
                                 .by_value = by_value});
        });
    }

    // A fact is a type and a parameter that it holds, and each one moves to the holders of the type
    // once.
    void find_held_parameters(std::span<const Link> links) {
        const LinkIndex by_parameter{links, held_parameters_.size(),
                                     [](const Link& link) noexcept { return link.parameter; }};
        std::vector<Fact> facts;
        std::vector<CompactOptional<std::uint32_t>> last_fact(node_count());
        FlatMap<2, bool> known;
        const auto add = [&](std::uint32_t node, std::uint32_t parameter) {
            if (!known.find({node, parameter})) {
                known.insert({node, parameter}, true);
                const auto number = static_cast<std::uint32_t>(facts.size());
                facts.push_back(
                    Fact{.node = node, .parameter = parameter, .previous = last_fact[node]});
                last_fact[node] = number;
            }
        };
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            for_each_argument(types_, nominals_.get().declarations[number].self,
                              [&](std::size_t position, TypeRef parameter) {
                                  add(node_of(parameter), first_parameter_[number] +
                                                              static_cast<std::uint32_t>(position));
                              });
        }
        for (std::size_t next = 0; next < facts.size(); ++next) {
            const auto [node, parameter, previous] = facts[next];
            for (const Link& link : by_held_.of(node)) {
                if (link.holder >= declaration_count()) {
                    if (link.by_value && counts(link)) {
                        add(link.holder, parameter);
                    }
                    continue;
                }
                // The type of a member: a parameter of its declaration that it holds is held.
                if (parameter < first_parameter_[link.holder] ||
                    parameter >= first_parameter_[link.holder + 1] || held_parameters_[parameter]) {
                    continue;
                }
                held_parameters_[parameter] = true;
                // Every type of the declaration holds from now on what its argument does.
                for (const Link& instance : by_parameter.of(parameter)) {
                    for (CompactOptional<std::uint32_t> at = last_fact[instance.held]; at;) {
                        const Fact fact = facts[*at];
                        add(instance.holder, fact.parameter);
                        at = fact.previous;
                    }
                }
            }
        }
    }

    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<const Nominals> nominals_;
    std::vector<CompactOptional<std::uint32_t>> declaration_of_;  // by SymbolId
    // The generic parameters of all declarations are numbered in one row. By declaration: the first
    // of its own, and then the number of all.
    std::vector<std::uint32_t> first_parameter_;
    std::vector<bool> held_parameters_;  // by that number
    std::vector<bool> reached_;          // by TypeRef: a declaration holds it, by value or not
    LinkIndex by_held_;
};

// One NX0401 for each cycle of containment, in its first declaration, at the first field or payload
// type that leads on round it.
void report_containment(Context& context, const HeldTypes& held_types, const Nominals& nominals) {
    const std::optional<Graph> graph = held_types.cycles();
    if (!graph) {
        return;
    }
    const Components components = strongly_connected(*graph);
    std::vector<std::size_t> component_of(graph->size());
    for (std::size_t index = 0; index < components.size(); ++index) {
        for (const std::uint32_t node : components[index]) {
            component_of[node] = index;
        }
    }
    for (const std::vector<std::uint32_t>& component : components) {
        if (!is_cycle(*graph, component)) {
            continue;
        }
        // Types hold only smaller types, so a cycle has a declaration, and declarations are the
        // least nodes.
        const std::uint32_t first = std::ranges::min(component);
        const Nominal& nominal = nominals.declarations[first];
        const std::span<const Held> members = members_of(nominals, nominal);
        const auto leading = std::ranges::find_if(members, [&](const Held& held) {
            return component_of[held_types.node_of(held.type)] == component_of[first];
        });
        if (leading == members.end()) {
            continue;  // cannot happen: every arc of a declaration is one of its members
        }
        report(context, nominal.module, kTypeMismatch, leading->at,
               std::format("`{}` contains itself by value",
                           names::symbol(context.resolution, nominal.symbol).name),
               Placement::signature);
    }
}

[[nodiscard]] constexpr bool is_borrowable(TypeKind kind) noexcept {
    using enum TypeKind;
    switch (kind) {
        case view:
        case view_mut:
        case str:
        case array:
        case vec:
        case string:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] constexpr bool is_view(TypeKind kind) noexcept {
    return kind == TypeKind::view || kind == TypeKind::view_mut || kind == TypeKind::str;
}

// What makes a type one that holds an owner: an owner, or an allocator that one can come from.
[[nodiscard]] constexpr bool is_owner(TypeKind kind) noexcept {
    return kind == TypeKind::vec || kind == TypeKind::string || kind == TypeKind::allocator;
}

}  // namespace

void check_containment(Context& context, Nominals& nominals) {
    // The cycles of containment are reported in diagnostic order.
    std::ranges::sort(nominals.declarations, {}, [&context](const Nominal& nominal) {
        return std::pair{
            nominal.module.index,
            names::symbol(context.resolution, nominal.symbol).name_span.value_or(Span{}).begin};
    });
    const HeldTypes held{context.result.types, nominals, context.declared.symbols.size()};
    report_containment(context, held, nominals);
    context.result.storage = StorageHolders{.borrowable = held.holders_of(is_borrowable),
                                            .parameters = held.parameters()};
    context.declared.view_holders = held.holders_of(is_view);
    if (held.reaches(is_owner)) {
        context.declared.owner_holders = held.holders_of(is_owner);
    }
}

}  // namespace nex::analysis::detail
