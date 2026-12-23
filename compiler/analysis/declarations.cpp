// The types of declarations. Every walk is iterative: a written type is typed from its innermost
// parts out, and both kinds of cycle are the strongly connected components of a graph. The graph of
// containment has a node for each type as well as for each declaration, so that a type that many
// fields hold is walked once.
#include "analysis/declarations.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/integer.hpp"
#include "analysis/needs.hpp"
#include "analysis/view_headers.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// ----- Written types -----

// The number of generic parameters that the declaration of a struct or enum has.
[[nodiscard]] std::size_t generic_count(const Context& context, const names::Symbol& type) {
    if (!type.module) {
        return 0;
    }
    const SyntaxTree& syntax = tree(context, *type.module);
    if (const auto* structure = std::get_if<StructId>(&type.site)) {
        return syntax.list(syntax.struct_decl(*structure).generics).size();
    }
    if (const auto* enumeration = std::get_if<EnumId>(&type.site)) {
        return syntax.list(syntax.enum_decl(*enumeration).generics).size();
    }
    return 0;
}

// nullopt for a hidden type, which no type position names.
[[nodiscard]] constexpr std::optional<BuiltinShape> builtin_shape(std::string_view name) noexcept {
    const auto found = std::ranges::find(kBuiltinShapes, name, &BuiltinShape::name);
    if (found == kBuiltinShapes.end()) {
        return std::nullopt;
    }
    return *found;
}

[[nodiscard]] std::string arity_message(std::string_view name, std::size_t expected,
                                        std::size_t found) {
    if (expected == 0) {
        return std::format("`{}` takes no type arguments", name);
    }
    return std::format("`{}` takes {} type argument{}, not {}", name, expected,
                       expected == 1 ? "" : "s", found);
}

// The type of a named type whose arguments are typed: R14, E4a and what the name is.
[[nodiscard]] TypeRef named_type(Context& context, ModuleId module, TypeId type,
                                 const NamedType& named, Placement placement) {
    TypeTable& types = context.result.types;
    const SyntaxTree& syntax = tree(context, module);
    const std::optional<SymbolId> id = context.queries.written_type(module, type);
    if (!id) {
        return types.of(TypeKind::error);  // unresolved, which names reports
    }
    const names::Symbol& written = names::symbol(context.resolution, *id);
    const Span at = syntax.span(syntax.type(type).span);
    if (written.kind == SymbolKind::interface) {
        report(context, module, kTypeMismatch, at,
               std::format("`{}` is an interface, not a value type", written.name), placement);
        return types.of(TypeKind::error);
    }

    const std::optional<BuiltinShape> shape =
        written.kind == SymbolKind::builtin_type ? builtin_shape(written.name) : std::nullopt;
    const bool is_nominal =
        written.kind == SymbolKind::struct_type || written.kind == SymbolKind::enum_type;
    std::size_t expected = 0;
    if (shape) {
        expected = shape->arguments;
    } else if (is_nominal) {
        expected = generic_count(context, written);
    }

    std::vector<TypeRef> arguments;
    bool has_error = false;
    for (const TypeId argument : syntax.list(named.type_args)) {
        const TypeRef typed = context.declared.written[module.index][argument.index].value_or(
            types.of(TypeKind::error));
        has_error = has_error || types.get(typed).kind == TypeKind::error;
        arguments.push_back(typed);
    }
    if (arguments.size() != expected) {
        report(context, module, kTypeMismatch, at,
               arity_message(written.name, expected, arguments.size()), placement);
        return types.of(TypeKind::error);
    }
    if (has_error) {
        return types.of(TypeKind::error);
    }

    if (written.kind == SymbolKind::type_alias) {
        return declared_type(context, *id).value_or(types.of(TypeKind::error));
    }
    if (shape) {
        return types.intern(TypeData{
            .kind = shape->kind, .arguments = types.list(arguments), .length = {}, .symbol = {}});
    }
    if (is_nominal) {
        const TypeKind kind =
            written.kind == SymbolKind::struct_type ? TypeKind::structure : TypeKind::enumeration;
        return types.intern(
            TypeData{.kind = kind, .arguments = types.list(arguments), .length = {}, .symbol = id});
    }
    if (written.kind == SymbolKind::generic_param) {
        return types.intern(
            TypeData{.kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = id});
    }
    return types.of(TypeKind::error);
}

