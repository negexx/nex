// The known type of a written type and of an expression, the member of a value, and the order in
// which the constants are walked. Every chain here is a loop, or one read of what the walk found
// for a child.
#include "names/declared_types.hpp"

#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/context.hpp"
#include "names/lookup.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

constexpr std::string_view kResult{"Result"};
constexpr std::string_view kVoid{"void"};

// A built-in type, with no written node.
[[nodiscard]] std::optional<KnownType> built_in_type(const Context& context,
                                                     std::string_view name) {
    return builtin(context, name).transform([](SymbolId type) {
        return KnownType{.type = type, .written = std::nullopt};
    });
}

[[nodiscard]] ExprId without_parentheses(const SyntaxTree& syntax, ExprId expr) noexcept {
    while (const auto* paren = std::get_if<Paren>(&syntax.expr(expr).data)) {
        expr = paren->inner;
    }
    return expr;
}

// What a call gives: the declared result, and whether a failure comes with it.
struct Callable {
    std::optional<KnownType> result;
    bool throws{};
};

[[nodiscard]] std::optional<Callable> built_in_callable(const Context& context,
                                                        const Symbol& callee) {
    if (!callee.parent) {
        const auto function =
            std::ranges::find(builtin_functions(), callee.name, &BuiltinFunction::name);
        if (function == builtin_functions().end()) {
            return std::nullopt;
        }
        return Callable{.result = built_in_type(context, function->result), .throws = false};
    }
    const std::optional<BuiltinMember> member =
        find_builtin_member(symbol(context.result, *callee.parent).name, callee.name);
    if (!member) {
        return std::nullopt;
    }
    return Callable{.result = built_in_type(context, member->result),
                    .throws = !member->error.empty()};
}

// The function of a function symbol, or of a method that has a body.
[[nodiscard]] std::optional<FnId> function_of(const SyntaxTree& syntax, const Symbol& callee) {
    if (const auto* fn = std::get_if<FnId>(&callee.site)) {
        return *fn;
    }
    if (const auto* member = std::get_if<MemberId>(&callee.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(*member).data)) {
            return method->fn;
        }
    }
    return std::nullopt;
}

// The signature of a function, of a method with a body or of a method of an interface, in the
// module of the symbol; null for a symbol that has none.
[[nodiscard]] const FnSignature* signature_of(const SyntaxTree& syntax,
                                              const Symbol& callee) noexcept {
    if (const auto* sig = std::get_if<SigId>(&callee.site)) {
        return &syntax.sig(*sig).data.signature;
    }
    const std::optional<FnId> fn = function_of(syntax, callee);
    return fn ? &syntax.fn(*fn).signature : nullptr;
}

// T of a value whose type is written as Result<T, E>.
[[nodiscard]] std::optional<KnownType> success_type(const Context& context,
                                                    const KnownType& value) {
    if (!value.written || value.type != builtin(context, kResult)) {
        return std::nullopt;
    }
    const auto [module, node] = *value.written;
    const SyntaxTree& syntax = tree(context, module);
    const auto* named = std::get_if<NamedType>(&syntax.type(node).data);
    if (named == nullptr || syntax.list(named->type_args).empty()) {
        return std::nullopt;
    }
    return type_of_written(context, module, syntax.list(named->type_args).front());
}

// What the result of an interface signature says of a value. Nothing substitutes a generic
// parameter there, so a T stays unknown, both as the result and as the value of a Result.
[[nodiscard]] std::optional<KnownType> without_generics(const Context& context,
                                                        std::optional<KnownType> result) {
    const auto is_generic = [&context](const std::optional<KnownType>& type) {
        return type && symbol(context.result, type->type).kind == SymbolKind::generic_param;
    };
    if (is_generic(result)) {
        return std::nullopt;
    }
    if (result) {
        const std::optional<KnownType> success = success_type(context, *result);
        // A Result in a Result could hold a T further down, or lead back to itself.
        if (is_generic(success) || (success && success->type == result->type)) {
            result->written.reset();
        }
    }
    return result;
}

