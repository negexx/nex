// What typing an array length needs is read from the names that are used, before anything is
// typed. Every walk is iterative, and the graphs are linear in the uses of the package.
#include "analysis/lengths.hpp"

#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// The offsets, by module and in order, of the written types that need an evaluated length: an
// array type with one, and a name of an alias that is typed late.
[[nodiscard]] std::vector<std::vector<std::uint32_t>>
evaluated_types(const Context& context, const std::set<SymbolId>& late_aliases) {
    std::vector<std::vector<std::uint32_t>> all;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        std::vector<std::uint32_t>& offsets = all.emplace_back();
        for (std::uint32_t at = 0; at < syntax.type_count(); ++at) {
            const TypeId id{.index = at};
            const TypeNode& type = syntax.type(id);
            bool evaluated = false;
            if (const auto* array = std::get_if<ArrayType>(&type.data)) {
                evaluated = !is_literal_length(syntax, array->length);
            } else if (!late_aliases.empty() && std::holds_alternative<NamedType>(type.data)) {
                const std::optional<SymbolId> named = context.queries.written_type(module, id);
                evaluated = named && late_aliases.contains(*named);
            }
            if (evaluated) {
                offsets.push_back(type.span.begin);
            }
        }
        std::ranges::sort(offsets);
    }
    return all;
}

// The item that holds an offset or declares a symbol. The items are in diagnostic order, which is
// that of the sources.
class ItemIndex {
public:
    ItemIndex(const Context& context, std::span<const Item> items)
        : context_{context}, items_{items}, first_(context.package.get().modules.size() + 1) {
        for (std::size_t at = 0; at < items.size(); ++at) {
            first_[items[at].module.index + 1] = at + 1;
        }
        for (std::size_t at = 1; at < first_.size(); ++at) {
            first_[at] = std::max(first_[at], first_[at - 1]);
        }
    }

    [[nodiscard]] std::optional<std::uint32_t> at(ModuleId module, std::uint32_t offset) const {
        const auto module_items =
            items_.subspan(first_[module.index], first_[module.index + 1] - first_[module.index]);
        const auto after = std::ranges::upper_bound(
            module_items, offset, {}, [](const Item& item) { return item.span.begin; });
        if (after == module_items.begin() || offset >= std::prev(after)->span.end) {
            return std::nullopt;
        }
        const auto within = std::ranges::distance(module_items.begin(), std::prev(after));
        return static_cast<std::uint32_t>(first_[module.index] + static_cast<std::size_t>(within));
    }

    [[nodiscard]] std::optional<std::uint32_t> of(SymbolId symbol) const {
        const Context& context = context_;
        const names::Symbol& named = names::symbol(context.resolution, symbol);
        if (!named.module || !named.name_span) {
            return std::nullopt;
        }
        return at(*named.module, named.name_span->begin);
    }

private:
    std::reference_wrapper<const Context> context_;
    std::span<const Item> items_;
    std::vector<std::size_t> first_;  // by module, and one past the last
};

// Calls visit with the symbol of every name that is used in the range.
void for_each_use(const Context& context, ModuleId module, Span range,
                  const std::function<void(SymbolId)>& visit) {
    for (const names::NameUse& use : uses_within(context, module, range)) {
        if (const auto* resolved = std::get_if<names::Resolved>(&use.outcome)) {
            visit(resolved->symbol);
        }
    }
}

// Whether a use of the symbol can need a declaration to be typed: a parameter, a local or a
// generic parameter is part of the declaration that names it.
[[nodiscard]] constexpr bool is_declaration(SymbolKind kind) noexcept {
    using enum SymbolKind;
    return kind == function || kind == method || kind == struct_type || kind == enum_type ||
           kind == type_alias || kind == constant || kind == enum_case;
}

}  // namespace

bool is_literal_length(const SyntaxTree& syntax, ExprId length) noexcept {
    const ExprNode* node = &syntax.expr(length);
    while (const auto* parenthesized = std::get_if<Paren>(&node->data)) {
        node = &syntax.expr(parenthesized->inner);
    }
    const auto* literal = std::get_if<Literal>(&node->data);
    return literal != nullptr && literal->kind == LiteralKind::integer;
}

std::vector<Item> package_items(const Context& context, const std::set<SymbolId>& late_aliases) {
    const std::vector<std::vector<std::uint32_t>> evaluated =
        evaluated_types(context, late_aliases);
    std::vector<Item> items;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        const std::vector<std::uint32_t>& offsets = evaluated[index];
        for (const DeclId item : syntax.items()) {
            const DeclId id = syntax.declaration_of(item);
            const LocalSpan span = syntax.decl(id).span;
            const auto found = std::ranges::lower_bound(offsets, span.begin);
            items.push_back(Item{.module = module,
                                 .id = id,
                                 .span = span,
                                 .late = found != offsets.end() && *found < span.end});
        }
    }
    return items;
}

