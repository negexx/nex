// The types of declarations. Every walk is iterative, and a cycle of aliases is a strongly
// connected component of a graph.
#include "analysis/declarations.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/constraints.hpp"
#include "analysis/containment.hpp"
#include "analysis/context.hpp"
#include "analysis/needs.hpp"
#include "analysis/view_headers.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// Visits every declaration of the package, under its attributes, in diagnostic order.
template <std::invocable<ModuleId, DeclId> Visit>
void for_each_declaration(const Context& context, const Visit& visit) {
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            visit(module, syntax.declaration_of(item));
        }
    }
}

void set_type(Context& context, std::optional<SymbolId> symbol, TypeRef type) {
    if (symbol) {
        context.declared.symbols[symbol->index] = type;
    }
}

struct Alias {
    ModuleId module;
    SymbolId symbol;
    TypeId target;
};

// The aliases that the target of an alias names, at any depth, and whether it has a length that is
// evaluated.
struct AliasTarget {
    std::vector<std::uint32_t> named;
    bool computed{};
};

[[nodiscard]] AliasTarget aliases_named(const Context& context, const Alias& alias,
                                        const std::map<SymbolId, std::uint32_t>& nodes) {
    const SyntaxTree& syntax = tree(context, alias.module);
    AliasTarget target;
    std::vector<TypeId> work{alias.target};
    while (!work.empty()) {
        const TypeId type = work.back();
        work.pop_back();
        const auto& data = syntax.type(type).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            target.computed = target.computed || !is_literal_length(syntax, array->length);
            work.push_back(array->element);
        } else if (const auto* path = std::get_if<NamedType>(&data)) {
            if (const auto id = context.queries.written_type(alias.module, type)) {
                if (const auto found = nodes.find(*id); found != nodes.end()) {
                    target.named.push_back(found->second);
                }
            }
            std::ranges::copy(syntax.list(path->type_args), std::back_inserter(work));
        }
    }
    return target;
}

void declare_alias(Context& context, const Alias& alias) {
    set_type(context, alias.symbol,
             type_of_written(context, alias.module, alias.target, Placement::signature));
}

// Types every alias after the ones that its target names, but those that need an array length that
// is evaluated, directly or through another alias: those are returned in that order, to be typed
// once the constants that the lengths name can be. A cycle is reported once, at the target of its
// first alias, and every alias on it is error.
[[nodiscard]] std::vector<Alias> declare_aliases(Context& context) {
    std::vector<Alias> aliases;
    std::map<SymbolId, std::uint32_t> nodes;
    for_each_declaration(context, [&](ModuleId module, DeclId id) {
        const auto* alias = std::get_if<TypeAlias>(&tree(context, module).decl(id).data);
        if (alias == nullptr) {
            return;
        }
        if (const auto symbol = context.queries.declared(module, SymbolKind::type_alias, id)) {
            nodes.emplace(*symbol, static_cast<std::uint32_t>(aliases.size()));
            aliases.push_back(Alias{.module = module, .symbol = *symbol, .target = alias->type});
        }
    });

    Graph graph;
    graph.reserve(aliases.size());
    std::vector<bool> late(aliases.size());
    for (std::uint32_t node = 0; node < aliases.size(); ++node) {
        AliasTarget target = aliases_named(context, aliases[node], nodes);
        late[node] = target.computed;
        graph.push_back(std::move(target.named));
    }
    std::vector<Alias> later;
    for (const std::vector<std::uint32_t>& component : strongly_connected(graph)) {
        if (!is_cycle(graph, component)) {
            const std::uint32_t node = component.front();
            const Alias& alias = aliases[node];
            late[node] = late[node] || std::ranges::any_of(graph[node], [&late](std::uint32_t to) {
                             return late[to];
                         });
            if (late[node]) {
                later.push_back(alias);
            } else {
                declare_alias(context, alias);
            }
            continue;
        }
        // The nodes are in diagnostic order, so the least one is the first alias of the cycle.
        const Alias& first = aliases[std::ranges::min(component)];
        const SyntaxTree& syntax = tree(context, first.module);
        report(context, first.module, kTypeMismatch, syntax.span(syntax.type(first.target).span),
               std::format("type alias `{}` refers to itself",
                           names::symbol(context.resolution, first.symbol).name),
               Placement::signature);
        const TypeRef error = context.result.types.of(TypeKind::error);
        for (const std::uint32_t node : component) {
            const Alias& member = aliases[node];
            set_type(context, member.symbol, error);
            context.declared.written[member.module.index][member.target.index] = error;
        }
    }
    return later;
}

