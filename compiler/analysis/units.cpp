// The written types of declarations that need an evaluated length, and where the constants and
// defaults are declared: what the graph of needs (needs.hpp) is made of.
#include "analysis/context.hpp"
#include "analysis/needs.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// The offsets, by module and in order, of the written types that need an evaluated length: an
// array type with one, and a name of an alias that does.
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

// Gathers the units of one module.
class UnitCollector {
public:
    UnitCollector(const Context& context, ModuleId module,
                  const std::vector<std::uint32_t>& offsets, std::vector<LengthUnit>& units)
        : context_{context}, module_{module}, syntax_{tree(context, module)}, offsets_{offsets},
          units_{units} {}

    void declaration(DeclId id, const std::set<SymbolId>& late_aliases);

private:
    void add(TypeId type, LengthUnit::Slot slot, std::optional<SymbolId> owner = std::nullopt,
             std::optional<SymbolId> parameter = std::nullopt, std::uint32_t index = 0) {
        const SyntaxTree& syntax = syntax_;
        const std::vector<std::uint32_t>& offsets = offsets_;
        const LocalSpan span = syntax.type(type).span;
        const auto found = std::ranges::lower_bound(offsets, span.begin);
        if (found != offsets.end() && *found < span.end) {
            units_.get().push_back(LengthUnit{.module = module_,
                                              .type = type,
                                              .slot = slot,
                                              .owner = owner,
                                              .parameter = parameter,
                                              .index = index});
        }
    }

    void function(FnId fn);
    void members(const StructDecl& declaration);
    void methods(std::span<const MemberId> listed);
    void payloads(EnumId enumeration);
    void signatures(const InterfaceDecl& interface);

    std::reference_wrapper<const Context> context_;
    ModuleId module_;
    std::reference_wrapper<const SyntaxTree> syntax_;
    std::reference_wrapper<const std::vector<std::uint32_t>> offsets_;
    std::reference_wrapper<std::vector<LengthUnit>> units_;
};

void UnitCollector::function(FnId fn) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    const std::optional<names::Signature> signature = context.queries.function(module_, fn);
    if (!signature) {
        return;
    }
    const FnSignature& written = syntax.fn(fn).signature;
    std::uint32_t index = 0;
    for (const Param param : syntax.list(written.params)) {
        add(param.type, LengthUnit::Slot::param, signature->symbol, signature->params[index],
            index);
        ++index;
    }
    if (written.result) {
        add(*written.result, LengthUnit::Slot::result, signature->symbol);
    }
    if (written.throws) {
        add(*written.throws, LengthUnit::Slot::throws, signature->symbol);
    }
}

void UnitCollector::members(const StructDecl& declaration) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* field = std::get_if<Field>(&data)) {
            add(field->type, LengthUnit::Slot::field,
                context.queries.declared(module_, SymbolKind::field, member));
        } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
            function(method->fn);
        }
    }
}

void UnitCollector::methods(std::span<const MemberId> listed) {
    const SyntaxTree& syntax = syntax_;
    for (const MemberId member : listed) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            function(method->fn);
        }
    }
}

void UnitCollector::payloads(EnumId enumeration) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    std::uint32_t at = 0;
    for (const EnumCase enum_case : syntax.list(syntax.enum_decl(enumeration).cases)) {
        const auto owner =
            context.queries.declared(module_, SymbolKind::enum_case, enumeration, at++);
        std::uint32_t index = 0;
        for (const TypeId written : syntax.list(enum_case.payload)) {
            add(written, LengthUnit::Slot::payload, owner, std::nullopt, index++);
        }
    }
}

void UnitCollector::signatures(const InterfaceDecl& interface) {
    const SyntaxTree& syntax = syntax_;
    for (const SigId sig : syntax.list(interface.sigs)) {
        const FnSignature& signature = syntax.sig(sig).data.signature;
        for (const Param param : syntax.list(signature.params)) {
            add(param.type, LengthUnit::Slot::other);
        }
        if (signature.result) {
            add(*signature.result, LengthUnit::Slot::other);
        }
        if (signature.throws) {
            add(*signature.throws, LengthUnit::Slot::other);
        }
    }
}

void UnitCollector::declaration(DeclId id, const std::set<SymbolId>& late_aliases) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    const DeclData& data = syntax.decl(id).data;
    if (const auto* fn = std::get_if<FnId>(&data)) {
        function(*fn);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        members(syntax.struct_decl(*structure));
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        payloads(*enumeration);
        methods(syntax.list(syntax.enum_decl(*enumeration).methods));
    } else if (const auto* interface = std::get_if<InterfaceId>(&data)) {
        signatures(syntax.interface_decl(*interface));
    } else if (const auto* impl = std::get_if<ImplId>(&data)) {
        add(syntax.impl_decl(*impl).type, LengthUnit::Slot::other);
        methods(syntax.list(syntax.impl_decl(*impl).methods));
    } else if (const auto* alias = std::get_if<TypeAlias>(&data)) {
        const auto symbol = context.queries.declared(module_, SymbolKind::type_alias, id);
        if (symbol && late_aliases.contains(*symbol)) {
            add(alias->type, LengthUnit::Slot::alias, symbol);
        }
    }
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

std::vector<LengthUnit> collect_units(const Context& context,
                                      const std::set<SymbolId>& late_aliases) {
    const std::vector<std::vector<std::uint32_t>> evaluated =
        evaluated_types(context, late_aliases);
    std::vector<LengthUnit> units;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        if (evaluated[index].empty()) {
            continue;
        }
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        UnitCollector collector{context, module, evaluated[index], units};
        for (const DeclId item : syntax.items()) {
            collector.declaration(syntax.declaration_of(item), late_aliases);
        }
    }
    return units;
}

std::optional<ExprId> first_length(const SyntaxTree& syntax, TypeId type) {
    std::optional<ExprId> first;
    std::vector<TypeId> work{type};
    while (!work.empty()) {
        const TypeId next = work.back();
        work.pop_back();
        const auto& data = syntax.type(next).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            if (!is_literal_length(syntax, array->length) &&
                (!first ||
                 syntax.expr(array->length).span.begin < syntax.expr(*first).span.begin)) {
                first = array->length;
            }
            work.push_back(array->element);
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            std::ranges::copy(syntax.list(named->type_args), std::back_inserter(work));
        }
    }
    return first;
}

std::optional<ConstantSite> constant_site(const Context& context, SymbolId symbol) {
    const names::Symbol& named = names::symbol(context.resolution, symbol);
    const auto* id = std::get_if<DeclId>(&named.site);
    if (named.kind != SymbolKind::constant || !named.module || id == nullptr) {
        return std::nullopt;
    }
    const auto* constant = std::get_if<ConstDecl>(&tree(context, *named.module).decl(*id).data);
    if (constant == nullptr) {
        return std::nullopt;
    }
    return ConstantSite{
        .module = *named.module, .annotation = constant->type, .init = constant->init};
}

std::optional<DefaultSite> default_site(const Context& context, SymbolId symbol) {
    const names::Symbol& named = names::symbol(context.resolution, symbol);
    const auto* member = std::get_if<MemberId>(&named.site);
    if (named.kind != SymbolKind::field || !named.module || member == nullptr) {
        return std::nullopt;
    }
    const auto* field = std::get_if<Field>(&tree(context, *named.module).member(*member).data);
    if (field == nullptr || !field->default_value) {
        return std::nullopt;
    }
    return DefaultSite{.module = *named.module,
                       .member = *member,
                       .type = field->type,
                       .value = *field->default_value};
}

}  // namespace nex::analysis::detail