// An item has two nodes: its declaration, which needs what its lengths name and the aliases that
// it names, and its whole, which is its declaration and all that it names, as typing an expression
// that names it can need. So types that name each other make no cycle of declarations.
std::vector<std::uint32_t> needed_order(const Context& context, std::span<const Item> items,
                                        const std::set<SymbolId>& late_aliases) {
    const ItemIndex index_of{context, items};
    const auto declaration = [](std::uint32_t item) { return 2 * item; };
    const auto whole = [](std::uint32_t item) { return (2 * item) + 1; };
    Graph graph(2 * items.size());
    for (std::uint32_t at = 0; at < items.size(); ++at) {
        const Item& item = items[at];
        graph[whole(at)].push_back(declaration(at));
        const Span span = tree(context, item.module).span(item.span);
        for_each_use(context, item.module, span, [&](SymbolId symbol) {
            if (const std::optional<std::uint32_t> named = index_of.of(symbol)) {
                graph[whole(at)].push_back(whole(*named));
                if (late_aliases.contains(symbol)) {
                    graph[declaration(at)].push_back(declaration(*named));
                }
            }
        });
    }
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (std::uint32_t type = 0; type < syntax.type_count(); ++type) {
            const TypeNode& node = syntax.type(TypeId{.index = type});
            const auto* array = std::get_if<ArrayType>(&node.data);
            if (array == nullptr || is_literal_length(syntax, array->length)) {
                continue;
            }
            const std::optional<std::uint32_t> owner = index_of.at(module, node.span.begin);
            if (!owner) {
                continue;
            }
            const Span length = syntax.span(syntax.expr(array->length).span);
            for_each_use(context, module, length, [&](SymbolId symbol) {
                if (const std::optional<std::uint32_t> named = index_of.of(symbol)) {
                    graph[declaration(*owner)].push_back(whole(*named));
                }
            });
        }
    }

    std::vector<std::uint32_t> order;
    for (std::vector<std::uint32_t> component : strongly_connected(graph)) {
        std::ranges::sort(component);
        for (const std::uint32_t node : component) {
            if (node % 2 == 0 && items[node / 2].late) {
                order.push_back(node / 2);
            }
        }
    }
    return order;
}

// Unlike the order, only what is certainly needed is an arc here: a constant needs every
// declaration that it names, and a declaration what its lengths name and the aliases that it
// names. The cycles of constants alone are reported with the constants.
void report_length_cycles(Context& context, std::span<const Item> items,
                          const std::set<SymbolId>& late_aliases) {
    if (context.signature_lengths.empty()) {
        return;
    }
    const ItemIndex index_of{context, items};
    const auto is_constant = [&](std::uint32_t at) {
        const Item& item = items[at];
        return std::holds_alternative<ConstDecl>(tree(context, item.module).decl(item.id).data);
    };
    const auto item_of = [&](SymbolId symbol) -> std::optional<std::uint32_t> {
        if (!is_declaration(names::symbol(context.resolution, symbol).kind)) {
            return std::nullopt;
        }
        return index_of.of(symbol);
    };
    Graph graph(items.size());
    const auto needs = [&](std::uint32_t from, SymbolId symbol) {
        const std::optional<std::uint32_t> named = item_of(symbol);
        if (named && (items[*named].late || is_constant(*named))) {
            graph[from].push_back(*named);
        }
    };
    const auto length_span = [&context](const SignatureLength& at) {
        const SyntaxTree& syntax = tree(context, at.module);
        return syntax.span(syntax.expr(at.length).span);
    };
    for (std::uint32_t at = 0; at < items.size(); ++at) {
        const Item& item = items[at];
        const bool constant = is_constant(at);
        if (!constant && !item.late) {
            continue;
        }
        const Span span = tree(context, item.module).span(item.span);
        for_each_use(context, item.module, span, [&](SymbolId symbol) {
            if (constant || late_aliases.contains(symbol)) {
                needs(at, symbol);
            }
        });
    }
    for (const SignatureLength& length : context.signature_lengths) {
        for_each_use(context, length.module, length_span(length),
                     [&](SymbolId symbol) { needs(length.item, symbol); });
    }

    const std::vector<std::vector<std::uint32_t>> components = strongly_connected(graph);
    std::vector<std::size_t> component_of(graph.size());
    for (std::size_t index = 0; index < components.size(); ++index) {
        for (const std::uint32_t node : components[index]) {
            component_of[node] = index;
        }
    }
    // The first length on each cycle, in diagnostic order.
    std::ranges::sort(context.signature_lengths, {}, [&](const SignatureLength& length) {
        return std::pair{length.module.index, length_span(length).begin};
    });
    std::vector<bool> reported(components.size());
    for (const SignatureLength& length : context.signature_lengths) {
        const std::size_t component = component_of[length.item];
        if (reported[component] || !is_cycle(graph, components[component])) {
            continue;
        }
        bool closes = false;
        for_each_use(context, length.module, length_span(length), [&](SymbolId symbol) {
            const std::optional<std::uint32_t> named = item_of(symbol);
            closes = closes || (named && component_of[*named] == component);
        });
        if (closes) {
            reported[component] = true;
            report(context, length.module, kNotConstant, length_span(length),
                   "this length is in a cycle: it needs the declaration that holds it",
                   Placement::signature);
        }
    }
}

}  // namespace nex::analysis::detail
