#include "names/signatures.hpp"

#include "frontend/syntax.hpp"
#include "names/alias_chain.hpp"
#include "names/context.hpp"
#include "names/generic_scope.hpp"
#include "names/name_codes.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "names/types.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

// Where the scope of the pending lengths of a declaration is kept. A scope is the frame of one
// declaration, shared by everything written inside it, so the same scope is the same frame.
[[nodiscard]] std::uint32_t keep_scope(std::vector<TypeScope>& kept, const TypeScope& scope) {
    if (kept.empty() || kept.back() != scope) {
        kept.push_back(scope);
    }
    return static_cast<std::uint32_t>(kept.size() - 1);
}

// A written type, with its array lengths kept for the bodies.
void resolve_written(Context& context, ModuleId module, TypeId type, const TypeScope& scope,
                     Placement placement) {
    const std::vector<ExprId> lengths = resolve_type(context, module, type, scope, placement);
    if (lengths.empty()) {
        return;
    }
    const std::uint32_t kept = keep_scope(context.tables->length_scopes, scope);
    for (const ExprId length : lengths) {
        context.tables->pending_lengths.push_back(PendingLength{
            .module = module, .length = length, .placement = placement, .scope = kept});
    }
}

// repr and export. The arguments are not resolved.
void resolve_attributes(Context& context, ModuleId module, AttributeList attributes) {
    for (const Attribute written : attributes) {
        const std::string_view name = spelling(context, written.name);
        if (const std::optional<SymbolId> known = attribute(context, name)) {
            record_use(context, module, UseKind::attribute, written.name, Resolved{*known});
            continue;
        }
        report(context, module,
               Pending{.kind = PendingKind::unknown_attribute,
                       .primary = written.name,
                       .owner = {},
                       .subject = {},
                       .text = name});
        record_use(context, module, UseKind::attribute, written.name, Failed{});
    }
}

// Makes the generic parameters of a function or a type, opens a frame of them inside outer, and
// resolves their constraints with all of them in it. A repeated one stays out and is not resolved
// further. Gives the scope inside the declaration.
[[nodiscard]] TypeScope declare_generics(Context& context, ModuleId module, GenericListId generics,
                                         SymbolId owner, SymbolSite site, TypeScope outer) {
    const SyntaxTree& syntax = tree(context, module);
    NameTable seen;
    std::vector<ConstraintListId> constraints;  // of the parameters that are in the scope
    std::vector<GenericName> declared;          // the same ones, as the frame is made of them
    std::uint32_t index = 0;
    for (const GenericParam written : syntax.list(generics)) {
        Symbol own =
            source_symbol(context, module, SymbolKind::generic_param, written.name, site, false);
        own.parent = owner;
        own.index = index++;
        const SymbolId id = add_symbol(context, std::move(own));
        const auto [first, added] =
            seen.try_emplace(std::string{spelling(context, written.name)}, id);
        if (added) {
            declared.push_back(
                GenericName{.name = std::string{spelling(context, written.name)}, .symbol = id});
            constraints.push_back(written.constraints);
        } else {
            report_duplicate(context, module, first->second, id);
        }
    }
    const TypeScope scope = context.tables->generic_scopes.open(outer, std::move(declared));
    for (const ConstraintListId list : constraints) {
        for (const Path& constraint : syntax.list(list)) {
            static_cast<void>(resolve_constraint(context, module, constraint, scope));
        }
    }
    return scope;
}

// Makes the parameters of a signature and resolves their types. A repeated one is not resolved
// further.
[[nodiscard]] std::vector<SymbolId> declare_params(Context& context, ModuleId module,
                                                   ParamListId params, SymbolId owner,
                                                   SymbolSite site, const TypeScope& scope) {
    std::vector<SymbolId> all;
    NameTable seen;
    std::uint32_t index = 0;
    for (const Param written : tree(context, module).list(params)) {
        Symbol own = source_symbol(context, module, SymbolKind::param, written.name, site, false);
        own.parent = owner;
        own.index = index++;
        const SymbolId id = add_symbol(context, std::move(own));
        const auto [first, added] =
            seen.try_emplace(std::string{spelling(context, written.name)}, id);
        if (added) {
            resolve_written(context, module, written.type, scope, Placement::signature);
        } else {
            report_duplicate(context, module, first->second, id, Placement::signature);
        }
        all.push_back(id);
    }
    return all;
}