// The types of a signature, with its parameters in order.
[[nodiscard]] FnTypes signature_types(Context& context, ModuleId module,
                                      const FnSignature& signature) {
    FnTypes types{.params = {},
                  .modes = {},
                  .result = context.result.types.of(TypeKind::void_type),
                  .throws = std::nullopt};
    const auto params = tree(context, module).list(signature.params);
    types.params.reserve(params.size());
    types.modes.reserve(params.size());
    for (const Param param : params) {
        types.params.push_back(type_of_written(context, module, param.type, Placement::signature));
        types.modes.push_back(param.mode);
    }
    if (signature.result) {
        types.result = type_of_written(context, module, *signature.result, Placement::signature);
    }
    if (signature.throws) {
        types.throws = type_of_written(context, module, *signature.throws, Placement::signature);
    }
    return types;
}

// A function or a method with a body. self is the type of its receiver, if it has one, and owner
// the struct whose body declares it.
void declare_function(Context& context, ModuleId module, FnId fn, std::optional<TypeRef> self,
                      std::optional<SymbolId> owner = std::nullopt,
                      Receiver receiver = Receiver::none) {
    const std::optional<names::Signature> signature = context.queries.function(module, fn);
    if (!signature) {
        return;  // a duplicate method, which is not resolved
    }
    FnTypes types = signature_types(context, module, tree(context, module).fn(fn).signature);
    types.owner = owner;
    types.receiver = receiver;
    for (std::uint32_t index = 0; index < signature->params.size(); ++index) {
        set_type(context, signature->params[index], types.params[index]);
    }
    context.result.modules[module.index].bindings.set_parameters(fn, types.params);
    if (self) {
        set_type(context, signature->self_value, *self);
    }
    TypeRef returned = types.result;
    if (types.throws) {
        const std::array arguments{types.result, *types.throws};
        returned =
            context.result.types.intern(TypeData{.kind = TypeKind::result,
                                                 .arguments = context.result.types.list(arguments),
                                                 .length = {},
                                                 .symbol = {}});
    }
    context.result.returned.insert_or_assign(signature->symbol, returned);
    context.declared.functions.set(signature->symbol, std::move(types));
}

// The type of a struct or enum in its own declaration: over its own generic parameters.
[[nodiscard]] TypeRef own_type(Context& context, ModuleId module, TypeKind kind, SymbolId symbol,
                               names::SymbolSite site, std::size_t generics) {
    std::vector<TypeRef> arguments;
    arguments.reserve(generics);
    for (std::uint32_t index = 0; index < generics; ++index) {
        const auto generic =
            context.queries.declared(module, SymbolKind::generic_param, site, index);
        arguments.push_back(context.result.types.intern(TypeData{
            .kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = generic}));
    }
    const ListRef list = context.result.types.list(arguments);
    return context.result.types.intern(
        TypeData{.kind = kind, .arguments = list, .length = {}, .symbol = symbol});
}

void declare_struct(Context& context, ModuleId module, StructId id, Nominals& nominals) {
    const auto symbol = context.queries.declared(module, SymbolKind::struct_type, id);
    if (!symbol) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const StructDecl& declaration = syntax.struct_decl(id);
    const TypeRef self = own_type(context, module, TypeKind::structure, *symbol, id,
                                  syntax.list(declaration.generics).size());
    set_type(context, *symbol, self);
    const std::size_t first_member = nominals.members.size();
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* field = std::get_if<Field>(&data)) {
            const TypeRef type =
                type_of_written(context, module, field->type, Placement::signature);
            set_type(context, context.queries.declared(module, SymbolKind::field, member), type);
            nominals.members.push_back(
                Held{.type = type, .at = syntax.span(syntax.type(field->type).span)});
        } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
            declare_function(context, module, method->fn, self, *symbol, method->receiver);
        } else if (std::holds_alternative<DropBlock>(data)) {
            set_type(context, context.queries.declared(module, SymbolKind::self_value, member),
                     self);
        }
    }
    nominals.declarations.push_back(
        Nominal{.module = module,
                .symbol = *symbol,
                .self = self,
                .first_member = first_member,
                .member_count = nominals.members.size() - first_member});
}

