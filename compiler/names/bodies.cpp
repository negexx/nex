// What stage 7 walks, and with what in scope. The walk itself is BodyWalker.
#include "names/bodies.hpp"

#include "frontend/syntax.hpp"
#include "names/body_walker.hpp"
#include "names/builtins.hpp"
#include "names/context.hpp"
#include "names/declared_types.hpp"
#include "names/generic_scope.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

// The facts of every module, empty.
[[nodiscard]] std::vector<BodyFacts> empty_facts(const Context& context) {
    std::vector<BodyFacts> facts;
    for (const ParsedModule& parsed : context.package.get().modules) {
        facts.push_back(BodyFacts{
            .expr_types = std::vector<std::optional<KnownType>>(parsed.tree.expr_count()),
            .expr_symbols = std::vector<std::optional<SymbolId>>(parsed.tree.expr_count())});
    }
    return facts;
}

// A place of module scope: no local and no self.
[[nodiscard]] constexpr BodyContext module_scope(ModuleId module, TypeScope types,
                                                 Placement placement = Placement::other) noexcept {
    return BodyContext{.module = module,
                       .types = types,
                       .self_type = std::nullopt,
                       .self_value = std::nullopt,
                       .in_test = false,
                       .placement = placement};
}

static_assert(!module_scope(ModuleId{}, TypeScope{}).in_test);

// The type of a field of a built-in type, from the table.
[[nodiscard]] std::optional<KnownType> built_in_field_type(const Context& context,
                                                           const Symbol& field) {
    if (!field.parent) {
        return std::nullopt;
    }
    const std::optional<BuiltinMember> member =
        find_builtin_member(symbol(context.result, *field.parent).name, field.name);
    if (!member) {
        return std::nullopt;
    }
    return builtin(context, member->result).transform([](SymbolId result) {
        return KnownType{.type = result, .written = std::nullopt};
    });
}

[[nodiscard]] std::optional<KnownType> field_type(const Context& context, const Symbol& field) {
    if (!field.module) {
        return built_in_field_type(context, field);
    }
    const auto* member = std::get_if<MemberId>(&field.site);
    if (member == nullptr) {
        return std::nullopt;
    }
    const auto* written = std::get_if<Field>(&tree(context, *field.module).member(*member).data);
    if (written == nullptr) {
        return std::nullopt;
    }
    return type_of_written(context, *field.module, written->type);
}

[[nodiscard]] std::optional<KnownType> constant_type(const Context& context,
                                                     const Symbol& constant) {
    const auto* id = std::get_if<DeclId>(&constant.site);
    if (!constant.module || id == nullptr) {
        return std::nullopt;
    }
    const auto* written = std::get_if<ConstDecl>(&tree(context, *constant.module).decl(*id).data);
    if (written == nullptr || !written->type) {
        return std::nullopt;
    }
    return type_of_written(context, *constant.module, *written->type);
}

// The types that the walks read and that no walk finds: those of the fields, of the constants with
// an annotation and of expect.
void set_declared_types(Context& context) {
    const auto count = static_cast<std::uint32_t>(context.result.symbols.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const Symbol& named = context.result.symbols[index];
        if (named.kind == SymbolKind::field) {
            context.symbol_types[index] = field_type(context, named);
        } else if (named.kind == SymbolKind::constant) {
            context.symbol_types[index] = constant_type(context, named);
        } else if (named.kind == SymbolKind::test_context) {
            context.symbol_types[index] = builtin(context, named.name).transform([](SymbolId type) {
                return KnownType{.type = type, .written = std::nullopt};
            });
        }
    }
}