// What one signature declares: the scope inside it and its parameter symbols.
struct Signature {
    TypeScope types;
    std::vector<SymbolId> params;
};

// The generics, parameters and types of one signature. The name of a from clause is an ownership
// rule, so it is not looked up.
[[nodiscard]] Signature resolve_signature(Context& context, ModuleId module,
                                          const FnSignature& signature, SymbolId owner,
                                          SymbolSite site, TypeScope outer) {
    const TypeScope scope =
        declare_generics(context, module, signature.generics, owner, site, outer);
    std::vector<SymbolId> params =
        declare_params(context, module, signature.params, owner, site, scope);
    if (signature.result) {
        resolve_written(context, module, *signature.result, scope, Placement::signature);
    }
    if (signature.throws) {
        resolve_written(context, module, *signature.throws, scope, Placement::signature);
    }
    return Signature{.types = scope, .params = std::move(params)};
}

// The information of a function before its signature is read.
[[nodiscard]] FnInfo function_info(SymbolId function, TypeScope types,
                                   std::optional<SymbolId> self_type) {
    return FnInfo{.symbol = function,
                  .params = {},
                  .types = types,
                  .self_type = self_type,
                  .self_value = std::nullopt};
}

// The self of a method, or of the drop block of a struct, that the member is.
[[nodiscard]] SymbolId add_self(Context& context, ModuleId module, SymbolId parent,
                                MemberId member) {
    return add_symbol(context, Symbol{.kind = SymbolKind::self_value,
                                      .name = "self",
                                      .module = module,
                                      .name_span = std::nullopt,
                                      .is_pub = false,
                                      .is_static = false,
                                      .parent = parent,
                                      .site = member,
                                      .index = 0,
                                      .target = std::nullopt});
}

// A function, or a method, whose self is declared by the member receiver.
void resolve_function(Context& context, ModuleId module, FnId fn, FnInfo info,
                      std::optional<MemberId> receiver) {
    Signature signature = resolve_signature(context, module, tree(context, module).fn(fn).signature,
                                            info.symbol, fn, info.types);
    info.types = signature.types;
    info.params = std::move(signature.params);
    if (receiver) {
        info.self_value = add_self(context, module, info.symbol, *receiver);
    }
    context.tables->functions[module.index][fn.index] = std::move(info);
}

// The attributes and the signature of a method that holds its name.
void resolve_method(Context& context, ModuleId module, MemberId member, const MethodDecl& method,
                    FnInfo info) {
    const SyntaxTree& syntax = tree(context, module);
    resolve_attributes(context, module, syntax.list(syntax.member(member).attributes));
    const std::optional<MemberId> receiver =
        method.receiver == Receiver::static_fn ? std::nullopt : std::optional{member};
    resolve_function(context, module, method.fn, std::move(info), receiver);
}

// The word that the drop block begins with.
[[nodiscard]] Span drop_word(const Context& context, ModuleId module, MemberId block) {
    Span word = span_in(context, module, tree(context, module).member(block).span);
    word.end = word.begin + static_cast<std::uint32_t>(std::string_view{"drop"}.size());
    return word;
}

// A struct has one drop block. The first gets a self and no name; a later one is NX0303, gets
// nothing and is not resolved further.
void resolve_drop_block(Context& context, ModuleId module, SymbolId type, MemberId block,
                        std::optional<MemberId>& first) {
    if (!first) {
        first = block;
        static_cast<void>(add_self(context, module, type, block));
        return;
    }
    report(context, module,
           error(kDuplicateDeclaration,
                 std::format("`{}` already has a `drop` block", symbol(context.result, type).name),
                 drop_word(context, module, block),
                 {RelatedLocation{.span = drop_word(context, module, *first),
                                  .message = "first declared here"}}));
}

