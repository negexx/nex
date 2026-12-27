// The types of declarations. Every walk is iterative: a written type is typed from its innermost
// parts out, and both kinds of cycle are the strongly connected components of a graph. The graph of
// what declarations hold has a node for each type as well as for each declaration, so that a type
// that many fields hold is walked once.
#include "analysis/declarations.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/integer.hpp"
#include "analysis/needs.hpp"
#include "analysis/view_headers.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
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

    std::vector<TypeRef>& arguments = context.type_arguments;
    arguments.clear();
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

// A type that a struct or enum holds by value, and where it is written.
struct Held {
    TypeRef type;
    Span at;
};

// A struct or enum, the type that it is in its own declaration, and where the types of its fields
// or payloads are among the members of all.
struct Nominal {
    ModuleId module;
    SymbolId symbol;
    TypeRef self;
    std::size_t first_member{};
    std::size_t member_count{};
};

// The structs and enums, and the types of the fields or payloads of each one in source order.
struct Nominals {
    std::vector<Nominal> declarations;
    std::vector<Held> members;
};

[[nodiscard]] std::span<const Held> members_of(const Nominals& nominals,
                                               const Nominal& nominal) noexcept {
    return std::span{nominals.members}.subspan(nominal.first_member, nominal.member_count);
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

// Gives visit each type argument of the type, in order, after its position.
template <std::invocable<std::size_t, TypeRef> Visit>
void for_each_argument(const TypeTable& types, TypeRef type, const Visit& visit) {
    const ListNode list = types.list_node(types.get(type).arguments);
    if (list.height == 0) {
        for (std::size_t at = 0; at < list.count; ++at) {
            visit(at, value_at(list, at));
        }
        return;
    }
    for (std::size_t at = 0; const TypeRef argument : types.arguments(type)) {
        visit(at++, argument);
    }
}

// An arc of the graph of what is held: from a declaration to the type of a field or a payload, from
// a type to one of its arguments, or from a struct or enum type to its declaration.
struct Link {
    std::uint32_t holder{};
    std::uint32_t held{};
    // Of an argument of a struct or enum: the generic parameter that it is given for. The link
    // counts where the declaration holds that parameter by value.
    CompactOptional<std::uint32_t> parameter;
    bool by_value{};  // not through a view or a Buffer
};

// The links by a number that some of them have, such as the node that is held.
class LinkIndex {
public:
    LinkIndex() = default;

    // number_of gives the number of a link, which is below count, or none.
    template <std::invocable<const Link&> NumberOf>
    LinkIndex(std::span<const Link> links, std::size_t count, const NumberOf& number_of)
        : begins_(count + 1) {
        for (const Link& link : links) {
            if (const CompactOptional<std::uint32_t> number = number_of(link)) {
                ++begins_[*number];
            }
        }
        // Each number is made the end of its links, and then moved to their begin as they are
        // placed, the last one first.
        std::uint32_t end = 0;
        for (std::uint32_t& begin : begins_) {
            end += begin;
            begin = end;
        }
        links_.resize(end);
        for (const Link& link : links | std::views::reverse) {
            if (const CompactOptional<std::uint32_t> number = number_of(link)) {
                links_[--begins_[*number]] = link;
            }
        }
    }

    // The links that have the number, in the order given.
    [[nodiscard]] std::span<const Link> of(std::uint32_t number) const noexcept {
        const std::uint32_t begin = begins_[number];
        return std::span{links_}.subspan(begin, begins_[number + 1] - begin);
    }

private:
    std::vector<std::uint32_t> begins_;  // by number, and the end of the last one
    std::vector<Link> links_;
};

// What the structs and enums hold, in one graph for all that is asked of it. Its nodes are the
// declarations, in the order given, and then the types of the table, by their numbers. The table
// and the declarations must outlive it, and no type may be made while it is used.
class HeldTypes {
public:
    // symbols: how many symbols the package has.
    HeldTypes(const TypeTable& types, const Nominals& nominals, std::size_t symbols)
        : types_{types}, nominals_{nominals}, declaration_of_(symbols), reached_(types.size()) {
        const std::span<const Nominal> declarations = nominals.declarations;
        first_parameter_.reserve(declarations.size() + 1);
        std::uint32_t parameters = 0;
        for (std::uint32_t number = 0; number < declarations.size(); ++number) {
            const Nominal& nominal = declarations[number];
            declaration_of_[nominal.symbol.index] = number;
            first_parameter_.push_back(parameters);
            parameters += static_cast<std::uint32_t>(types.arity(nominal.self));
        }
        first_parameter_.push_back(parameters);
        held_parameters_.resize(parameters);

        const std::vector<Link> links = links_of_all();
        by_held_ = LinkIndex{links, node_count(),
                             [](const Link& link) noexcept { return std::optional{link.held}; }};
        if (parameters != 0) {
            find_held_parameters(links);
        }
    }

    // The generic parameters that the declarations hold by value, by their position in each: the
    // least set that is closed under arrays, Option, Result and the structs and enums that hold
    // parameters of their own.
    [[nodiscard]] std::set<std::pair<SymbolId, std::size_t>> parameters() const {
        std::set<std::pair<SymbolId, std::size_t>> found;
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            const std::uint32_t first = first_parameter_[number];
            for (std::uint32_t at = first; at < first_parameter_[number + 1]; ++at) {
                if (held_parameters_[at]) {
                    found.emplace(nominals_.get().declarations[number].symbol, at - first);
                }
            }
        }
        return found;
    }

    // The declarations that hold a type of a kind that is sought in a field or a payload, or a type
    // that holds one or names a struct or enum that does. Of a struct or enum, only the type
    // arguments that it holds by value are looked at.
    [[nodiscard]] std::set<SymbolId> holders_of(bool (*sought)(TypeKind)) const {
        std::vector<bool> holds(node_count());
        std::vector<std::uint32_t> pending;
        const auto reach = [&holds, &pending](std::uint32_t node) {
            if (!holds[node]) {
                holds[node] = true;
                pending.push_back(node);
            }
        };
        for (std::uint32_t index = 0; index < reached_.size(); ++index) {
            const TypeRef type{.index = index};
            if (reached_[index] && sought(types_.get().get(type).kind)) {
                reach(node_of(type));
            }
        }
        while (!pending.empty()) {
            const std::uint32_t node = pending.back();
            pending.pop_back();
            for (const Link& link : by_held_.of(node)) {
                if (counts(link)) {
                    reach(link.holder);
                }
            }
        }
        std::set<SymbolId> found;
        for (std::uint32_t index = 0; index < declaration_of_.size(); ++index) {
            const CompactOptional<std::uint32_t> number = declaration_of_[index];
            if (number && holds[*number]) {
                found.emplace_hint(found.end(), SymbolId{.index = index});
            }
        }
        return found;
    }

    // R8: the graph of what is held by value, without the arcs of the nodes that lead to no cycle.
    // nullopt where there is no cycle, as in every program that is accepted.
    [[nodiscard]] std::optional<Graph> cycles() const {
        const std::vector<std::uint32_t> left = links_to_cycles();
        if (std::ranges::all_of(left, [](std::uint32_t links) { return links == 0; })) {
            return std::nullopt;
        }
        Graph graph(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            if (left[node] == 0) {
                continue;
            }
            for (const Link& link : by_held_.of(node)) {
                if (holds_by_value(link)) {
                    graph[link.holder].push_back(node);
                }
            }
        }
        return graph;
    }

    [[nodiscard]] std::uint32_t node_of(TypeRef type) const noexcept {
        return static_cast<std::uint32_t>(declaration_count()) + type.index;
    }

private:
    // That a type holds a generic parameter, and the fact about the same type that was found before
    // it.
    struct Fact {
        std::uint32_t node{};
        std::uint32_t parameter{};
        CompactOptional<std::uint32_t> previous;
    };

    [[nodiscard]] std::size_t declaration_count() const noexcept {
        return nominals_.get().declarations.size();
    }

    [[nodiscard]] std::size_t node_count() const noexcept {
        return declaration_count() + reached_.size();
    }

    [[nodiscard]] bool counts(const Link& link) const {
        return !link.parameter || held_parameters_[*link.parameter];
    }

    [[nodiscard]] bool holds_by_value(const Link& link) const {
        return link.by_value && counts(link);
    }

    // By node: how many of its links by value lead to a cycle or to a node that leads to one. A
    // node with no such link is on no cycle, and its holders are looked at without it.
    [[nodiscard]] std::vector<std::uint32_t> links_to_cycles() const {
        std::vector<std::uint32_t> left(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            for (const Link& link : by_held_.of(node)) {
                left[link.holder] += holds_by_value(link) ? 1U : 0U;
            }
        }
        std::vector<std::uint32_t> ended;
        ended.reserve(node_count());
        for (std::uint32_t node = 0; node < node_count(); ++node) {
            if (left[node] == 0) {
                ended.push_back(node);
            }
        }
        for (std::size_t next = 0; next < ended.size(); ++next) {
            for (const Link& link : by_held_.of(ended[next])) {
                if (holds_by_value(link) && --left[link.holder] == 0) {
                    ended.push_back(link.holder);
                }
            }
        }
        return left;
    }

    // Reaches every part of every type that a declaration holds.
    [[nodiscard]] std::vector<Link> links_of_all() {
        const Nominals& nominals = nominals_;
        std::vector<Link> links;
        links.reserve(nominals.members.size() + types_.get().size());
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            for (const Held& member : members_of(nominals, nominals.declarations[number])) {
                reached_[member.type.index] = true;
                links.push_back(Link{.holder = number,
                                     .held = node_of(member.type),
                                     .parameter = {},
                                     .by_value = true});
            }
        }
        // A type is made after its arguments, so one that is reached is reached before its turn.
        for (auto index = static_cast<std::uint32_t>(reached_.size()); index-- > 0;) {
            if (reached_[index]) {
                add_links(TypeRef{.index = index}, links);
            }
        }
        return links;
    }

    void add_links(TypeRef type, std::vector<Link>& links) {
        const TypeData& data = types_.get().get(type);
        const std::uint32_t node = node_of(type);
        const CompactOptional<std::uint32_t> named =
            data.symbol ? declaration_of_[data.symbol->index] : std::nullopt;
        if (named) {
            links.push_back(
                Link{.holder = node, .held = *named, .parameter = {}, .by_value = true});
        }
        const bool by_value = named || data.kind == TypeKind::array ||
                              data.kind == TypeKind::option || data.kind == TypeKind::result;
        for_each_argument(types_, type, [&](std::size_t position, TypeRef argument) {
            CompactOptional<std::uint32_t> parameter;
            if (named) {
                parameter = first_parameter_[*named] + static_cast<std::uint32_t>(position);
            }
            reached_[argument.index] = true;
            links.push_back(Link{.holder = node,
                                 .held = node_of(argument),
                                 .parameter = parameter,
                                 .by_value = by_value});
        });
    }

    // A fact is a type and a parameter that it holds, and each one moves to the holders of the type
    // once.
    void find_held_parameters(std::span<const Link> links) {
        const LinkIndex by_parameter{links, held_parameters_.size(),
                                     [](const Link& link) noexcept { return link.parameter; }};
        std::vector<Fact> facts;
        std::vector<CompactOptional<std::uint32_t>> last_fact(node_count());
        FlatMap<2, bool> known;
        const auto add = [&](std::uint32_t node, std::uint32_t parameter) {
            if (!known.find({node, parameter})) {
                known.insert({node, parameter}, true);
                const auto number = static_cast<std::uint32_t>(facts.size());
                facts.push_back(
                    Fact{.node = node, .parameter = parameter, .previous = last_fact[node]});
                last_fact[node] = number;
            }
        };
        for (std::uint32_t number = 0; number < declaration_count(); ++number) {
            for_each_argument(types_, nominals_.get().declarations[number].self,
                              [&](std::size_t position, TypeRef parameter) {
                                  add(node_of(parameter), first_parameter_[number] +
                                                              static_cast<std::uint32_t>(position));
                              });
        }
        for (std::size_t next = 0; next < facts.size(); ++next) {
            const auto [node, parameter, previous] = facts[next];
            for (const Link& link : by_held_.of(node)) {
                if (link.holder >= declaration_count()) {
                    if (link.by_value && counts(link)) {
                        add(link.holder, parameter);
                    }
                    continue;
                }
                // The type of a member: a parameter of its declaration that it holds is held.
                if (parameter < first_parameter_[link.holder] ||
                    parameter >= first_parameter_[link.holder + 1] || held_parameters_[parameter]) {
                    continue;
                }
                held_parameters_[parameter] = true;
                // Every type of the declaration holds from now on what its argument does.
                for (const Link& instance : by_parameter.of(parameter)) {
                    for (CompactOptional<std::uint32_t> at = last_fact[instance.held]; at;) {
                        const Fact fact = facts[*at];
                        add(instance.holder, fact.parameter);
                        at = fact.previous;
                    }
                }
            }
        }
    }

    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<const Nominals> nominals_;
    std::vector<CompactOptional<std::uint32_t>> declaration_of_;  // by SymbolId
    // The generic parameters of all declarations are numbered in one row. By declaration: the first
    // of its own, and then the number of all.
    std::vector<std::uint32_t> first_parameter_;
    std::vector<bool> held_parameters_;  // by that number
    std::vector<bool> reached_;          // by TypeRef: a declaration holds it, by value or not
    LinkIndex by_held_;
};