// nullopt for a symbol that is no function and no method.
[[nodiscard]] std::optional<Callable> callable(const Context& context, SymbolId callee) {
    const Symbol& named = symbol(context.result, callee);
    if (named.kind != SymbolKind::function && named.kind != SymbolKind::method) {
        return std::nullopt;
    }
    if (!named.module) {
        return built_in_callable(context, named);
    }
    const SyntaxTree& syntax = tree(context, *named.module);
    const FnSignature* signature = signature_of(syntax, named);
    if (signature == nullptr) {
        return std::nullopt;
    }
    std::optional<KnownType> result =
        signature->result ? type_of_written(context, *named.module, *signature->result)
                          : built_in_type(context, kVoid);
    if (std::holds_alternative<SigId>(named.site)) {
        result = without_generics(context, result);
    }
    return Callable{.result = result, .throws = signature->throws.has_value()};
}

// The function or method that a call names, when the walk resolved its callee to one.
[[nodiscard]] std::optional<Callable> called(const Context& context, ModuleId module,
                                             const BodyFacts& facts, const Call& call) {
    const ExprId callee = without_parentheses(tree(context, module), call.callee);
    const std::optional<SymbolId> named = facts.expr_symbols[callee.index];
    return named ? callable(context, *named) : std::nullopt;
}

[[nodiscard]] std::optional<KnownType> call_type(const Context& context, ModuleId module,
                                                 const BodyFacts& facts, const Call& call) {
    const SyntaxTree& syntax = tree(context, module);
    const ExprId callee = without_parentheses(syntax, call.callee);
    const std::optional<SymbolId> named = facts.expr_symbols[callee.index];
    // A conversion names its type by a path; a struct literal also resolves to a type.
    if (named && std::holds_alternative<PathExpr>(syntax.expr(callee).data)) {
        if (const std::optional<SymbolId> number = numeric_type_of(context, *named)) {
            return KnownType{.type = *number, .written = std::nullopt};
        }
    }
    const std::optional<Callable> function = called(context, module, facts, call);
    if (!function) {
        return std::nullopt;
    }
    return function->throws ? built_in_type(context, kResult) : function->result;
}

[[nodiscard]] std::optional<KnownType> propagated_type(const Context& context, ModuleId module,
                                                       const BodyFacts& facts,
                                                       const Propagate& propagate) {
    const SyntaxTree& syntax = tree(context, module);
    const ExprId operand = without_parentheses(syntax, propagate.operand);
    if (const auto* call = std::get_if<Call>(&syntax.expr(operand).data)) {
        const std::optional<Callable> function = called(context, module, facts, *call);
        if (function && function->throws) {
            return function->result;
        }
    }
    const std::optional<KnownType>& value = facts.expr_types[operand.index];
    return value ? success_type(context, *value) : std::nullopt;
}

// Why the members of a value of the type are left to a later rule or slice, when they are.
[[nodiscard]] std::optional<DeferReason> receiver_deferral(const Context& context,
                                                           const KnownType& receiver) {
    const SymbolKind kind = symbol(context.result, receiver.type).kind;
    if (kind == SymbolKind::generic_param) {
        return DeferReason::generic_type;
    }
    if (kind == SymbolKind::interface) {
        return DeferReason::unknown_receiver;
    }
    // Slice 5 reports the unhandled result, which says more than a missing member.
    if (receiver.type == builtin(context, kResult)) {
        return DeferReason::result_value;
    }
    return std::nullopt;
}

// NX0301 for a member that a value of the type does not have, or one that cannot be used so.
[[nodiscard]] Outcome no_value_member(Context& context, ModuleId module, PendingKind kind,
                                      SymbolId type, Span name_span, std::string_view name,
                                      Placement placement) {
    report(context, module,
           Pending{.kind = kind, .primary = name_span, .owner = type, .subject = {}, .text = name},
           placement);
    return Failed{};
}

// The next expression down the chain that gives an initializer its type: through parentheses, the
// bases of members, the operands of "?" and the callees of calls.
[[nodiscard]] std::optional<ExprId> spine_child(const SyntaxTree& syntax, ExprId expr) noexcept {
    const ExprData& data = syntax.expr(expr).data;
    if (const auto* paren = std::get_if<Paren>(&data)) {
        return paren->inner;
    }
    if (const auto* member = std::get_if<Member>(&data)) {
        return member->base;
    }
    if (const auto* propagate = std::get_if<Propagate>(&data)) {
        return propagate->operand;
    }
    if (const auto* call = std::get_if<Call>(&data)) {
        return call->callee;
    }
    return std::nullopt;
}