void resolve_struct(Context& context, ModuleId module, SymbolId type, StructId id) {
    const SyntaxTree& syntax = tree(context, module);
    const StructDecl& declaration = syntax.struct_decl(id);
    const TypeScope scope =
        declare_generics(context, module, declaration.generics, type, id, TypeScope{});
    for (const Path& conformance : syntax.list(declaration.conformances)) {
        static_cast<void>(resolve_constraint(context, module, conformance, scope));
    }
    std::optional<MemberId> drop_block;
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberNode& node = syntax.member(member);
        if (const auto* field = std::get_if<Field>(&node.data)) {
            if (live_member(context, type, module, SymbolKind::field, member)) {
                resolve_attributes(context, module, syntax.list(node.attributes));
                resolve_written(context, module, field->type, scope, Placement::signature);
            }
        } else if (const auto* method = std::get_if<MethodDecl>(&node.data)) {
            if (const auto own = live_member(context, type, module, SymbolKind::method, member)) {
                resolve_method(context, module, member, *method, function_info(*own, scope, type));
            }
        } else if (std::holds_alternative<DropBlock>(node.data)) {
            resolve_drop_block(context, module, type, member, drop_block);
        }
    }
}

void resolve_enum(Context& context, ModuleId module, SymbolId type, EnumId id) {
    const SyntaxTree& syntax = tree(context, module);
    const EnumDecl& declaration = syntax.enum_decl(id);
    const TypeScope scope =
        declare_generics(context, module, declaration.generics, type, id, TypeScope{});
    for (const Path& conformance : syntax.list(declaration.conformances)) {
        static_cast<void>(resolve_constraint(context, module, conformance, scope));
    }
    std::uint32_t index = 0;
    for (const EnumCase enum_case : syntax.list(declaration.cases)) {
        if (live_member(context, type, module, SymbolKind::enum_case, id, index++)) {
            for (const TypeId payload : syntax.list(enum_case.payload)) {
                resolve_written(context, module, payload, scope, Placement::signature);
            }
        }
    }
    for (const MemberId member : syntax.list(declaration.methods)) {
        const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data);
        if (method == nullptr) {
            continue;
        }
        if (const auto own = live_member(context, type, module, SymbolKind::method, member)) {
            resolve_method(context, module, member, *method, function_info(*own, scope, type));
        }
    }
}

// The signatures of an interface have no body, so they have no function information.
void resolve_interface(Context& context, ModuleId module, SymbolId type, InterfaceId id) {
    const SyntaxTree& syntax = tree(context, module);
    for (const SigId sig : syntax.list(syntax.interface_decl(id).sigs)) {
        if (const auto own = live_member(context, type, module, SymbolKind::method, sig)) {
            // Nothing reads the parameters or the scope of an interface signature again.
            static_cast<void>(resolve_signature(context, module, syntax.sig(sig).data.signature,
                                                *own, sig, TypeScope{}));
        }
    }
}

// The target of an impl, with its aliases followed.
struct ImplHead {
    std::optional<SymbolId> target;
    bool generic{};  // the methods add nothing to a member namespace
};

[[nodiscard]] bool is_array(const Context& context, ModuleId module, TypeId node) {
    return std::holds_alternative<ArrayType>(tree(context, module).type(node).data);
}

// What the written target of an impl comes to: nullopt for an unresolved path or an alias cycle.
[[nodiscard]] std::optional<AliasEnd> target_end(const Context& context, ModuleId module,
                                                 TypeId written) {
    const ChainStep<std::optional<AliasEnd>> step = written_step(context, module, written);
    return step.next ? follow_aliases(context, *step.next) : step.end;
}

