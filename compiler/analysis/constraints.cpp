#include "analysis/constraints.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;
using names::SymbolKind;

// The integer types, which are the types that Ordered holds for (spec, Type constraints).
[[nodiscard]] constexpr bool is_integer(TypeKind kind) noexcept {
    switch (kind) {
        case TypeKind::untyped_integer:
        case TypeKind::i8:
        case TypeKind::i16:
        case TypeKind::i32:
        case TypeKind::i64:
        case TypeKind::u8:
        case TypeKind::u16:
        case TypeKind::u32:
        case TypeKind::u64:
        case TypeKind::isize:
        case TypeKind::usize:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool is_constrained(const ParamConstraints& declared) noexcept {
    return declared.copy || declared.ordered || !declared.interfaces.empty();
}

// The function that a function or a method declares.
[[nodiscard]] std::optional<FnId> declaring_fn(const SyntaxTree& syntax,
                                               const names::Symbol& named) {
    if (const auto* id = std::get_if<FnId>(&named.site)) {
        return *id;
    }
    if (const auto* member = std::get_if<MemberId>(&named.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(*member).data)) {
            return method->fn;
        }
    }
    return std::nullopt;
}

// The positions of the generic parameters of a struct or enum, or of a function or a method and the
// struct that declares it, that declare a constraint.
const DeclarationPositions& positions_of(Context& context, SymbolId declaration) {
    const auto [at, added] = context.uses.positions.try_emplace(declaration);
    DeclarationPositions& found = at->second;
    if (!added) {
        return found;
    }
    const names::Symbol& named = names::symbol(context.resolution, declaration);
    if (!named.module) {
        return found;  // a built-in: Option and Result keep holding views
    }
    const names::ModuleId module = *named.module;
    const SyntaxTree& syntax = tree(context, module);
    // Only a parameter that writes a constraint is looked at: a declaration with many parameters
    // and none of them constrained costs one pass over its list, and keeps nothing.
    const auto add = [&](std::vector<Constrained>& into, names::ModuleId declaring,
                         const names::SymbolSite& site, GenericListId generics) {
        const SyntaxTree& written = tree(context, declaring);
        const auto parameters = written.list(generics);
        found.generic = found.generic || !parameters.empty();
        std::uint32_t next = 0;
        for (const GenericParam parameter : parameters) {
            const std::uint32_t index = next++;
            if (written.list(parameter.constraints).empty()) {
                continue;
            }
            const auto symbol =
                context.queries.declared(declaring, SymbolKind::generic_param, site, index);
            if (symbol && is_constrained(constraints_of(context, *symbol))) {
                into.push_back(Constrained{.position = index, .parameter = *symbol});
            }
        }
    };
    const auto add_nominal = [&](SymbolId nominal, std::vector<Constrained>& into) {
        const names::Symbol& type = names::symbol(context.resolution, nominal);
        if (!type.module) {
            return;
        }
        const SyntaxTree& declaring = tree(context, *type.module);
        if (const auto* structure = std::get_if<StructId>(&type.site)) {
            add(into, *type.module, type.site, declaring.struct_decl(*structure).generics);
        } else if (const auto* enumeration = std::get_if<EnumId>(&type.site)) {
            add(into, *type.module, type.site, declaring.enum_decl(*enumeration).generics);
        }
    };
    if (named.kind == SymbolKind::struct_type || named.kind == SymbolKind::enum_type) {
        add_nominal(declaration, found.owner);
    } else if (const auto* sig = std::get_if<SigId>(&named.site)) {
        // A method of an interface, which a call through a constraint names: it has no owner.
        add(found.own, module, *sig, syntax.sig(*sig).data.signature.generics);
    } else if (const std::optional<FnId> fn = declaring_fn(syntax, named)) {
        add(found.own, module, *fn, syntax.fn(*fn).signature.generics);
        if (const auto types = fn_types(context, declaration); types && types->get().owner) {
            add_nominal(*types->get().owner, found.owner);
        }
    }
    return found;
}

// The constraint of the parameter that the type misses, or nothing where it meets them all.
[[nodiscard]] std::optional<std::string_view> missed(Context& context, TypeRef type,
                                                     const ParamConstraints& wanted) {
    if (wanted.copy && !(context.walker && context.walker->get().copyable(type))) {
        return "Copy";
    }
    if (wanted.ordered) {
        const TypeData& data = context.result.types.get(type);
        const bool ordered =
            is_integer(data.kind) || (data.kind == TypeKind::generic_param && data.symbol &&
                                      constraints_of(context, *data.symbol).ordered);
        if (!ordered) {
            return "Ordered";
        }
    }
    for (const SymbolId interface : wanted.interfaces) {
        if (!conforms(context, type, interface)) {
            return names::symbol(context.resolution, interface).name;
        }
    }
    return std::nullopt;
}

// A part of a type, or a list of them, that view_found has to look at.
struct ViewItem {
    bool list{};
    std::uint32_t index{};
};

[[nodiscard]] std::uint8_t view_state(Context& context, ViewItem item) {
    std::vector<std::uint8_t>& states =
        item.list ? context.uses.view_lists : context.uses.view_types;
    if (item.index >= states.size()) {
        states.resize(item.list ? context.result.types.lists() : context.result.types.size(), 0);
    }
    return states[item.index];
}

void set_view_state(Context& context, ViewItem item, bool holds) {
    // view_state has made the room.
    (item.list ? context.uses.view_lists : context.uses.view_types)[item.index] = holds ? 2 : 1;
}

// Puts the parts of the type or the list whose state is needed into `parts`. A type that is a view
// or a `str` is a view by itself, which is the answer, and then has no parts to look at. A struct
// or an enum with a view in a field or a payload is reported there (NX0208), and is none here.
[[nodiscard]] bool view_parts(const Context& context, ViewItem item, std::vector<ViewItem>& parts) {
    const TypeTable& types = context.result.types;
    if (item.list) {
        const ListNode node = types.list_node(ListRef{.index = item.index});
        for (std::size_t at = 0; at < node.count; ++at) {
            parts.push_back(node.height == 0
                                ? ViewItem{.list = false, .index = value_at(node, at).index}
                                : ViewItem{.list = true, .index = child_at(node, at).index});
        }
        return false;
    }
    const TypeData& data = types.get(TypeRef{.index = item.index});
    if (data.kind == TypeKind::view || data.kind == TypeKind::view_mut ||
        data.kind == TypeKind::str) {
        return true;
    }
    if (data.arguments != ListRef{}) {
        parts.push_back(ViewItem{.list = true, .index = data.arguments.index});
    }
    return false;
}

// Whether the type or the list holds a view. A type is looked at once, and so is a node of a list,
// whichever types and lists share it.
[[nodiscard]] bool view_found(Context& context, ViewItem first) {
    if (const std::uint8_t known = view_state(context, first); known != 0) {
        return known == 2;
    }
    std::vector<ViewItem> stack{first};
    std::vector<ViewItem> parts;
    std::vector<ViewItem> unknown;
    while (!stack.empty()) {
        const ViewItem item = stack.back();
        if (view_state(context, item) != 0) {
            stack.pop_back();
            continue;
        }
        parts.clear();
        unknown.clear();
        bool holds = view_parts(context, item, parts);
        for (const ViewItem part : parts) {
            const std::uint8_t found = view_state(context, part);
            holds = holds || found == 2;
            if (found == 0) {
                unknown.push_back(part);
            }
        }
        if (holds || unknown.empty()) {
            set_view_state(context, item, holds);
            stack.pop_back();
        } else {
            stack.insert(stack.end(), unknown.begin(), unknown.end());
        }
    }
    return view_state(context, first) == 2;
}

// Reports NX0602 for the first type of the list that holds a view and is not in error. True where
// it is reported.
[[nodiscard]] bool report_view(Context& context, names::ModuleId module, Span at, ListRef list,
                               SymbolId declaration, Placement placement) {
    if (!view_bearing(context, list)) {
        return false;
    }
    const TypeTable& types = context.result.types;
    const std::size_t size = types.list_node(list).size;
    for (std::size_t position = 0; position < size; ++position) {
        const TypeRef type = types.element(list, position);
        if (types.has_error(type) || !view_bearing(context, type)) {
            continue;
        }
        report(context, module, kViewTypeArgument, at,
               std::format("`{}` holds a view, which `{}` cannot take as a type argument",
                           types.spell(type, context.resolution),
                           names::symbol(context.resolution, declaration).name),
               placement);
        return true;
    }
    return false;
}

// A constrained position whose argument misses a constraint of its parameter.
struct Missed {
    Constrained at;
    TypeRef type;
    std::string_view constraint;
};

// The first of the positions of the list. An argument that holds error, or what is not solved,
// misses none.
[[nodiscard]] std::optional<Missed> first_missed(Context& context, ListRef list,
                                                 std::span<const Constrained> positions) {
    if (positions.empty()) {
        return std::nullopt;
    }
    const TypeTable& types = context.result.types;
    const std::size_t size = types.list_node(list).size;
    for (const Constrained& each : positions) {
        if (each.position >= size) {
            continue;
        }
        const TypeRef type = types.element(list, each.position);
        if (types.has_error(type) || types.has_handed_off(type)) {
            continue;
        }
        const std::optional<std::string_view> constraint =
            missed(context, type, constraints_of(context, each.parameter));
        if (constraint) {
            return Missed{.at = each, .type = type, .constraint = *constraint};
        }
    }
    return std::nullopt;
}

// Reports NX0601 for the first position of the list whose argument misses a constraint of its
// parameter. True where it is reported.
[[nodiscard]] bool report_missed(Context& context, names::ModuleId module, Span at, ListRef list,
                                 std::span<const Constrained> positions, SymbolId declaration,
                                 Placement placement) {
    const std::optional<Missed> found = first_missed(context, list, positions);
    if (!found) {
        return false;
    }
    report(context, module, kConstraintNotMet, at,
           std::format("`{}` does not satisfy `{}`, which `{}` of `{}` needs",
                       context.result.types.spell(found->type, context.resolution),
                       found->constraint,
                       names::symbol(context.resolution, found->at.parameter).name,
                       names::symbol(context.resolution, declaration).name),
           placement);
    return true;
}

}  // namespace