// The path at the bottom of that chain. A path is one list handle, so it is returned by value.
[[nodiscard]] std::optional<Path> spine_path(const SyntaxTree& syntax, ExprId expr) noexcept {
    while (const std::optional<ExprId> child = spine_child(syntax, expr)) {
        expr = *child;
    }
    const auto* path = std::get_if<PathExpr>(&syntax.expr(expr).data);
    return path != nullptr ? std::optional{path->path} : std::nullopt;
}

// The constant of the package that a path of module scope goes through: its first segment, after
// the modules that lead to it.
[[nodiscard]] std::optional<SymbolId> constant_on(const Context& context, ModuleId module,
                                                  const Path& path) {
    const auto segments = tree(context, module).list(path.segments);
    std::optional<SymbolId> at =
        module_binding(context, module, spelling(context, segments.front()));
    if (at && symbol(context.result, *at).kind == SymbolKind::import_binding) {
        at = symbol(context.result, *at).target;
    }
    for (const Span name : segments | std::views::drop(1)) {
        if (!at || symbol(context.result, *at).kind != SymbolKind::module) {
            break;
        }
        at = module_member(context, *at, spelling(context, name), module).target;
    }
    if (!at || symbol(context.result, *at).kind != SymbolKind::constant) {
        return std::nullopt;
    }
    return at;
}

// A module constant, and the one that its initializer takes its type from.
struct Constant {
    ModuleId module;
    DeclId declaration;
    const ConstDecl* written{};
    std::optional<std::size_t> needs;  // an index into the constants
};

// Every module constant, in module order and then source order, with its link.
[[nodiscard]] std::vector<Constant> module_constants(const Context& context) {
    std::vector<Constant> constants;
    // By SymbolId::index, where the constant of that symbol is.
    std::vector<std::optional<std::size_t>> positions(context.result.symbols.size());
    const auto count = static_cast<std::uint32_t>(context.result.modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            const DeclId id = syntax.declaration_of(item);
            const auto* written = std::get_if<ConstDecl>(&syntax.decl(id).data);
            if (written == nullptr) {
                continue;
            }
            if (const auto own = declared_symbol(context, module, SymbolKind::constant, id)) {
                positions[own->index] = constants.size();
            }
            constants.push_back(
                Constant{.module = module, .declaration = id, .written = written, .needs = {}});
        }
    }
    for (Constant& constant : constants) {
        if (constant.written->type) {
            continue;  // its type is written, so it needs no other constant
        }
        const std::optional<Path> path =
            spine_path(tree(context, constant.module), constant.written->init);
        if (!path) {
            continue;
        }
        if (const auto other = constant_on(context, constant.module, *path)) {
            constant.needs = positions[other->index];
        }
    }
    return constants;
}

// The first name of a path of module scope, where there is no local, no self and no generic.
[[nodiscard]] std::optional<SymbolId> module_scope_name(const Context& context, ModuleId module,
                                                        std::string_view name) {
    const std::optional<SymbolId> binding = module_binding(context, module, name);
    if (!binding) {
        return prelude(context, name, false);
    }
    const Symbol& bound = symbol(context.result, *binding);
    return bound.kind == SymbolKind::import_binding ? bound.target : binding;
}

// The member of a value that the walk would resolve at a use from the module.
[[nodiscard]] std::optional<SymbolId> value_member(const Context& context, ModuleId module,
                                                   const std::optional<KnownType>& receiver,
                                                   std::string_view name) {
    if (!receiver || receiver_deferral(context, *receiver)) {
        return std::nullopt;
    }
    const std::optional<SymbolId> member = member_of(context, receiver->type, name);
    if (!member || !is_visible(context, *member, module)) {
        return std::nullopt;
    }
    const Symbol& found = symbol(context.result, *member);
    const bool of_value = found.kind != SymbolKind::enum_case && !found.is_static;
    return of_value ? member : std::nullopt;
}