void declare_enum(Context& context, ModuleId module, EnumId id, Nominals& nominals) {
    const auto symbol = context.queries.declared(module, SymbolKind::enum_type, id);
    if (!symbol) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const EnumDecl& declaration = syntax.enum_decl(id);
    const TypeRef self = own_type(context, module, TypeKind::enumeration, *symbol, id,
                                  syntax.list(declaration.generics).size());
    set_type(context, *symbol, self);
    const std::size_t first_member = nominals.members.size();
    std::uint32_t index = 0;
    for (const EnumCase enum_case : syntax.list(declaration.cases)) {
        const std::span<const TypeId> values = syntax.list(enum_case.payload);
        std::vector<TypeRef> payload;
        payload.reserve(values.size());
        for (const TypeId written : values) {
            const TypeRef type = type_of_written(context, module, written, Placement::signature);
            payload.push_back(type);
            nominals.members.push_back(
                Held{.type = type, .at = syntax.span(syntax.type(written).span)});
        }
        if (const auto own = context.queries.declared(module, SymbolKind::enum_case, id, index++)) {
            context.declared.payloads.insert_or_assign(*own, std::move(payload));
        }
    }
    for (const MemberId member : syntax.list(declaration.methods)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            declare_function(context, module, method->fn, self, *symbol, method->receiver);
        }
    }
    nominals.declarations.push_back(
        Nominal{.module = module,
                .symbol = *symbol,
                .self = self,
                .first_member = first_member,
                .member_count = nominals.members.size() - first_member});
}

// The signatures of an interface have no body and are not checked further, but their types are, and
// are kept for the methods that names resolved.
void declare_interface(Context& context, ModuleId module, InterfaceId id) {
    const SyntaxTree& syntax = tree(context, module);
    const std::optional<SymbolId> symbol =
        context.queries.declared(module, SymbolKind::interface, id);
    const std::vector<SymbolId> methods =
        symbol ? context.queries.interface_methods(*symbol) : std::vector<SymbolId>{};
    std::size_t next = 0;  // the methods are in the order of the signatures
    for (const SigId sig : syntax.list(syntax.interface_decl(id).sigs)) {
        FnTypes types = signature_types(context, module, syntax.sig(sig).data.signature);
        types.receiver = syntax.sig(sig).data.receiver;
        const std::optional<SymbolId> own =
            context.queries.declared(module, SymbolKind::method, sig);
        if (own && next < methods.size() && methods[next] == *own) {
            ++next;
            context.declared.interface_methods.insert_or_assign(*own, std::move(types));
        }
    }
}

// A `from` case is the one that ? wraps an error of its type into (ADR 0044), so no other `from`
// case of the enum has the type, and the type has no type parameter.
void declare_from_cases(Context& context, ModuleId module, EnumId id) {
    const auto symbol = context.queries.declared(module, SymbolKind::enum_type, id);
    if (!symbol) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const TypeTable& types = context.result.types;
    std::uint32_t index = 0;
    for (const EnumCase enum_case : syntax.list(syntax.enum_decl(id).cases)) {
        const auto own = context.queries.declared(module, SymbolKind::enum_case, id, index++);
        if (!enum_case.from || !own) {
            continue;
        }
        const auto payload = context.declared.payloads.find(*own);
        if (payload == context.declared.payloads.end() || payload->second.size() != 1 ||
            types.has_error(payload->second.front())) {
            continue;
        }
        const TypeRef type = payload->second.front();
        const Span written = syntax.span(syntax.type(syntax.list(enum_case.payload).front()).span);
        if (types.mentions_generic(type)) {
            report(context, module, kBadFrom, written,
                   std::format("a `from` case cannot hold `{}`, which has a type parameter",
                               types.spell(type, context.resolution)),
                   Placement::signature);
            continue;
        }
        const std::array key{symbol->index, type.index};
        if (const auto first = context.declared.from_cases.find(key)) {
            report(context, module, kBadFrom, written,
                   std::format("the case `{}` already takes `{}` with `from`",
                               names::symbol(context.resolution, *first).name,
                               types.spell(type, context.resolution)),
                   Placement::signature);
        } else {
            context.declared.from_cases.insert(key, *own);
        }
    }
}

}  // namespace

bool is_exact_target(const TypeTable& types, TypeRef target) {
    if (types.mentions_generic(target) || types.has_handed_off(target) ||
        types.has_open_length(target)) {
        return false;
    }
    const TypeKind kind = types.get(target).kind;
    return kind == TypeKind::array || (kind != TypeKind::error && types.arity(target) != 0);
}

namespace {

void declare_impl(Context& context, ModuleId module, ImplId id, bool last_pass) {
    const SyntaxTree& syntax = tree(context, module);
    const ImplDecl& declaration = syntax.impl_decl(id);
    const TypeRef target = type_of_written(context, module, declaration.type, Placement::other);
    // Only the last pass reports: an earlier one may not have the lengths that a target needs.
    if (last_pass && is_exact_target(context.result.types, target)) {
        report(context, module, kExactImpl, syntax.span(syntax.type(declaration.type).span),
               std::format("`impl` cannot be for `{}`: a target has no type arguments and is no "
                           "array",
                           context.result.types.spell(target, context.resolution)),
               Placement::signature);
    }
    for (const MemberId member : syntax.list(declaration.methods)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            declare_function(context, module, method->fn, target, std::nullopt, method->receiver);
        }
    }
}

}  // namespace