const ParamConstraints& constraints_of(Context& context, names::SymbolId generic_param) {
    const auto [at, added] = context.constraints.try_emplace(generic_param);
    if (!added) {
        return at->second;
    }
    for (const names::SymbolId written : context.queries.constraints_of(generic_param)) {
        const names::Symbol& named = names::symbol(context.resolution, written);
        if (named.kind == names::SymbolKind::interface) {
            at->second.interfaces.push_back(written);
        } else if (named.kind == names::SymbolKind::constraint) {
            // The built-in constraints are Copy and Ordered, and no other.
            at->second.copy = at->second.copy || named.name == "Copy";
            at->second.ordered = at->second.ordered || named.name == "Ordered";
        }
    }
    return at->second;
}

bool meets_constraints(Context& context, TypeRef type, names::SymbolId generic_param) {
    return !missed(context, type, constraints_of(context, generic_param));
}

bool takes_own_arguments(Context& context, const GenericUse& use) {
    const DeclarationPositions& positions = positions_of(context, use.declaration);
    return !view_bearing(context, use.arguments) &&
           !first_missed(context, use.arguments, positions.own);
}

bool view_bearing(Context& context, TypeRef type) {
    return view_found(context, ViewItem{.list = false, .index = type.index});
}

bool view_bearing(Context& context, ListRef list) {
    return view_found(context, ViewItem{.list = true, .index = list.index});
}