// The length of an array type: that of an integer literal, in parentheses or not, or the value of
// another constant expression. Where there is none, the kind of the type of the array: error where
// it is reported or depends on something that is, handed_off where what it reads has no type.
[[nodiscard]] std::expected<std::uint64_t, TypeKind>
array_length(Context& context, ModuleId module, ExprId length, Placement placement) {
    const SyntaxTree& syntax = tree(context, module);
    const ExprNode* node = &syntax.expr(length);
    while (const auto* parenthesized = std::get_if<Paren>(&node->data)) {
        node = &syntax.expr(parenthesized->inner);
    }
    const auto* literal = std::get_if<Literal>(&node->data);
    if (literal == nullptr || literal->kind != LiteralKind::integer) {
        if (!context.computed_length) {
            return std::unexpected{TypeKind::error};
        }
        return context.computed_length(module, length, placement);
    }
    const Span at = syntax.span(node->span);
    const std::optional<ExactInteger> value = ExactInteger::parse(spelling(context, at));
    if (!value) {
        report(
            context, module, kConstantOverflow, at,
            std::format("the integer has over {} bits, a limit of this compiler", kMaxIntegerBits),
            placement);
        return std::unexpected{TypeKind::error};
    }
    const std::optional<std::uint64_t> fits = value->as_unsigned();
    if (!fits) {
        report(context, module, kBadConversion, at, "the array length does not fit `usize`",
               placement);
        return std::unexpected{TypeKind::error};
    }
    // No walk types a literal length, so its type is recorded here, with that of its parentheses.
    const ExprInfo typed{.type = context.result.types.of(TypeKind::usize),
                         .converted = std::nullopt};
    std::vector<std::optional<ExprInfo>>& expressions =
        context.result.modules[module.index].expressions;
    for (ExprId at_level = length;;) {
        expressions[at_level.index] = typed;
        const auto* parenthesized = std::get_if<Paren>(&syntax.expr(at_level).data);
        if (parenthesized == nullptr) {
            break;
        }
        at_level = parenthesized->inner;
    }
    return *fits;
}

[[nodiscard]] TypeRef array_type(Context& context, ModuleId module, const ArrayType& array,
                                 Placement placement) {
    TypeTable& types = context.result.types;
    const TypeRef element = context.declared.written[module.index][array.element.index].value_or(
        types.of(TypeKind::error));
    const std::expected<std::uint64_t, TypeKind> length =
        array_length(context, module, array.length, placement);
    if (types.get(element).kind == TypeKind::error) {
        return types.of(TypeKind::error);
    }
    if (!length) {
        return types.of(length.error());
    }
    return types.intern(TypeData{.kind = TypeKind::array,
                                 .arguments = types.list(std::array{element}),
                                 .length = *length,
                                 .symbol = {}});
}

// Records the type arguments of a written type that is a generic struct or enum, or an alias of
// one.
void record_written(Context& context, ModuleId module, TypeId written, TypeRef type) {
    const TypeData& data = context.result.types.get(type);
    const bool nominal = data.kind == TypeKind::structure || data.kind == TypeKind::enumeration;
    if (!nominal || !data.symbol || data.arguments == ListRef{}) {
        return;
    }
    context.result.modules[module.index].generic_types.insert_or_assign(
        written.index,
        GenericUse{.declaration = *data.symbol, .type_arguments = data.arguments, .arguments = {}});
}

// ----- Declarations -----