[[nodiscard]] ImplHead impl_head(const Context& context, ModuleId module, TypeId written) {
    const std::optional<AliasEnd> end = target_end(context, module, written);
    if (!end) {
        return ImplHead{};
    }
    // Of an alias, the end knows the arguments of every link.
    const bool arguments = has_type_arguments(context, module, written) || end->takes_arguments;
    return ImplHead{.target = end->type,
                    .generic = arguments || is_array(context, end->module, end->node)};
}

// Adds a method of an impl to the members of its type. Of two members with one name, the later in
// diagnostic order is NX0303 and the earlier holds the name. Returns whether this method holds it.
[[nodiscard]] bool add_impl_member(Context& context, ModuleId module, SymbolId type,
                                   SymbolId method) {
    const std::optional<SymbolId> other = add_member(context, type, method);
    if (!other) {
        return true;
    }
    if (!earlier(context, method, *other)) {
        report_duplicate(context, module, *other, method);
        return false;
    }
    replace_member(context, type, method);
    const Symbol& later = symbol(context.result, *other);
    report_duplicate(context, later.module.value_or(module), method, *other,
                     later.kind == SymbolKind::field ? Placement::signature : Placement::other);
    return true;
}

void resolve_impl_method(Context& context, ModuleId module, const ImplHead& head, MemberId member) {
    const SyntaxTree& syntax = tree(context, module);
    const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data);
    if (method == nullptr) {
        return;  // the grammar gives an impl methods only
    }
    const FnDecl& function = syntax.fn(method->fn);
    Symbol own = source_symbol(context, module, SymbolKind::method,
                               syntax.span(function.signature.name), member, function.pub);
    own.is_static = method->receiver == Receiver::static_fn;
    own.parent = head.target;
    const SymbolId id = add_symbol(context, std::move(own));
    if (head.target) {
        if (head.generic) {
            context.tables->generic_impl_names[*head.target].emplace(
                symbol(context.result, id).name);
        } else if (!add_impl_member(context, module, *head.target, id)) {
            return;
        }
    }
    resolve_method(context, module, member, *method, function_info(id, TypeScope{}, head.target));
}

void resolve_impl(Context& context, ModuleId module, ImplId id) {
    const SyntaxTree& syntax = tree(context, module);
    const ImplDecl& declaration = syntax.impl_decl(id);
    static_cast<void>(resolve_constraint(context, module, declaration.path, TypeScope{}));
    resolve_written(context, module, declaration.type, TypeScope{}, Placement::other);
    const ImplHead head = impl_head(context, module, declaration.type);
    context.tables->impl_targets[module.index][id.index] = head.target;
    for (const MemberId member : syntax.list(declaration.methods)) {
        resolve_impl_method(context, module, head, member);
    }
}

// The symbol that an item declares by a name of its own; nullopt for an import, a test, an impl and
// a compile-time assert.
[[nodiscard]] std::optional<SymbolId> item_symbol(const Context& context, ModuleId module,
                                                  DeclId id) {
    const DeclData& data = tree(context, module).decl(id).data;
    if (const auto* fn = std::get_if<FnId>(&data)) {
        return declared_symbol(context, module, SymbolKind::function, *fn);
    }
    if (const auto* structure = std::get_if<StructId>(&data)) {
        return declared_symbol(context, module, SymbolKind::struct_type, *structure);
    }
    if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        return declared_symbol(context, module, SymbolKind::enum_type, *enumeration);
    }
    if (const auto* contract = std::get_if<InterfaceId>(&data)) {
        return declared_symbol(context, module, SymbolKind::interface, *contract);
    }
    if (std::holds_alternative<TypeAlias>(data)) {
        return declared_symbol(context, module, SymbolKind::type_alias, id);
    }
    if (std::holds_alternative<ConstDecl>(data)) {
        return declared_symbol(context, module, SymbolKind::constant, id);
    }
    return std::nullopt;
}

// Whether the item is resolved: a duplicate is not in its module's namespace, and it is not.
[[nodiscard]] bool is_resolved_item(const Context& context, ModuleId module,
                                    std::optional<SymbolId> own) {
    return !own || holds_name(context, module, *own);
}

