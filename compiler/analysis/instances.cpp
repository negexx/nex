// The instance step (slice 6 spec, Instances): after the bodies are checked, the generic functions,
// methods, structs and enums that the code outside generics reaches, with the type arguments that
// it reaches them with, and the listing of them. Nothing is generated and nothing is checked
// again: the step reads the uses that the checker recorded and substitutes the arguments of the
// uses inside an instance with what the instance binds.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis {

namespace detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// A use that the checker recorded, and where it stands: a call, a literal or a case (an
// expression), or a written type.
struct Located {
    ModuleId module;
    Span span;
    bool written{};  // a written type, else an expression
    std::uint32_t id{};
    GenericUse use;
    bool varies{};  // its arguments mention a type parameter, so an instance changes them
};

// A generic function, method, struct or enum, and the source that its declaration covers. What
// stands inside it is reached only with an instance of it.
struct Region {
    Span span;
    SymbolId symbol;
};

// The uses inside one region, in source order.
struct RegionUses {
    std::vector<Located> uses;
    bool expanded{};  // the first instance has been given all of them
};

// The uses of a module, in source order: by where they begin, the shorter first, so that a use
// inside another is before it.
[[nodiscard]] std::vector<Located> uses_of(const Context& context, ModuleId module) {
    const SyntaxTree& syntax = tree(context, module);
    const ModuleTypes& tables = context.result.modules[module.index];
    const TypeTable& types = context.result.types;
    std::vector<Located> found;
    found.reserve(tables.generic_uses.size() + tables.generic_types.size());
    const auto add = [&](Span span, bool written, std::uint32_t id, const GenericUse& use) {
        found.push_back(Located{
            .module = module,
            .span = span,
            .written = written,
            .id = id,
            .use = use,
            .varies =
                types.mentions_generic(use.type_arguments) || types.mentions_generic(use.arguments),
        });
    };
    for (const auto& [id, use] : tables.generic_uses) {
        add(syntax.span(syntax.expr(ExprId{.index = id}).span), false, id, use);
    }
    for (const auto& [id, use] : tables.generic_types) {
        add(syntax.span(syntax.type(TypeId{.index = id}).span), true, id, use);
    }
    std::ranges::sort(found, {}, [](const Located& at) {
        return std::tuple{at.span.begin, at.span.end, at.written, at.id};
    });
    return found;
}

// Where the regions of one module are collected, and what they are collected from.
struct RegionScan {
    std::reference_wrapper<const Context> context;
    ModuleId module;
    std::reference_wrapper<const SyntaxTree> syntax;
    std::vector<Region> found;
};

void add_region(RegionScan& scan, std::optional<SymbolId> symbol, LocalSpan span) {
    if (symbol) {
        scan.found.push_back(Region{.span = scan.syntax.get().span(span), .symbol = *symbol});
    }
}

[[nodiscard]] bool has_generics(const SyntaxTree& syntax, FnId fn) {
    return !syntax.list(syntax.fn(fn).signature.generics).empty();
}

void add_function_region(RegionScan& scan, FnId fn, LocalSpan span) {
    if (const auto signature = scan.context.get().queries.function(scan.module, fn)) {
        add_region(scan, signature->symbol, span);
    }
}

// The methods of a struct or an impl: all of them where the owner is generic, else those with type
// parameters of their own.
void add_method_regions(RegionScan& scan, const auto& members, bool generic_owner) {
    for (const MemberId member : members) {
        const auto* method = std::get_if<MethodDecl>(&scan.syntax.get().member(member).data);
        if (method != nullptr && (generic_owner || has_generics(scan.syntax, method->fn))) {
            add_function_region(scan, method->fn, scan.syntax.get().member(member).span);
        }
    }
}