// Visits every declaration of the package, under its attributes, in diagnostic order.
void for_each_declaration(const Context& context,
                          const std::function<void(ModuleId, DeclId)>& visit) {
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

// A type that a struct or enum holds by value, and where it is written.
struct Held {
    TypeRef type;
    Span at;
};

// A struct or enum, the type that it is in its own declaration, and the types of its fields or
// payloads in source order.
struct Nominal {
    ModuleId module;
    SymbolId symbol;
    TypeRef self;
    std::vector<Held> members;
};

// The types of a signature, with its parameters in order.
[[nodiscard]] FnTypes signature_types(Context& context, ModuleId module,
                                      const FnSignature& signature) {
    FnTypes types{.params = {},
                  .modes = {},
                  .result = context.result.types.of(TypeKind::void_type),
                  .throws = std::nullopt};
    for (const Param param : tree(context, module).list(signature.params)) {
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
        context.result.modules[module.index].bindings.insert_or_assign(
            ParameterSite{.fn = fn, .index = index}, types.params[index]);
    }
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
    context.declared.functions.insert_or_assign(signature->symbol, std::move(types));
}

// The type of a struct or enum in its own declaration: over its own generic parameters.
[[nodiscard]] TypeRef own_type(Context& context, ModuleId module, TypeKind kind, SymbolId symbol,
                               names::SymbolSite site, std::size_t generics) {
    std::vector<TypeRef> arguments;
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

void declare_struct(Context& context, ModuleId module, StructId id,
                    std::vector<Nominal>& nominals) {
    const auto symbol = context.queries.declared(module, SymbolKind::struct_type, id);
    if (!symbol) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const StructDecl& declaration = syntax.struct_decl(id);
    const TypeRef self = own_type(context, module, TypeKind::structure, *symbol, id,
                                  syntax.list(declaration.generics).size());
    set_type(context, *symbol, self);
    Nominal nominal{.module = module, .symbol = *symbol, .self = self, .members = {}};
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* field = std::get_if<Field>(&data)) {
            const TypeRef type =
                type_of_written(context, module, field->type, Placement::signature);
            set_type(context, context.queries.declared(module, SymbolKind::field, member), type);
            nominal.members.push_back(
                Held{.type = type, .at = syntax.span(syntax.type(field->type).span)});
        } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
            declare_function(context, module, method->fn, self, *symbol, method->receiver);
        }
    }
    nominals.push_back(std::move(nominal));
}

void declare_enum(Context& context, ModuleId module, EnumId id, std::vector<Nominal>& nominals) {
    const auto symbol = context.queries.declared(module, SymbolKind::enum_type, id);
    if (!symbol) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const EnumDecl& declaration = syntax.enum_decl(id);
    const TypeRef self = own_type(context, module, TypeKind::enumeration, *symbol, id,
                                  syntax.list(declaration.generics).size());
    set_type(context, *symbol, self);
    Nominal nominal{.module = module, .symbol = *symbol, .self = self, .members = {}};
    std::uint32_t index = 0;
    for (const EnumCase enum_case : syntax.list(declaration.cases)) {
        std::vector<TypeRef> payload;
        for (const TypeId written : syntax.list(enum_case.payload)) {
            const TypeRef type = type_of_written(context, module, written, Placement::signature);
            payload.push_back(type);
            nominal.members.push_back(
                Held{.type = type, .at = syntax.span(syntax.type(written).span)});
        }
        if (const auto own = context.queries.declared(module, SymbolKind::enum_case, id, index++)) {
            context.declared.payloads.insert_or_assign(*own, std::move(payload));
        }
    }
    nominals.push_back(std::move(nominal));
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

// A method of an impl for an exact type (S6): it is found by that type and its name, unless it
// takes the name of another member of the type, which is NX0303 at its name. Of two impls the later
// is the one. A pass that is not the last reports nothing: it can be made before the lengths that
// some targets need are known, and the last one starts with none held.
void declare_exact_method(Context& context, ModuleId module, TypeRef target, FnId fn,
                          bool last_pass) {
    const std::optional<names::Signature> signature = context.queries.function(module, fn);
    if (!signature) {
        // Names resolves every method of an impl for an exact type, so a method with no signature
        // is one that names rejected as a duplicate, and it has said so (NX0303) already.
        return;
    }
    const Span at = tree(context, module).span(tree(context, module).fn(fn).signature.name);
    const std::string_view name = spelling(context, at);
    const std::optional<SymbolId> owner = type_owner(context, target);
    const bool taken = (owner && context.queries.member_of(*owner, name)) ||
                       context.declared.exact_methods.contains({target, name});
    if (!taken) {
        context.declared.exact_methods.emplace(std::pair{target, name}, signature->symbol);
    } else if (last_pass) {
        report(context, module, kDuplicateName, at,
               std::format("`{}` is already a member of `{}`", name,
                           context.result.types.spell(target, context.resolution)));
    }
}

void declare_impl(Context& context, ModuleId module, ImplId id, bool last_pass) {
    const SyntaxTree& syntax = tree(context, module);
    const ImplDecl& declaration = syntax.impl_decl(id);
    const TypeRef target = type_of_written(context, module, declaration.type, Placement::other);
    const bool exact = is_exact_target(context.result.types, target);
    for (const MemberId member : syntax.list(declaration.methods)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            declare_function(context, module, method->fn, target, std::nullopt, method->receiver);
            if (exact) {
                declare_exact_method(context, module, target, method->fn, last_pass);
            }
        }
    }
}