// One NX0401 for each cycle of containment, in its first declaration, at the first field or payload
// type that leads on round it.
void report_containment(Context& context, const HeldTypes& held_types, const Nominals& nominals) {
    const std::optional<Graph> graph = held_types.cycles();
    if (!graph) {
        return;
    }
    const Components components = strongly_connected(*graph);
    std::vector<std::size_t> component_of(graph->size());
    for (std::size_t index = 0; index < components.size(); ++index) {
        for (const std::uint32_t node : components[index]) {
            component_of[node] = index;
        }
    }
    for (const std::vector<std::uint32_t>& component : components) {
        if (!is_cycle(*graph, component)) {
            continue;
        }
        // Types hold only smaller types, so a cycle has a declaration, and declarations are the
        // least nodes.
        const std::uint32_t first = std::ranges::min(component);
        const Nominal& nominal = nominals.declarations[first];
        const std::span<const Held> members = members_of(nominals, nominal);
        const auto leading = std::ranges::find_if(members, [&](const Held& held) {
            return component_of[held_types.node_of(held.type)] == component_of[first];
        });
        if (leading == members.end()) {
            continue;  // cannot happen: every arc of a declaration is one of its members
        }
        report(context, nominal.module, kTypeMismatch, leading->at,
               std::format("`{}` contains itself by value",
                           names::symbol(context.resolution, nominal.symbol).name),
               Placement::signature);
    }
}

