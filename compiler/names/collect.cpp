#include "names/collect.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace nex::names::detail {

namespace {

// The symbol of the item, or nothing when another declaration holds its name. What a rejected type
// declares inside it is not collected, so that none of it is checked.
std::optional<SymbolId> declare_item(Context& context, ModuleId module, Symbol item) {
    const SymbolId id = add_symbol(context, std::move(item));
    if (const auto first = bind_module_name(context, module, id)) {
        report_duplicate(context, module, *first, id);
        return std::nullopt;
    }
    return id;
}

void declare_member(Context& context, ModuleId module, SymbolId type, Symbol member,
                    Placement placement = Placement::other) {
    member.parent = type;
    const SymbolId id = add_symbol(context, std::move(member));
    if (const auto first = add_member(context, type, id)) {
        report_duplicate(context, module, *first, id, placement);
    }
}

// The name that an import binds at position index of its items: the alias, or the name itself.
void declare_binding(Context& context, ModuleId module, DeclId id, Span name, bool is_pub,
                     std::uint32_t index) {
    Symbol binding = source_symbol(context, module, SymbolKind::import_binding, name, id, is_pub);
    binding.index = index;
    declare_item(context, module, std::move(binding));
}

void collect_import(Context& context, ModuleId module, DeclId id, const ImportDecl& import) {
    const SyntaxTree& syntax = tree(context, module);
    if (const auto* list = std::get_if<ImportList>(&import.tail)) {
        std::uint32_t index = 0;
        for (const auto [name, alias] : syntax.list(list->items)) {
            declare_binding(context, module, id, alias.value_or(name), import.pub, index++);
        }
        return;
    }
    const auto* alias = std::get_if<ImportAlias>(&import.tail);
    const Span name =
        alias != nullptr ? syntax.span(alias->name) : syntax.list(import.path.segments).back();
    declare_binding(context, module, id, name, import.pub, 0);
}

void declare_method(Context& context, ModuleId module, SymbolId type, MemberId member,
                    const MethodDecl& method) {
    const SyntaxTree& syntax = tree(context, module);
    const FnDecl& function = syntax.fn(method.fn);
    Symbol symbol = source_symbol(context, module, SymbolKind::method,
                                  syntax.span(function.signature.name), member, function.pub);
    symbol.is_static = method.receiver == Receiver::static_fn;
    declare_member(context, module, type, std::move(symbol));
}

void collect_struct(Context& context, ModuleId module, StructId id) {
    const SyntaxTree& syntax = tree(context, module);
    const StructDecl& declaration = syntax.struct_decl(id);
    const std::optional<SymbolId> type =
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::struct_type,
                                   syntax.span(declaration.name), id, declaration.pub));
    if (!type) {
        return;
    }
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* field = std::get_if<Field>(&data)) {
            declare_member(context, module, *type,
                           source_symbol(context, module, SymbolKind::field,
                                         syntax.span(field->name), member, field->pub),
                           Placement::signature);
        } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
            declare_method(context, module, *type, member, *method);
        }
    }
}

void collect_enum(Context& context, ModuleId module, EnumId id) {
    const SyntaxTree& syntax = tree(context, module);
    const EnumDecl& declaration = syntax.enum_decl(id);
    const std::optional<SymbolId> type =
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::enum_type,
                                   syntax.span(declaration.name), id, declaration.pub));
    if (!type) {
        return;
    }
    std::uint32_t index = 0;
    for (const EnumCase enum_case : syntax.list(declaration.cases)) {
        Symbol symbol = source_symbol(context, module, SymbolKind::enum_case, enum_case.name, id,
                                      declaration.pub);
        symbol.index = index++;
        declare_member(context, module, *type, std::move(symbol));
    }
    // After the cases: a method with the name of one is the duplicate.
    for (const MemberId member : syntax.list(declaration.methods)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            declare_method(context, module, *type, member, *method);
        }
    }
}

void collect_interface(Context& context, ModuleId module, InterfaceId id) {
    const SyntaxTree& syntax = tree(context, module);
    const InterfaceDecl& declaration = syntax.interface_decl(id);
    const std::optional<SymbolId> type =
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::interface,
                                   syntax.span(declaration.name), id, declaration.pub));
    if (!type) {
        return;
    }
    for (const SigId sig : syntax.list(declaration.sigs)) {
        const MethodSig& method = syntax.sig(sig).data;
        Symbol symbol = source_symbol(context, module, SymbolKind::method,
                                      syntax.span(method.signature.name), sig, declaration.pub);
        symbol.is_static = method.receiver == Receiver::static_fn;
        declare_member(context, module, *type, std::move(symbol));
    }
}

// One item, under its attributes. A test, an impl and a compile-time assert bind nothing, and a
// tree that is resolved holds no error declaration.
void collect_item(Context& context, ModuleId module, DeclId item) {
    const SyntaxTree& syntax = tree(context, module);
    const DeclId id = syntax.declaration_of(item);
    const DeclData& data = syntax.decl(id).data;
    if (const auto* import = std::get_if<ImportDecl>(&data)) {
        collect_import(context, module, id, *import);
    } else if (const auto* alias = std::get_if<TypeAlias>(&data)) {
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::type_alias,
                                   syntax.span(alias->name), id, alias->pub));
    } else if (const auto* constant = std::get_if<ConstDecl>(&data)) {
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::constant,
                                   syntax.span(constant->name), id, constant->pub));
    } else if (const auto* fn = std::get_if<FnId>(&data)) {
        const FnDecl& function = syntax.fn(*fn);
        declare_item(context, module,
                     source_symbol(context, module, SymbolKind::function,
                                   syntax.span(function.signature.name), *fn, function.pub));
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        collect_struct(context, module, *structure);
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        collect_enum(context, module, *enumeration);
    } else if (const auto* interface = std::get_if<InterfaceId>(&data)) {
        collect_interface(context, module, *interface);
    }
}

}  // namespace

void collect_declarations(Context& context) {
    const std::size_t count = context.result.modules.size();
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        for (const DeclId item : tree(context, module).items()) {
            collect_item(context, module, item);
        }
    }
}

}  // namespace nex::names::detail