// The generic parameters that each struct and enum holds by value: the least set that is closed
// under arrays, Option, Result and the structs and enums that hold parameters of their own. A fact
// is a type and a parameter that it holds, and each one moves to the users of the type once.
class HeldParameters {
public:
    HeldParameters(const TypeTable& types, std::span<const Nominal> nominals)
        : types_{types}, instances_(nominals.size()) {
        for (std::uint32_t declaration = 0; declaration < nominals.size(); ++declaration) {
            declarations_.emplace(nominals[declaration].symbol, declaration);
            const std::vector<TypeRef> own = types.arguments(nominals[declaration].self);
            for (std::size_t index = 0; index < own.size(); ++index) {
                parameters_.emplace(own[index], Parameter{declaration, index});
            }
        }
        for (std::uint32_t declaration = 0; declaration < nominals.size(); ++declaration) {
            for (const Held& member : nominals[declaration].members) {
                reach(member.type).member_of.push_back(declaration);
            }
        }
        add_users();
        while (!facts_.empty()) {
            const auto [type, parameter] = facts_.back();
            facts_.pop_back();
            move_up(type, parameter);
        }
    }

    // The declaration that a struct or enum type names.
    [[nodiscard]] std::optional<std::uint32_t> declaration(SymbolId symbol) const {
        const auto found = declarations_.find(symbol);
        if (found == declarations_.end()) {
            return std::nullopt;
        }
        return found->second;
    }

    [[nodiscard]] bool holds(std::uint32_t declaration, std::size_t index) const {
        return held_.contains(Parameter{declaration, index});
    }

private:
    // A declaration and the position of one of its generic parameters.
    using Parameter = std::pair<std::uint32_t, std::size_t>;

    // A type that is made of another one.
    struct User {
        TypeRef type;
        std::optional<Parameter> argument_of;  // set for an argument of a struct or enum
    };

    struct Node {
        std::vector<User> users;
        std::vector<std::uint32_t> member_of;  // declarations with a field or payload of the type
        std::set<TypeRef> holds;               // generic parameter types
    };

    Node& reach(TypeRef type) {
        const auto [at, added] = found_.try_emplace(type);
        if (added) {
            pending_.push_back(type);
        }
        return at->second;
    }

    // Reaches every part of every type, and records what each part is used in.
    void add_users() {
        while (!pending_.empty()) {
            const TypeRef type = pending_.back();
            pending_.pop_back();
            const TypeData& data = types_.get().get(type);
            const bool is_nominal =
                data.kind == TypeKind::structure || data.kind == TypeKind::enumeration;
            const std::optional<std::uint32_t> named =
                is_nominal && data.symbol ? declaration(*data.symbol) : std::nullopt;
            if (named) {
                instances_[*named].push_back(type);
            }
            const std::vector<TypeRef> arguments = types_.get().arguments(type);
            for (std::size_t index = 0; index < arguments.size(); ++index) {
                Node& part = reach(arguments[index]);
                if (named) {
                    part.users.push_back(
                        User{.type = type, .argument_of = Parameter{*named, index}});
                } else if (data.kind == TypeKind::array || data.kind == TypeKind::option ||
                           data.kind == TypeKind::result) {
                    part.users.push_back(User{.type = type, .argument_of = std::nullopt});
                }
            }
            if (data.kind == TypeKind::generic_param) {
                add(type, type);
            }
        }
    }

    void add(TypeRef type, TypeRef parameter) {
        if (found_.at(type).holds.insert(parameter).second) {
            facts_.emplace_back(type, parameter);
        }
    }

    void move_up(TypeRef type, TypeRef parameter) {
        const Node& node = found_.at(type);
        for (const User& user : node.users) {
            if (!user.argument_of || held_.contains(*user.argument_of)) {
                add(user.type, parameter);
            }
        }
        const auto own = parameters_.find(parameter);
        if (own == parameters_.end()) {
            return;
        }
        for (const std::uint32_t declaration : node.member_of) {
            if (declaration == own->second.first && held_.insert(own->second).second) {
                pass_arguments(own->second);
            }
        }
    }

    // A parameter that is now held by value: every instance holds what its argument does.
    void pass_arguments(Parameter parameter) {
        for (const TypeRef instance : instances_[parameter.first]) {
            const TypeRef argument = types_.get().argument(instance, parameter.second);
            for (const TypeRef held : found_.at(argument).holds) {
                add(instance, held);
            }
        }
    }