[[nodiscard]] constexpr bool is_borrowable(TypeKind kind) noexcept {
    using enum TypeKind;
    switch (kind) {
        case view:
        case view_mut:
        case str:
        case array:
        case buffer:
        case string:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] constexpr bool is_view(TypeKind kind) noexcept {
    return kind == TypeKind::view || kind == TypeKind::view_mut || kind == TypeKind::str;
}

// Types a written type whose parts are typed.
void type_whole(Context& context, ModuleId module, TypeId type, Placement placement) {
    const SyntaxTree& syntax = tree(context, module);
    const auto& data = syntax.type(type).data;
    const auto* named = std::get_if<NamedType>(&data);
    // error has its number from here on, before any type that is written.
    TypeRef result = context.result.types.of(TypeKind::error);
    if (named != nullptr) {
        result = named_type(context, module, type, *named, placement);
    } else if (const auto* array = std::get_if<ArrayType>(&data)) {
        result = array_type(context, module, *array, placement);
    }
    context.declared.written[module.index][type.index] = result;
    record_written(context, module, type, result);
    if (named != nullptr && !syntax.list(named->type_args).empty()) {
        note_written(context, module, type, result, placement);
    }
    context.written.types.emplace_back(module, type);
}

// The written types that a written type is made of: its type arguments, or the element of an array.
[[nodiscard]] std::span<const TypeId> parts_of(const SyntaxTree& syntax, TypeId type) noexcept {
    const auto& data = syntax.type(type).data;
    if (const auto* named = std::get_if<NamedType>(&data)) {
        return syntax.list(named->type_args);
    }
    if (const auto* array = std::get_if<ArrayType>(&data)) {
        return {&array->element, 1};
    }
    return {};
}

}  // namespace