void add_struct_regions(RegionScan& scan, StructId structure, LocalSpan span) {
    const StructDecl& declaration = scan.syntax.get().struct_decl(structure);
    const bool generic = !scan.syntax.get().list(declaration.generics).empty();
    if (generic) {
        add_region(
            scan,
            scan.context.get().queries.declared(scan.module, SymbolKind::struct_type, structure),
            span);
    }
    add_method_regions(scan, scan.syntax.get().list(declaration.members), generic);
}

// Notes an item, and the methods that it holds.
void add_item_regions(RegionScan& scan, const DeclNode& node) {
    if (const auto* fn = std::get_if<FnId>(&node.data)) {
        if (has_generics(scan.syntax, *fn)) {
            add_function_region(scan, *fn, node.span);
        }
    } else if (const auto* structure = std::get_if<StructId>(&node.data)) {
        add_struct_regions(scan, *structure, node.span);
    } else if (const auto* enumeration = std::get_if<EnumId>(&node.data)) {
        if (!scan.syntax.get().list(scan.syntax.get().enum_decl(*enumeration).generics).empty()) {
            add_region(scan,
                       scan.context.get().queries.declared(scan.module, SymbolKind::enum_type,
                                                           *enumeration),
                       node.span);
        }
    } else if (const auto* impl = std::get_if<ImplId>(&node.data)) {
        add_method_regions(scan, scan.syntax.get().list(scan.syntax.get().impl_decl(*impl).methods),
                           false);
    }
}

// The generic regions of a module, by where they begin, the outer first: a function with type
// parameters, a struct or enum with them, and a method of such a struct or with type parameters of
// its own.
[[nodiscard]] std::vector<Region> regions_of(const Context& context, ModuleId module) {
    const SyntaxTree& syntax = tree(context, module);
    RegionScan scan{.context = context, .module = module, .syntax = syntax, .found = {}};
    for (const DeclId item : syntax.items()) {
        add_item_regions(scan, syntax.decl(syntax.declaration_of(item)));
    }
    std::vector<Region> regions = std::move(scan.found);
    std::ranges::sort(regions, [](const Region& one, const Region& other) {
        return one.span.begin != other.span.begin ? one.span.begin < other.span.begin
                                                  : one.span.end > other.span.end;
    });
    return regions;
}

}  // namespace

std::optional<Instance> Walker::instance_of(const GenericUse& use) {
    const TypeTable& types = type_table();
    const auto concrete = [&types](ListRef list) {
        return !types.has_error(list) && !types.has_handed_off(list) &&
               !types.mentions_generic(list);
    };
    if (!concrete(use.type_arguments) || !concrete(use.arguments)) {
        return std::nullopt;
    }
    Context& context = context_;
    if (!context.declared.interface_methods.contains(use.declaration)) {
        return Instance{.declaration = use.declaration,
                        .type_arguments = use.type_arguments,
                        .arguments = use.arguments};
    }
    // A use through a constraint: the method that implements it for the receiver type (S12).
    if (types.list_node(use.type_arguments).size != 1) {
        return std::nullopt;
    }
    const TypeRef receiver = types.element(use.type_arguments, 0);
    const std::optional<Target> found = implementation(context, receiver, use.declaration);
    if (!found || found->kind != TargetKind::method || !found->symbol) {
        return std::nullopt;  // built in, or not found
    }
    const auto signature = generic_signature(*found->symbol);
    if (!signature) {
        return std::nullopt;  // not generic: no instance of its own
    }
    ListRef owner_arguments;
    if (signature->get().owner) {
        const TypeData& data = data_of(receiver);
        if (data.symbol != signature->get().owner->get().symbol) {
            return std::nullopt;
        }
        owner_arguments = data.arguments;
    }
    return Instance{.declaration = *found->symbol,
                    .type_arguments = owner_arguments,
                    .arguments = use.arguments};
}