void walk_constant(Context& context, std::vector<BodyFacts>& facts, ModuleId module, DeclId id) {
    const SyntaxTree& syntax = tree(context, module);
    const DeclId inner = syntax.declaration_of(id);
    const auto* constant = std::get_if<ConstDecl>(&syntax.decl(inner).data);
    const std::optional<SymbolId> own =
        declared_symbol(context, module, SymbolKind::constant, inner);
    if (constant == nullptr || !own || !holds_name(context, module, *own)) {
        return;
    }
    // What the walker does for a literal, which most initializers are, without making one.
    if (std::holds_alternative<Literal>(syntax.expr(constant->init).data)) {
        BodyFacts& stored = facts[module.index];
        stored.expr_types[constant->init.index] =
            type_of_expression(context, module, stored, constant->init);
        return;
    }
    const TypeScope types;
    BodyWalker walker{context, module_scope(module, types), facts[module.index]};
    walker.walk_expression(constant->init);
}

// The types of self and of the parameters of a function, which its body reads. The self of an impl
// whose target has type arguments is the base declaration of the target: its fields and their
// visibility need no substitution, and what only a generic impl supplies is deferred by name.
void set_function_types(Context& context, ModuleId module, FnId fn, const FnInfo& info) {
    if (info.self_value && info.self_type) {
        context.symbol_types[info.self_value->index] =
            KnownType{.type = *info.self_type, .written = std::nullopt};
    }
    const SyntaxTree& syntax = tree(context, module);
    const auto written = syntax.list(syntax.fn(fn).signature.params);
    for (const SymbolId param : info.params) {
        const std::uint32_t position = symbol(context.result, param).index;
        context.symbol_types[param.index] =
            type_of_written(context, module, written[position].type);
    }
}

// The body of a function or a method.
void walk_function(Context& context, BodyFacts& facts, ModuleId module, FnId fn) {
    const std::optional<std::reference_wrapper<const FnInfo>> found = fn_info(context, module, fn);
    if (!found) {
        return;  // a duplicate, which is not resolved
    }
    const FnInfo& info = *found;
    set_function_types(context, module, fn, info);
    BodyWalker walker{context,
                      BodyContext{.module = module,
                                  .types = info.types,
                                  .self_type = info.self_type,
                                  .self_value = info.self_value,
                                  .in_test = false,
                                  .placement = Placement::other},
                      facts};
    walker.bind_parameters(info.params);
    const FnBody& body = tree(context, module).fn(fn).body;
    if (const auto* block = std::get_if<StmtId>(&body)) {
        walker.walk_body(*block);
    } else if (const auto* expression = std::get_if<ExprId>(&body)) {
        walker.walk_expression(*expression);
    }
}

// The generic parameters of a struct, which stage 5 declared, in one frame that the field defaults
// share.
[[nodiscard]] TypeScope generics_of(GenericScopes& scopes, const Context& context, ModuleId module,
                                    StructId id) {
    std::vector<GenericName> declared;
    const SyntaxTree& syntax = tree(context, module);
    const auto written = syntax.list(syntax.struct_decl(id).generics);
    for (std::uint32_t index = 0; index < written.size(); ++index) {
        if (const auto generic =
                declared_symbol(context, module, SymbolKind::generic_param, id, index)) {
            declared.push_back(
                GenericName{.name = symbol(context.result, *generic).name, .symbol = *generic});
        }
    }
    return scopes.open(TypeScope{}, std::move(declared));
}

// The body of the drop block of a struct: that of an edit fn with no parameters.
void walk_drop_block(Context& context, BodyFacts& facts, ModuleId module, SymbolId type,
                     TypeScope types, MemberId member, const DropBlock& block) {
    const std::optional<SymbolId> self =
        declared_symbol(context, module, SymbolKind::self_value, member);
    if (!self) {
        return;  // a second block, which is not resolved
    }
    context.symbol_types[self->index] = KnownType{.type = type, .written = std::nullopt};
    BodyContext body = module_scope(module, types);
    body.self_type = type;
    body.self_value = self;
    BodyWalker walker{context, body, facts};
    walker.walk_body(block.body);
}