    std::reference_wrapper<const TypeTable> types_;
    std::vector<std::vector<TypeRef>> instances_;  // by declaration
    std::map<SymbolId, std::uint32_t> declarations_;
    std::map<TypeRef, Parameter> parameters_;  // by generic parameter type
    std::map<TypeRef, Node> found_;
    std::set<Parameter> held_;
    std::vector<TypeRef> pending_;
    std::vector<std::pair<TypeRef, TypeRef>> facts_;  // a type, and a parameter it holds
};

// R8: the structs and enums that contain themselves by value. The nodes of the graph are the
// declarations, in diagnostic order, and then the types that they hold, directly or not. A struct
// or enum type leads to its declaration and to the arguments that the declaration holds by value,
// and an array, an Option or a Result to its parts.
class Containment {
public:
    Containment(const TypeTable& types, const HeldParameters& held_parameters,
                std::span<const Nominal> nominals)
        : types_{types}, held_{held_parameters}, graph_(nominals.size()) {
        for (std::uint32_t node = 0; node < nominals.size(); ++node) {
            for (const Held& held : nominals[node].members) {
                const std::uint32_t to = node_of(held.type);
                graph_[node].push_back(to);
            }
        }
        while (!pending_.empty()) {
            const auto [type, node] = pending_.back();
            pending_.pop_back();
            add_arcs(type, node);
        }
    }

    [[nodiscard]] const Graph& graph() const noexcept { return graph_; }

    // The node of a type that the constructor has reached.
    [[nodiscard]] std::uint32_t node_of_held(TypeRef type) const { return nodes_.at(type); }

private:
    [[nodiscard]] std::uint32_t node_of(TypeRef type) {
        const auto [at, added] =
            nodes_.try_emplace(type, static_cast<std::uint32_t>(graph_.size()));
        if (added) {
            graph_.emplace_back();
            pending_.emplace_back(type, at->second);
        }
        return at->second;
    }

    void add_arc(std::uint32_t from, TypeRef type) {
        const std::uint32_t to = node_of(type);
        graph_[from].push_back(to);
    }

    void add_arcs(TypeRef type, std::uint32_t node) {
        const TypeData& data = types_.get().get(type);
        switch (data.kind) {
            case TypeKind::structure:
            case TypeKind::enumeration: {
                const std::optional<std::uint32_t> named =
                    data.symbol ? held_.get().declaration(*data.symbol) : std::nullopt;
                if (!named) {
                    break;
                }
                graph_[node].push_back(*named);
                const std::vector<TypeRef> arguments = types_.get().arguments(type);
                for (std::size_t index = 0; index < arguments.size(); ++index) {
                    if (held_.get().holds(*named, index)) {
                        add_arc(node, arguments[index]);
                    }
                }
                break;
            }
            case TypeKind::array:
            case TypeKind::option:
            case TypeKind::result:
                for (const TypeRef part : types_.get().arguments(type)) {
                    add_arc(node, part);
                }
                break;
            default:
                break;  // a view, a buffer and the rest hold nothing of these by value
        }
    }

    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<const HeldParameters> held_;
    Graph graph_;
    std::map<TypeRef, std::uint32_t> nodes_;
    std::vector<std::pair<TypeRef, std::uint32_t>> pending_;
};

// One NX0401 for each cycle of containment, in its first declaration, at the first field or payload
// type that leads on round it.
void report_containment(Context& context, const HeldParameters& held_parameters,
                        std::span<const Nominal> nominals) {
    const Containment containment{context.result.types, held_parameters, nominals};
    const Components components = strongly_connected(containment.graph());
    std::vector<std::size_t> component_of(containment.graph().size());
    for (std::size_t index = 0; index < components.size(); ++index) {
        for (const std::uint32_t node : components[index]) {
            component_of[node] = index;
        }
    }
    for (const std::vector<std::uint32_t>& component : components) {
        if (!is_cycle(containment.graph(), component)) {
            continue;
        }
        // Types hold only smaller types, so a cycle has a declaration, and declarations are the
        // least nodes.
        const std::uint32_t first = std::ranges::min(component);
        const Nominal& nominal = nominals[first];
        const auto leading = std::ranges::find_if(nominal.members, [&](const Held& held) {
            return component_of[containment.node_of_held(held.type)] == component_of[first];
        });
        if (leading == nominal.members.end()) {
            continue;  // cannot happen: every arc of a declaration is one of its members
        }
        report(context, nominal.module, kTypeMismatch, leading->at,
               std::format("`{}` contains itself by value",
                           names::symbol(context.resolution, nominal.symbol).name),
               Placement::signature);
    }
}