void resolve_unit(Context& context, const LengthUnit& unit) {
    context.pending.erase({unit.module.index, unit.type.index});
    const TypeRef type = type_of_written(context, unit.module, unit.type, Placement::signature);
    if (!unit.owner) {
        return;
    }
    const SymbolId owner = *unit.owner;
    const auto function = context.declared.functions.find(owner);
    switch (unit.slot) {
        case LengthUnit::Slot::field:
        case LengthUnit::Slot::alias:
            set_type(context, owner, type);
            break;
        case LengthUnit::Slot::payload:
            if (const auto found = context.declared.payloads.find(owner);
                found != context.declared.payloads.end()) {
                found->second[unit.index] = type;
            }
            break;
        case LengthUnit::Slot::param:
            set_type(context, unit.parameter, type);
            if (function) {
                function->get().params[unit.index] = type;
            }
            break;
        case LengthUnit::Slot::result:
            if (function) {
                function->get().result = type;
            }
            break;
        case LengthUnit::Slot::throws:
            if (function) {
                function->get().throws = type;
            }
            break;
        case LengthUnit::Slot::other:
            break;
    }
}

void declare_types(Context& context) {
    std::set<SymbolId> late_aliases;
    for (const Alias& alias : declare_aliases(context)) {
        late_aliases.insert(alias.symbol);
    }
    // The aliases are declared by now, or with the lengths that they need.
    const auto declare_all = [&context](Nominals& nominals, bool last_pass) {
        for_each_declaration(context, [&](ModuleId module, DeclId id) {
            const auto& data = tree(context, module).decl(id).data;
            if (const auto* fn = std::get_if<FnId>(&data)) {
                declare_function(context, module, *fn, std::nullopt);
            } else if (const auto* structure = std::get_if<StructId>(&data)) {
                declare_struct(context, module, *structure, nominals);
            } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
                declare_enum(context, module, *enumeration, nominals);
            } else if (const auto* interface = std::get_if<InterfaceId>(&data)) {
                declare_interface(context, module, *interface);
            } else if (const auto* impl = std::get_if<ImplId>(&data)) {
                declare_impl(context, module, *impl, last_pass);
            }
        });
    };
    // A written type that needs an evaluated length is typed once its length can be: first
    // everything else is declared, so that the constants that the lengths need can be typed, and
    // then the lengths in the order of what they need, and all again with them.
    context.units = collect_units(context, late_aliases);
    if (!context.units.empty()) {
        for (const LengthUnit& unit : context.units) {
            context.pending.emplace(unit.module.index, unit.type.index);
        }
        Nominals early;
        declare_all(early, false);
        if (context.walker) {
            context.walker->get().resolve_lengths();
        }
        context.pending.clear();
    }
    Nominals nominals;
    declare_all(nominals, true);
    // Every alias and length is typed by now, so two types that are one are seen to be one.
    for_each_declaration(context, [&context](ModuleId module, DeclId id) {
        if (const auto* enumeration = std::get_if<EnumId>(&tree(context, module).decl(id).data)) {
            declare_from_cases(context, module, *enumeration);
        }
    });
    check_containment(context, nominals);
    // What a written type needs is known now: the conformances are declared, and the types of the
    // declarations are typed. A signature that misses a constraint rejects the signatures.
    check_pending_written(context);
    // After it, so that a view in a type argument is NX0602 and nothing else.
    check_view_headers(context);
}

std::optional<SymbolId> type_owner(const Context& context, TypeRef type) {
    // The built-in array type, which no type position names.
    constexpr std::string_view kArray{"[T; n]"};
    const TypeData& data = context.result.types.get(type);
    if (data.kind == TypeKind::structure || data.kind == TypeKind::enumeration) {
        return data.symbol;
    }
    if (data.kind == TypeKind::array) {
        return context.queries.builtin(kArray);
    }
    const auto found = std::ranges::find(kBuiltinShapes, data.kind, &BuiltinShape::kind);
    if (found == kBuiltinShapes.end()) {
        return std::nullopt;
    }
    return context.queries.builtin(found->name);
}

std::optional<TypeRef> declared_type(const Context& context, SymbolId symbol) {
    note_read(context, symbol);
    return context.declared.symbols[symbol.index];
}

std::optional<std::reference_wrapper<const FnTypes>> fn_types(const Context& context,
                                                              SymbolId function) {
    note_read(context, function);
    return context.declared.functions.find(function);
}

std::span<const TypeRef> payload_types(const Context& context, SymbolId enum_case) {
    note_read(context, enum_case);
    const auto found = context.declared.payloads.find(enum_case);
    return found == context.declared.payloads.end() ? std::span<const TypeRef>{}
                                                    : std::span<const TypeRef>{found->second};
}

}  // namespace nex::analysis::detail