// What a further segment of a path resolves to: an item of a module, a static method or a case of
// a type, or a member of a value.
[[nodiscard]] std::optional<SymbolId> next_symbol(const Context& context, ModuleId module,
                                                  SymbolId before, Span name) {
    if (symbol(context.result, before).kind == SymbolKind::module) {
        const Step step = module_step(context, module, before, name);
        return step ? std::optional{*step} : std::nullopt;
    }
    const std::string_view text = spelling(context, name);
    if (const std::optional<SymbolId> type = unaliased(context, before)) {
        const SymbolKind kind = symbol(context.result, *type).kind;
        if (kind == SymbolKind::struct_type || kind == SymbolKind::enum_type ||
            kind == SymbolKind::interface || kind == SymbolKind::builtin_type) {
            const std::optional<SymbolId> member = member_of(context, *type, text);
            if (!member || !is_visible(context, *member, module)) {
                return std::nullopt;
            }
            const Symbol& found = symbol(context.result, *member);
            const bool of_type = found.kind == SymbolKind::enum_case || found.is_static;
            return of_type ? member : std::nullopt;
        }
    }
    return value_member(context, module, context.symbol_types[before.index], text);
}

[[nodiscard]] std::optional<SymbolId> path_symbol(const Context& context, ModuleId module,
                                                  const Path& path) {
    const auto segments = tree(context, module).list(path.segments);
    std::optional<SymbolId> at =
        module_scope_name(context, module, spelling(context, segments.front()));
    for (const Span name : segments | std::views::drop(1)) {
        if (!at) {
            break;
        }
        at = next_symbol(context, module, *at, name);
    }
    return at;
}

// What one expression of a spine resolves to, the ones below it already being in the facts.
[[nodiscard]] std::optional<SymbolId> spine_symbol(const Context& context, ModuleId module,
                                                   const BodyFacts& facts, ExprId expr) {
    const SyntaxTree& syntax = tree(context, module);
    const ExprData& data = syntax.expr(expr).data;
    if (const auto* path = std::get_if<PathExpr>(&data)) {
        return path_symbol(context, module, path->path);
    }
    if (const auto* member = std::get_if<Member>(&data)) {
        return value_member(context, module, facts.expr_types[member->base.index],
                            spelling(context, syntax.span(member->name)));
    }
    if (const auto* literal = std::get_if<StructLiteral>(&data)) {
        const std::optional<SymbolId> named = path_symbol(context, module, literal->path);
        const std::optional<SymbolId> type = named ? unaliased(context, *named) : std::nullopt;
        const bool is_struct =
            type && symbol(context.result, *type).kind == SymbolKind::struct_type;
        return is_struct ? type : std::nullopt;
    }
    return std::nullopt;
}

// The type that the walk of an initializer would give it, from its spine alone and with nothing
// reported. The facts that it sets on the way are cleared again.
[[nodiscard]] std::optional<KnownType> spine_type(const Context& context, ModuleId module,
                                                  ExprId initializer, BodyFacts& facts,
                                                  std::vector<ExprId>& spine) {
    const SyntaxTree& syntax = tree(context, module);
    spine.clear();
    for (std::optional<ExprId> at = initializer; at; at = spine_child(syntax, *at)) {
        spine.push_back(*at);
    }
    for (const ExprId expr : spine | std::views::reverse) {
        facts.expr_symbols[expr.index] = spine_symbol(context, module, facts, expr);
        facts.expr_types[expr.index] = type_of_expression(context, module, facts, expr);
    }
    const std::optional<KnownType> type = facts.expr_types[initializer.index];
    for (const ExprId expr : spine) {
        facts.expr_symbols[expr.index].reset();
        facts.expr_types[expr.index].reset();
    }
    return type;
}

}  // namespace

std::optional<KnownType> type_of_written(const Context& context, ModuleId module, TypeId type) {
    if (std::holds_alternative<ArrayType>(tree(context, module).type(type).data)) {
        return builtin(context, kArrayTypeName).transform([module, type](SymbolId array) {
            return KnownType{.type = array, .written = WrittenType{.module = module, .node = type}};
        });
    }
    const std::optional<SymbolId> named = named_type_symbol(context, module, type);
    if (!named) {
        return std::nullopt;
    }
    if (symbol(context.result, *named).kind == SymbolKind::type_alias) {
        return follow_aliases(context, *named).transform([](const AliasEnd& end) {
            return KnownType{.type = end.type,
                             .written = WrittenType{.module = end.module, .node = end.node}};
        });
    }
    return KnownType{.type = *named, .written = WrittenType{.module = module, .node = type}};
}