std::optional<ArrayRef> Walker::instance_state(const GenericSignature& signature,
                                               const Instance& instance) {
    const TypeTable& types = type_table();
    const std::size_t given = types.list_node(instance.type_arguments).size;
    const std::size_t own = types.list_node(instance.arguments).size;
    if (!signature.owner) {
        // A struct or an enum has its parameters as those of an owner, and a function its own.
        if (signature.owner_count > 0) {
            return given == signature.owner_count && own == 0
                       ? std::optional{state_of(instance.type_arguments)}
                       : std::nullopt;
        }
        return given == 0 && own == signature.own.size()
                   ? std::optional{state_of(instance.arguments)}
                   : std::nullopt;
    }
    if (given != signature.owner_count || own != signature.own.size()) {
        return std::nullopt;
    }
    ArrayRef state = bindings_.resized(state_of(instance.type_arguments), parameters_of(signature));
    for (std::size_t at = 0; at < own; ++at) {
        const Bound bound{.type = types.element(instance.arguments, at), .tentative = false};
        state = bindings_.set(state, signature.owner_count + at, element_of(bound));
    }
    return state;
}

namespace {

// Whether there is nothing to list: an error has been reported, so nothing is printed, or no use of
// a generic was recorded.
[[nodiscard]] bool nothing_to_list(const Context& context) {
    return !context.reports.empty() ||
           std::ranges::all_of(context.result.modules, [](const ModuleTypes& tables) {
               return tables.generic_uses.empty() && tables.generic_types.empty();
           });
}

// Puts the uses of a module in the innermost generic region that holds them, or among the roots
// where no region does.
void place_uses(const Context& context, ModuleId module, std::vector<Located>& roots,
                std::map<SymbolId, RegionUses>& inside) {
    const std::vector<Located> uses = uses_of(context, module);
    if (uses.empty()) {
        return;
    }
    const std::vector<Region> regions = regions_of(context, module);
    std::vector<const Region*> open;  // the regions that hold the use, the innermost last
    std::size_t next = 0;
    for (const Located& use : uses) {
        for (; next < regions.size() && regions[next].span.begin <= use.span.begin; ++next) {
            while (!open.empty() && open.back()->span.end <= regions[next].span.begin) {
                open.pop_back();
            }
            open.push_back(&regions[next]);
        }
        while (!open.empty() && open.back()->span.end <= use.span.begin) {
            open.pop_back();
        }
        if (open.empty()) {
            roots.push_back(use);
        } else {
            inside[open.back()->symbol].uses.push_back(use);
        }
    }
}

// The instances reached so far, by declaration and arguments, and whether the limit has been said.
struct Reached {
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> keys;
    bool limited{};
};

// Adds the instance that a use reaches, if there is one and it is new. Past the limit, the use that
// would add another says so, once.
void reach_instance(Context& context, Reached& reached, const Located& at,
                    const std::optional<Instance>& found) {
    if (!found) {
        return;
    }
    const std::tuple key{found->declaration.index, found->type_arguments.index,
                         found->arguments.index};
    if (reached.keys.contains(key)) {
        return;
    }
    std::vector<Instance>& instances = context.result.instances;
    if (instances.size() >= kMaxInstances) {
        if (!reached.limited) {
            reached.limited = true;
            report(context, at.module, kInstanceLimit, at.span,
                   std::format("more than {} generic instances are reached: this use would add "
                               "another, which this compiler does not list",
                               kMaxInstances));
        }
        return;
    }
    reached.keys.insert(key);
    instances.push_back(*found);
}

}  // namespace