TypeRef type_of_written(Context& context, ModuleId module, TypeId type, Placement placement) {
    if (!context.pending.empty() && context.pending.contains({module.index, type.index})) {
        return context.result.types.of(TypeKind::error);  // typed once its length can be
    }
    const std::vector<std::optional<TypeRef>>& typed = context.declared.written[module.index];
    const SyntaxTree& syntax = tree(context, module);
    if (!typed[type.index] && parts_of(syntax, type).empty()) {
        type_whole(context, module, type, placement);
    } else if (!typed[type.index]) {
        // The length of an array may type other types before this call ends: they are done above
        // the steps of this one.
        std::vector<TypeStep>& steps = context.type_steps;
        const std::size_t entry = steps.size();
        steps.push_back(TypeStep{.type = type, .parts_done = false});
        while (steps.size() > entry) {
            const TypeStep step = steps.back();
            steps.pop_back();
            if (typed[step.type.index]) {
                continue;
            }
            const std::span<const TypeId> parts = parts_of(syntax, step.type);
            if (step.parts_done || parts.empty()) {
                type_whole(context, module, step.type, placement);
                continue;
            }
            steps.push_back(TypeStep{.type = step.type, .parts_done = true});
            for (const TypeId part : parts) {
                steps.push_back(TypeStep{.type = part, .parts_done = false});
            }
        }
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
        if (context.resolve_units) {
            context.resolve_units();
        }
        context.pending.clear();
    }
    Nominals nominals;
    declare_all(nominals, true);
    // The cycles of containment are reported in diagnostic order.
    std::ranges::sort(nominals.declarations, {}, [&context](const Nominal& nominal) {
        return std::pair{
            nominal.module.index,
            names::symbol(context.resolution, nominal.symbol).name_span.value_or(Span{}).begin};
    });
    const HeldTypes held{context.result.types, nominals, context.declared.symbols.size()};
    report_containment(context, held, nominals);
    context.result.storage = StorageHolders{.borrowable = held.holders_of(is_borrowable),
                                            .parameters = held.parameters()};
    context.declared.view_holders = held.holders_of(is_view);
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