bool check_use(Context& context, names::ModuleId module, Span at, const GenericUse& use,
               bool owner_from_receiver, Placement placement) {
    const DeclarationPositions& positions = positions_of(context, use.declaration);
    if (!positions.generic) {
        return true;
    }
    if ((!owner_from_receiver &&
         report_view(context, module, at, use.type_arguments, use.declaration, placement)) ||
        report_view(context, module, at, use.arguments, use.declaration, placement)) {
        return false;
    }
    if (!owner_from_receiver && report_missed(context, module, at, use.type_arguments,
                                              positions.owner, use.declaration, placement)) {
        return false;
    }
    return !report_missed(context, module, at, use.arguments, positions.own, use.declaration,
                          placement);
}

void note_written(Context& context, names::ModuleId module, TypeId type, TypeRef typed,
                  Placement placement) {
    const TypeData& data = context.result.types.get(typed);
    const bool nominal = data.kind == TypeKind::structure || data.kind == TypeKind::enumeration;
    if (!nominal || !data.symbol || data.arguments == ListRef{}) {
        return;
    }
    UseChecks& checks = context.uses;
    if (!checks.written.emplace(module.index, type.index).second) {
        return;  // typed again: it has been said
    }
    const GenericUse use{
        .declaration = *data.symbol, .type_arguments = data.arguments, .arguments = {}};
    if (!checks.armed) {
        checks.pending.push_back(
            PendingWritten{.module = module, .type = type, .use = use, .placement = placement});
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    (void)check_use(context, module, syntax.span(syntax.type(type).span), use, false, placement);
}

void check_pending_written(Context& context) {
    // A cut target (NX0606) is all that is wrong with what it writes. Targets do not nest.
    std::vector<std::pair<std::uint32_t, Span>> cut;
    for (const Report& report : context.reports) {
        if (report.code == kExactImpl) {
            cut.emplace_back(report.module.index, report.at);
        }
    }
    const auto key = [](const std::pair<std::uint32_t, Span>& target) {
        return std::pair{target.first, target.second.begin};
    };
    std::ranges::sort(cut, {}, key);
    // Looking at a conformance may type a written type: it waits too, and is looked at in its turn.
    for (std::size_t next = 0; next < context.uses.pending.size(); ++next) {
        const PendingWritten waiting = context.uses.pending[next];
        const SyntaxTree& syntax = tree(context, waiting.module);
        const Span at = syntax.span(syntax.type(waiting.type).span);
        const auto after =
            std::ranges::upper_bound(cut, std::pair{waiting.module.index, at.begin}, {}, key);
        if (after != cut.begin() && std::prev(after)->first == waiting.module.index &&
            at.end <= std::prev(after)->second.end) {
            continue;
        }
        (void)check_use(context, waiting.module, at, waiting.use, false, waiting.placement);
    }
    context.uses.pending.clear();
    context.uses.armed = true;
}

}  // namespace nex::analysis::detail