// What a module's own item holds. An alias has nothing left: its target is done first.
void resolve_item(Context& context, ModuleId module, DeclId id, std::optional<SymbolId> own) {
    const DeclData& data = tree(context, module).decl(id).data;
    if (const auto* impl = std::get_if<ImplId>(&data)) {
        resolve_impl(context, module, *impl);
        return;
    }
    if (!own) {
        return;
    }
    if (const auto* fn = std::get_if<FnId>(&data)) {
        resolve_function(context, module, *fn, function_info(*own, TypeScope{}, std::nullopt),
                         std::nullopt);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        resolve_struct(context, module, *own, *structure);
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        resolve_enum(context, module, *own, *enumeration);
    } else if (const auto* contract = std::get_if<InterfaceId>(&data)) {
        resolve_interface(context, module, *own, *contract);
    } else if (const auto* constant = std::get_if<ConstDecl>(&data)) {
        if (constant->type) {
            resolve_written(context, module, *constant->type, TypeScope{}, Placement::other);
        }
    }
}

void resolve_alias_targets(Context& context, ModuleId module) {
    const SyntaxTree& syntax = tree(context, module);
    for (const DeclId item : syntax.items()) {
        const DeclId id = syntax.declaration_of(item);
        const auto* alias = std::get_if<TypeAlias>(&syntax.decl(id).data);
        if (alias != nullptr &&
            is_resolved_item(context, module, item_symbol(context, module, id))) {
            resolve_written(context, module, alias->type, TypeScope{}, Placement::other);
        }
    }
}

void resolve_module(Context& context, ModuleId module) {
    const SyntaxTree& syntax = tree(context, module);
    for (const DeclId item : syntax.items()) {
        const DeclId id = syntax.declaration_of(item);
        const std::optional<SymbolId> own = item_symbol(context, module, id);
        if (is_resolved_item(context, module, own)) {
            resolve_attributes(context, module, syntax.attributes_of(item));
            resolve_item(context, module, id, own);
        }
    }
}

}  // namespace

void resolve_signatures(Context& context) {
    const auto count = static_cast<std::uint32_t>(context.result.modules.size());
    // The alias targets of the whole package come first: an impl reaches its type through aliases
    // that may be written after it, or in a module that sorts later.
    for (std::uint32_t index = 0; index < count; ++index) {
        resolve_alias_targets(context, ModuleId{.index = index});
    }
    cache_alias_ends(context);
    for (std::uint32_t index = 0; index < count; ++index) {
        resolve_module(context, ModuleId{.index = index});
    }
}

std::optional<std::reference_wrapper<const FnInfo>> fn_info(const Context& context, ModuleId module,
                                                            FnId fn) noexcept {
    return fn_info(*context.tables, module, fn);
}

std::optional<std::reference_wrapper<const FnInfo>> fn_info(const Tables& tables, ModuleId module,
                                                            FnId fn) noexcept {
    const std::optional<FnInfo>& info = tables.functions[module.index][fn.index];
    return info ? std::optional{std::cref(*info)} : std::nullopt;
}

std::span<const PendingLength> pending_lengths(const Context& context) noexcept {
    return context.tables->pending_lengths;
}

const TypeScope& length_scope(const Context& context, const PendingLength& pending) noexcept {
    return context.tables->length_scopes[pending.scope];
}

std::optional<SymbolId> impl_target(const Context& context, ModuleId module, ImplId impl) noexcept {
    return impl_target(*context.tables, module, impl);
}

std::optional<SymbolId> impl_target(const Tables& tables, ModuleId module, ImplId impl) noexcept {
    return tables.impl_targets[module.index][impl.index];
}

bool generic_impl_supplies(const Context& context, SymbolId type, std::string_view name) {
    return generic_impl_supplies(*context.tables, type, name);
}

bool generic_impl_supplies(const Tables& tables, SymbolId type, std::string_view name) {
    const auto found = tables.generic_impl_names.find(type);
    return found != tables.generic_impl_names.end() && found->second.contains(name);
}

}  // namespace nex::names::detail