// The method bodies and the drop block, and the field defaults, which are in module scope.
void walk_struct(Context& context, BodyFacts& facts, ModuleId module, StructId id) {
    const std::optional<SymbolId> own =
        declared_symbol(context, module, SymbolKind::struct_type, id);
    if (!own || !holds_name(context, module, *own)) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const TypeScope types = generics_of(context.tables->generic_scopes, context, module, id);
    BodyWalker defaults{context, module_scope(module, types), facts};
    for (const MemberId member : syntax.list(syntax.struct_decl(id).members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* method = std::get_if<MethodDecl>(&data)) {
            walk_function(context, facts, module, method->fn);
        } else if (const auto* field = std::get_if<Field>(&data)) {
            if (field->default_value &&
                live_member(context, *own, module, SymbolKind::field, member)) {
                defaults.walk_expression(*field->default_value);
            }
        } else if (const auto* block = std::get_if<DropBlock>(&data)) {
            walk_drop_block(context, facts, module, *own, types, member, *block);
        }
    }
}

// The method bodies of an impl or an enum.
void walk_methods(Context& context, BodyFacts& facts, ModuleId module,
                  std::span<const MemberId> methods) {
    const SyntaxTree& syntax = tree(context, module);
    for (const MemberId member : methods) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            walk_function(context, facts, module, method->fn);
        }
    }
}

void walk_item(Context& context, BodyFacts& facts, ModuleId module, DeclId id) {
    const SyntaxTree& syntax = tree(context, module);
    const DeclData& data = syntax.decl(id).data;
    const TypeScope types;
    if (const auto* fn = std::get_if<FnId>(&data)) {
        walk_function(context, facts, module, *fn);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        walk_struct(context, facts, module, *structure);
    } else if (const auto* impl = std::get_if<ImplId>(&data)) {
        walk_methods(context, facts, module, syntax.list(syntax.impl_decl(*impl).methods));
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        walk_methods(context, facts, module, syntax.list(syntax.enum_decl(*enumeration).methods));
    } else if (const auto* test = std::get_if<TestDecl>(&data)) {
        BodyContext body = module_scope(module, types);
        body.in_test = true;
        BodyWalker walker{context, body, facts};
        walker.walk_body(test->body);
    } else if (const auto* assertion = std::get_if<ComptimeAssert>(&data)) {
        BodyWalker walker{context, module_scope(module, types), facts};
        walker.walk_expression(assertion->condition);
    }
}

// Whether a constant of the order has no annotation, so that its type is to be inferred.
[[nodiscard]] bool infers_a_type(const Context& context,
                                 std::span<const std::pair<ModuleId, DeclId>> order) {
    return std::ranges::any_of(order, [&context](const std::pair<ModuleId, DeclId>& named) {
        const DeclData& data = tree(context, named.first).decl(named.second).data;
        const auto* constant = std::get_if<ConstDecl>(&data);
        return constant != nullptr && !constant->type;
    });
}

}  // namespace

void resolve_signature_lengths(Context& context) {
    set_declared_types(context);
    context.tables->constant_order = constant_order(context);
    const std::span<const PendingLength> lengths = pending_lengths(context);
    // The facts have a slot for every expression of the package, so they are made only when there
    // is a type to infer or a length to walk.
    if (lengths.empty() && !infers_a_type(context, context.tables->constant_order)) {
        return;
    }
    std::vector<BodyFacts> facts = empty_facts(context);
    infer_constant_types(context, context.tables->constant_order, facts);
    for (const PendingLength& pending : lengths) {
        BodyWalker walker{
            context,
            module_scope(pending.module, length_scope(context, pending), pending.placement),
            facts[pending.module.index]};
        walker.walk_expression(pending.length);
    }
}

void resolve_bodies(Context& context) {
    std::vector<BodyFacts> facts = empty_facts(context);
    for (const auto& [module, id] : context.tables->constant_order) {
        walk_constant(context, facts, module, id);
    }
    const auto count = static_cast<std::uint32_t>(context.result.modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            walk_item(context, facts[index], module, syntax.declaration_of(item));
        }
    }
}

}  // namespace nex::names::detail
