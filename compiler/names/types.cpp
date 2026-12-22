#include "names/types.hpp"

#include "frontend/syntax.hpp"
#include "names/alias_chain.hpp"
#include "names/builtins.hpp"
#include "names/context.hpp"
#include "names/generic_scope.hpp"
#include "names/lookup.hpp"
#include "names/name_codes.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

// Whether the name is a local, a parameter or a field that is visible by its bare name.
[[nodiscard]] bool is_value(const Context& context, const ValueScope& values,
                            std::string_view name) {
    if (values.locals.get().find(name)) {
        return true;
    }
    if (!values.self_type) {
        return false;
    }
    const std::optional<SymbolId> member = member_of(context, *values.self_type, name);
    return member && symbol(context.result, *member).kind == SymbolKind::field;
}

// The first segment: the innermost generic parameter of that name, then the module namespace, then
// the prelude.
[[nodiscard]] Step first_step(const Context& context, ModuleId module, Span name,
                              const TypeScope& scope, const std::optional<ValueScope>& values) {
    const std::string_view text = spelling(context, name);
    if (const std::optional<SymbolId> generic = context.tables->generic_scopes.find(scope, text)) {
        return *generic;
    }
    if (const std::optional<SymbolId> binding = module_binding(context, module, text)) {
        if (const std::optional<SymbolId> declaration = bound_declaration(context, *binding)) {
            return *declaration;
        }
        return std::unexpected{std::nullopt};
    }
    if (const std::optional<SymbolId> built_in = prelude(context, text, false)) {
        return *built_in;
    }
    // A value of that name is declared, so the name is not missing: as for every name of the wrong
    // kind, each use is reported.
    const PendingKind kind = values && is_value(context, *values, text) ? PendingKind::not_a_type
                                                                        : PendingKind::not_declared;
    return std::unexpected{
        Pending{.kind = kind, .primary = name, .owner = {}, .subject = {}, .text = text}};
}

void resolve_named_type(Context& context, ModuleId module, TypeId node, const NamedType& named,
                        const TypeScope& scope, Placement placement,
                        const std::optional<ValueScope>& values) {
    const std::optional<PathEnd> end = look_up_path(
        context, module, named.path, tree(context, module).list(named.path.segments).size(), scope,
        UseKind::path, placement, values);
    if (!end) {
        return;
    }
    if (!is_type(symbol(context.result, end->symbol).kind)) {
        report(context, module,
               error(kUnresolvedName,
                     std::format("`{}` is not a type", spelling(context, end->name)), end->name),
               placement);
        record_use(context, module, UseKind::path, end->name, Failed{});
        return;
    }
    record_use(context, module, UseKind::path, end->name, Resolved{end->symbol});
    context.tables->type_symbols[module.index][node.index] = end->symbol;
}

// The link of a type alias: what its written target comes to.
[[nodiscard]] ChainStep<std::optional<AliasEnd>> alias_step(const Context& context,
                                                            SymbolId alias) {
    const std::optional<AliasDeclaration> declared =
        alias_declaration(symbol(context.result, alias));
    if (!declared) {
        return {};
    }
    const SyntaxTree& syntax = tree(context, declared->module);
    const auto* written = std::get_if<TypeAlias>(&syntax.decl(declared->declaration).data);
    if (written == nullptr) {
        return {};
    }
    return written_step(context, declared->module, written->type);
}

}  // namespace

Step module_step(const Context& context, ModuleId module, SymbolId before, Span name) {
    const std::string_view text = spelling(context, name);
    const Symbol& owner = symbol(context.result, before);
    const auto missing = [before, text, name](PendingKind kind) {
        return std::unexpected{
            Pending{.kind = kind, .primary = name, .owner = before, .subject = {}, .text = text}};
    };
    if (owner.kind != SymbolKind::module) {
        return missing(PendingKind::not_a_module);
    }
    const ModuleMember member = module_member(context, before, text, module);
    if (!member.binding) {
        return missing(PendingKind::no_module_item);
    }
    if (!member.target) {
        return std::unexpected{std::nullopt};
    }
    if (member.access == Access::private_item) {
        return std::unexpected{Pending{.kind = PendingKind::private_module_item,
                                       .primary = name,
                                       .owner = before,
                                       .subject = *member.binding,
                                       .text = text}};
    }
    return *member.target;
}