std::optional<KnownType> type_of_expression(const Context& context, ModuleId module,
                                            const BodyFacts& facts, ExprId expr) {
    const ExprData& data = tree(context, module).expr(expr).data;
    const std::optional<SymbolId> named = facts.expr_symbols[expr.index];
    if (std::holds_alternative<PathExpr>(data) || std::holds_alternative<Member>(data) ||
        std::holds_alternative<SelfExpr>(data)) {
        // Only a symbol that is a value has a type here.
        return named ? context.symbol_types[named->index] : std::nullopt;
    }
    if (std::holds_alternative<StructLiteral>(data)) {
        return named.transform(
            [](SymbolId type) { return KnownType{.type = type, .written = std::nullopt}; });
    }
    if (const auto* paren = std::get_if<Paren>(&data)) {
        return facts.expr_types[paren->inner.index];
    }
    if (const auto* call = std::get_if<Call>(&data)) {
        return call_type(context, module, facts, *call);
    }
    if (const auto* propagate = std::get_if<Propagate>(&data)) {
        return propagated_type(context, module, facts, *propagate);
    }
    return std::nullopt;
}

Outcome lookup_value_member(Context& context, ModuleId module,
                            const std::optional<KnownType>& receiver, std::string_view name,
                            Span name_span, Placement placement) {
    if (!receiver) {
        return Deferred{DeferReason::unknown_receiver};
    }
    if (const std::optional<DeferReason> reason = receiver_deferral(context, *receiver)) {
        return Deferred{*reason};
    }
    const std::optional<SymbolId> member = member_of(context, receiver->type, name);
    if (!member) {
        if (generic_impl_supplies(context, receiver->type, name)) {
            return Deferred{DeferReason::generic_type};
        }
        return no_value_member(context, module, PendingKind::no_member, receiver->type, name_span,
                               name, placement);
    }
    const Symbol& found = symbol(context.result, *member);
    if (found.kind == SymbolKind::enum_case) {
        return no_value_member(context, module, PendingKind::is_a_case, receiver->type, name_span,
                               name, placement);
    }
    if (found.is_static) {
        return no_value_member(context, module, PendingKind::is_static_fn, receiver->type,
                               name_span, name, placement);
    }
    return visible_member(context, module, *member, name_span, placement);
}

std::vector<std::pair<ModuleId, DeclId>> constant_order(const Context& context) {
    const std::vector<Constant> constants = module_constants(context);
    std::vector<std::pair<ModuleId, DeclId>> order;
    order.reserve(constants.size());
    std::vector<bool> taken(constants.size());
    std::vector<std::size_t> chain;
    // A constant without annotation comes after the ones that its links lead to. A cycle ends the
    // chain at a constant that is taken, so none of its members finds a type.
    for (std::size_t first = 0; first < constants.size(); ++first) {
        chain.clear();
        std::optional<std::size_t> at = first;
        while (at && !taken[*at] && !constants[*at].written->type) {
            taken[*at] = true;
            chain.push_back(*at);
            at = constants[*at].needs;
        }
        for (const std::size_t index : chain | std::views::reverse) {
            order.emplace_back(constants[index].module, constants[index].declaration);
        }
    }
    // Nothing waits for a written type, and the initializer may use any of the constants above.
    for (const Constant& constant : constants) {
        if (constant.written->type) {
            order.emplace_back(constant.module, constant.declaration);
        }
    }
    return order;
}

void infer_constant_types(Context& context, std::span<const std::pair<ModuleId, DeclId>> order,
                          std::span<BodyFacts> facts) {
    std::vector<ExprId> spine;
    for (const auto& [module, id] : order) {
        const auto* written = std::get_if<ConstDecl>(&tree(context, module).decl(id).data);
        const std::optional<SymbolId> own =
            declared_symbol(context, module, SymbolKind::constant, id);
        if (written == nullptr || written->type || !own || !holds_name(context, module, *own)) {
            continue;
        }
        context.symbol_types[own->index] =
            spine_type(context, module, written->init, facts[module.index], spine);
    }
}

}  // namespace nex::names::detail