// What holders_of looks for: a view or a str, any borrowable storage, or a view that a struct may
// hold: not one in an enum payload or in a type argument, which is reported there.
enum class Sought : std::uint8_t { view, borrowable, sound_view };

[[nodiscard]] constexpr bool is_sought(TypeKind kind, Sought sought) noexcept {
    using enum TypeKind;
    switch (kind) {
        case view:
        case view_mut:
        case str:
            return true;
        case array:
        case buffer:
        case string:
            return sought == Sought::borrowable;
        default:
            return false;
    }
}

// Which nodes hold what is sought: the ones that are it, and all that lead to one of them.
[[nodiscard]] std::vector<bool>
spread_to_holders(std::span<const std::vector<std::uint32_t>> holders,
                  const std::vector<bool>& direct) {
    std::vector<bool> holds(holders.size());
    std::vector<std::uint32_t> reached;
    const auto reach = [&holds, &reached](std::uint32_t node) {
        if (!holds[node]) {
            holds[node] = true;
            reached.push_back(node);
        }
    };
    for (std::uint32_t node = 0; node < holders.size(); ++node) {
        if (direct[node]) {
            reach(node);
        }
    }
    while (!reached.empty()) {
        const std::uint32_t node = reached.back();
        reached.pop_back();
        for (const std::uint32_t holder : holders[node]) {
            reach(holder);
        }
    }
    return holds;
}

// The structs and enums that hold what is sought in a field or a payload, or a type that holds it
// or names a struct or enum that does. The nodes of the graph are the declarations, numbered as
// held_parameters numbers them, and the types that they hold, and a node holds what the nodes that
// it leads to hold, so a type is looked at once however many declarations hold it. A view is looked
// for in every type argument; borrowable storage, of a struct or enum, only in the arguments that
// it holds by value; a view that a struct may hold, in none of a struct or enum.
std::set<SymbolId> holders_of(const Context& context, const HeldParameters& held_parameters,
                              std::span<const Nominal> nominals, Sought sought) {
    const TypeTable& types = context.result.types;
    std::map<SymbolId, std::uint32_t> declaration_nodes;
    std::vector<std::vector<std::uint32_t>> holders;  // by node: the nodes that hold it
    std::vector<bool> direct;
    std::map<TypeRef, std::uint32_t> type_nodes;
    std::vector<std::pair<TypeRef, std::uint32_t>> pending;
    const auto add_node = [&holders, &direct] {
        holders.emplace_back();
        direct.push_back(false);
        return static_cast<std::uint32_t>(holders.size() - 1);
    };
    for (const Nominal& nominal : nominals) {
        declaration_nodes.emplace(nominal.symbol, add_node());
    }
    const auto node_of = [&](TypeRef type) {
        const auto [at, added] = type_nodes.try_emplace(type, 0);
        if (added) {
            at->second = add_node();
            pending.emplace_back(type, at->second);
        }
        return at->second;
    };
    for (const Nominal& nominal : nominals) {
        if (sought == Sought::sound_view && types.get(nominal.self).kind == TypeKind::enumeration) {
            continue;
        }
        for (const Held& member : nominal.members) {
            holders[node_of(member.type)].push_back(declaration_nodes.at(nominal.symbol));
        }
    }
    while (!pending.empty()) {
        const auto [type, node] = pending.back();
        pending.pop_back();
        const TypeData& data = types.get(type);
        direct[node] = is_sought(data.kind, sought);
        const std::optional<std::uint32_t> named =
            data.symbol ? held_parameters.declaration(*data.symbol) : std::nullopt;
        if (named) {
            holders[*named].push_back(node);
        }
        const std::vector<TypeRef> arguments = types.arguments(type);
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            if (sought == Sought::view || !named ||
                (sought == Sought::borrowable && held_parameters.holds(*named, index))) {
                holders[node_of(arguments[index])].push_back(node);
            }
        }
    }
    const std::vector<bool> holds = spread_to_holders(holders, direct);
    std::set<SymbolId> found;
    for (const auto& [symbol, node] : declaration_nodes) {
        if (holds[node]) {
            found.insert(symbol);
        }
    }
    return found;
}

}  // namespace