std::optional<PathEnd> look_up_path(Context& context, ModuleId module, const Path& path,
                                    std::size_t length, const TypeScope& scope, UseKind last_kind,
                                    Placement placement, const std::optional<ValueScope>& values) {
    const auto segments = tree(context, module).list(path.segments);
    std::optional<SymbolId> before;
    std::size_t left = length;
    const auto count = static_cast<std::ranges::range_difference_t<decltype(segments)>>(length);
    for (const Span name : segments | std::views::take(count)) {
        const bool last = --left == 0;
        const Step step = before ? module_step(context, module, *before, name)
                                 : first_step(context, module, name, scope, values);
        if (!step) {
            if (const std::optional<Pending>& rejection = step.error()) {
                report(context, module, *rejection, placement);
            }
            record_use(context, module, last ? last_kind : UseKind::path, name, Failed{});
            return std::nullopt;
        }
        if (last) {
            return PathEnd{.symbol = *step, .name = name};
        }
        record_use(context, module, UseKind::path, name, Resolved{*step});
        before = *step;
    }
    return std::nullopt;
}

std::vector<ExprId> resolve_type(Context& context, ModuleId module, TypeId root,
                                 const TypeScope& scope, Placement placement,
                                 const std::optional<ValueScope>& values) {
    const SyntaxTree& syntax = tree(context, module);
    // A name with no type argument, which most types are, needs no stack.
    if (const auto* named = std::get_if<NamedType>(&syntax.type(root).data);
        named != nullptr && syntax.list(named->type_args).empty()) {
        resolve_named_type(context, module, root, *named, scope, placement, values);
        return {};
    }
    std::vector<ExprId> lengths;
    // A type to resolve, or the length of an array whose element is done. What is pushed last is
    // taken first, so the source order is pushed in reverse.
    std::vector<std::variant<TypeId, ExprId>> work{root};
    while (!work.empty()) {
        const std::variant<TypeId, ExprId> next = work.back();
        work.pop_back();
        if (const auto* length = std::get_if<ExprId>(&next)) {
            lengths.push_back(*length);
            continue;
        }
        const TypeId node = *std::get_if<TypeId>(&next);
        const TypeData& data = syntax.type(node).data;
        if (const auto* named = std::get_if<NamedType>(&data)) {
            resolve_named_type(context, module, node, *named, scope, placement, values);
            for (const TypeId argument : syntax.list(named->type_args) | std::views::reverse) {
                work.emplace_back(argument);
            }
        } else if (const auto* array = std::get_if<ArrayType>(&data)) {
            work.emplace_back(array->length);
            work.emplace_back(array->element);
        }
    }
    return lengths;
}

Outcome resolve_constraint(Context& context, ModuleId module, const Path& path,
                           const TypeScope& scope) {
    const std::optional<PathEnd> end =
        look_up_path(context, module, path, tree(context, module).list(path.segments).size(), scope,
                     UseKind::constraint, Placement::other);
    if (!end) {
        return Failed{};
    }
    const SymbolKind kind = symbol(context.result, end->symbol).kind;
    if (kind != SymbolKind::interface && kind != SymbolKind::constraint) {
        defer(context, module, UseKind::constraint, DeferredNode{}, end->name,
              DeferReason::wrong_kind);
        return Deferred{DeferReason::wrong_kind};
    }
    record_use(context, module, UseKind::constraint, end->name, Resolved{end->symbol});
    return Resolved{end->symbol};
}