void Walker::list_instances() {
    Context& context = context_;
    if (nothing_to_list(context)) {
        return;
    }
    // The uses outside every generic region are the roots; the others stand in the innermost
    // region that holds them.
    std::vector<Located> roots;
    std::map<SymbolId, RegionUses> inside;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        place_uses(context, ModuleId{.index = index}, roots, inside);
    }

    TypeTable& types = type_table();
    const std::vector<Instance>& instances = context.result.instances;
    Reached reached;
    for (const Located& root : roots) {
        reach_instance(context, reached, root, instance_of(root.use));
    }
    // First in, first out: an instance gives the instances that its own uses reach, and those are
    // reached after the ones that are already waiting.
    std::size_t next = 0;
    while (next < instances.size()) {
        const Instance instance = instances[next++];  // the vector grows below
        const auto region = inside.find(instance.declaration);
        const auto signature =
            region != inside.end() ? generic_signature(instance.declaration) : std::nullopt;
        const std::optional<ArrayRef> state =
            signature ? instance_state(*signature, instance) : std::nullopt;
        if (!state) {
            continue;
        }
        const Inference from{.signature = *signature, .state = *state};
        const auto inside_instance = [&](ListRef list) {
            return types.mentions_generic(list) ? substitute(from, list, Unbound::handed_off)
                                                : list;
        };
        // What the uses that mention no type parameter reach is the same for every instance.
        const bool first = !region->second.expanded;
        region->second.expanded = true;
        for (const Located& at : region->second.uses) {
            if (first || at.varies) {
                const GenericUse use{.declaration = at.use.declaration,
                                     .type_arguments = inside_instance(at.use.type_arguments),
                                     .arguments = inside_instance(at.use.arguments)};
                reach_instance(context, reached, at, instance_of(use));
            }
        }
    }
}

}  // namespace detail

namespace {

// The name after the path of the module that declares it.
[[nodiscard]] std::string qualified_name(const names::Resolution& resolution,
                                         names::SymbolId symbol) {
    const names::Symbol& named = names::symbol(resolution, symbol);
    if (!named.module) {
        return named.name;
    }
    return std::format("{}.{}", resolution.modules[named.module->index].path, named.name);
}

// fn path.name<arguments>, method path.Type<arguments>.name<arguments> or type
// path.Type<arguments>.
[[nodiscard]] std::string line_of(const TypeTable& types, const names::Resolution& resolution,
                                  const Instance& instance) {
    const names::Symbol& named = names::symbol(resolution, instance.declaration);
    const auto arguments = [&](ListRef list) {
        return types.spell_arguments(list, resolution, true);
    };
    if (named.kind == names::SymbolKind::struct_type ||
        named.kind == names::SymbolKind::enum_type) {
        return std::format("type {}{}", qualified_name(resolution, instance.declaration),
                           arguments(instance.type_arguments));
    }
    if (named.kind == names::SymbolKind::method) {
        if (named.parent) {
            return std::format("method {}{}.{}{}", qualified_name(resolution, *named.parent),
                               arguments(instance.type_arguments), named.name,
                               arguments(instance.arguments));
        }
        return std::format("method {}{}", qualified_name(resolution, instance.declaration),
                           arguments(instance.arguments));
    }
    return std::format("fn {}{}", qualified_name(resolution, instance.declaration),
                       arguments(instance.arguments));
}

}  // namespace

std::string render_instances(const Analysis& analysis, const names::Resolution& resolution) {
    std::vector<std::string> lines;
    lines.reserve(analysis.instances.size());
    for (const Instance& instance : analysis.instances) {
        lines.push_back(line_of(analysis.types, resolution, instance));
    }
    // Sorted by text; instances whose lines are equal stay in the order they were reached.
    std::vector<std::size_t> order(lines.size());
    std::ranges::iota(order, std::size_t{0});
    std::ranges::stable_sort(order, {},
                             [&lines](std::size_t at) { return std::string_view{lines[at]}; });
    std::string text;
    for (std::size_t first = 0; first < order.size();) {
        std::size_t end = first;
        while (end < order.size() && lines[order[end]] == lines[order[first]]) {
            ++end;
        }
        for (std::size_t at = first; at < end; ++at) {
            text += lines[order[at]];
            if (end - first > 1) {
                text += std::format(" #{}", at - first + 1);
            }
            text += '\n';
        }
        first = end;
    }
    return text;
}

}  // namespace nex::analysis