TypeRef type_of_written(Context& context, ModuleId module, TypeId type, Placement placement) {
    if (context.pending.contains({module.index, type.index})) {
        return context.result.types.of(TypeKind::error);  // typed once its length can be
    }
    std::vector<std::optional<TypeRef>>& typed = context.declared.written[module.index];
    const SyntaxTree& syntax = tree(context, module);

    // A type to type, the first time with its parts still to do and the second time with them done.
    struct Step {
        TypeId type;
        bool parts_done{};
    };

    std::vector<Step> work{{.type = type, .parts_done = false}};
    while (!work.empty()) {
        const Step step = work.back();
        work.pop_back();
        if (typed[step.type.index]) {
            continue;
        }
        const auto& data = syntax.type(step.type).data;
        const auto* named = std::get_if<NamedType>(&data);
        const auto* array = std::get_if<ArrayType>(&data);
        if (!step.parts_done) {
            work.push_back(Step{.type = step.type, .parts_done = true});
            if (named != nullptr) {
                for (const TypeId argument : syntax.list(named->type_args)) {
                    work.push_back(Step{.type = argument, .parts_done = false});
                }
            } else if (array != nullptr) {
                work.push_back(Step{.type = array->element, .parts_done = false});
            }
            continue;
        }
        TypeRef result = context.result.types.of(TypeKind::error);
        if (named != nullptr) {
            result = named_type(context, module, step.type, *named, placement);
        } else if (array != nullptr) {
            result = array_type(context, module, *array, placement);
        }
        typed[step.type.index] = result;
        record_written(context, module, step.type, result);
        if (named != nullptr && !syntax.list(named->type_args).empty()) {
            note_written(context, module, step.type, result, placement);
        }
        context.written.types.emplace_back(module, step.type);
    }
    return typed[type.index].value_or(context.result.types.of(TypeKind::error));
}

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
            if (function != context.declared.functions.end()) {
                function->second.params[unit.index] = type;
            }
            break;
        case LengthUnit::Slot::result:
            if (function != context.declared.functions.end()) {
                function->second.result = type;
            }
            break;
        case LengthUnit::Slot::throws:
            if (function != context.declared.functions.end()) {
                function->second.throws = type;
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
    const auto declare_all = [&context](std::vector<Nominal>& nominals, bool last_pass) {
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
        std::vector<Nominal> early;
        declare_all(early, false);
        if (context.resolve_units) {
            context.resolve_units();
        }
        context.pending.clear();
    }
    // The methods of the impls for exact types are held again, in the order of the declarations.
    context.declared.exact_methods.clear();
    std::vector<Nominal> nominals;
    declare_all(nominals, true);
    // The cycles of containment are reported in diagnostic order.
    std::ranges::sort(nominals, {}, [&context](const Nominal& nominal) {
        return std::pair{
            nominal.module.index,
            names::symbol(context.resolution, nominal.symbol).name_span.value_or(Span{}).begin};
    });
    const HeldParameters held{context.result.types, nominals};
    report_containment(context, held, nominals);
    context.declared.view_holders = holders_of(context, held, nominals, Sought::view);
    context.declared.borrowable_holders = holders_of(context, held, nominals, Sought::borrowable);
    // What a written type needs is known now: the conformances are declared, and the types of the
    // declarations are typed. A signature that misses a constraint rejects the signatures.
    check_pending_written(context);
    // After it, so that a view in a type argument is NX0602 and nothing else.
    const auto held_by_value = [&held](SymbolId type, std::size_t parameter) {
        const std::optional<std::uint32_t> declaration = held.declaration(type);
        return declaration && held.holds(*declaration, parameter);
    };
    check_view_headers(context, holders_of(context, held, nominals, Sought::sound_view),
                       held_by_value);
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
    const auto found = context.declared.functions.find(function);
    if (found == context.declared.functions.end()) {
        return std::nullopt;
    }
    return std::cref(found->second);
}

std::span<const TypeRef> payload_types(const Context& context, SymbolId enum_case) {
    note_read(context, enum_case);
    const auto found = context.declared.payloads.find(enum_case);
    return found == context.declared.payloads.end() ? std::span<const TypeRef>{}
                                                    : std::span<const TypeRef>{found->second};
}

}  // namespace nex::analysis::detail