std::optional<SymbolId> named_type_symbol(const Context& context, ModuleId module,
                                          TypeId type) noexcept {
    return named_type_symbol(*context.tables, module, type);
}

std::optional<SymbolId> named_type_symbol(const Tables& tables, ModuleId module,
                                          TypeId type) noexcept {
    return tables.type_symbols[module.index][type.index];
}

bool has_type_arguments(const Context& context, ModuleId module, TypeId type) {
    const SyntaxTree& syntax = tree(context, module);
    const auto* named = std::get_if<NamedType>(&syntax.type(type).data);
    return named != nullptr && !syntax.list(named->type_args).empty();
}

ChainStep<std::optional<AliasEnd>> written_step(const Context& context, ModuleId module,
                                                TypeId written) {
    if (std::holds_alternative<ArrayType>(tree(context, module).type(written).data)) {
        return {.next = std::nullopt,
                .end =
                    builtin(context, kArrayTypeName).transform([module, written](SymbolId array) {
                        return AliasEnd{.type = array, .module = module, .node = written};
                    })};
    }
    const std::optional<SymbolId> target = named_type_symbol(context, module, written);
    if (!target) {
        return {};
    }
    const bool arguments = has_type_arguments(context, module, written);
    if (symbol(context.result, *target).kind == SymbolKind::type_alias) {
        return {.next = target, .end = std::nullopt, .takes_arguments = arguments};
    }
    return {.next = std::nullopt,
            .end = AliasEnd{.type = *target, .module = module, .node = written},
            .takes_arguments = arguments};
}

void cache_alias_ends(Context& context) {
    std::map<SymbolId, std::optional<AliasEnd>>& ends = context.tables->alias_ends;
    ChainLinks links;
    const auto count = static_cast<std::uint32_t>(context.result.symbols.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        if (context.result.symbols[index].kind != SymbolKind::type_alias) {
            continue;
        }
        // From the end of the chain back: an alias has the arguments of its own target and of
        // every link after it.
        static_cast<void>(follow_chain(
            ends, links, SymbolId{.index = index},
            [&context](SymbolId alias) { return alias_step(context, alias); },
            [](std::optional<AliasEnd>& end, bool arguments) {
                if (end) {
                    end->takes_arguments = end->takes_arguments || arguments;
                }
            }));
    }
}

std::optional<AliasEnd> follow_aliases(const Context& context, SymbolId alias) {
    return follow_aliases(*context.tables, alias);
}

std::optional<AliasEnd> follow_aliases(const Tables& tables, SymbolId alias) {
    const auto found = tables.alias_ends.find(alias);
    return found == tables.alias_ends.end() ? std::nullopt : found->second;
}

std::optional<SymbolId> unaliased(const Context& context, SymbolId type) {
    return unaliased(*context.tables, context.result, type);
}

std::optional<SymbolId> unaliased(const Tables& tables, const Resolution& resolution,
                                  SymbolId type) {
    if (symbol(resolution, type).kind != SymbolKind::type_alias) {
        return type;
    }
    return follow_aliases(tables, type).transform([](const AliasEnd& end) { return end.type; });
}

std::optional<SymbolId> numeric_type_of(const Context& context, SymbolId type) {
    const std::optional<SymbolId> end = unaliased(context, type);
    if (!end || symbol(context.result, *end).kind != SymbolKind::builtin_type) {
        return std::nullopt;
    }
    const auto found =
        std::ranges::find(builtin_types(), symbol(context.result, *end).name, &BuiltinType::name);
    if (found == builtin_types().end() || !found->numeric) {
        return std::nullopt;
    }
    return end;
}

bool names_scalar_type(const Context& context, SymbolId type) {
    if (numeric_type_of(context, type)) {
        return true;
    }
    const std::optional<SymbolId> end = unaliased(context, type);
    return end && symbol(context.result, *end).kind == SymbolKind::builtin_type &&
           symbol(context.result, *end).name == "bool";
}

}  // namespace nex::names::detail
