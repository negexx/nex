// The types of written types. Every walk is iterative: a written type is typed from its innermost
// parts out.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/integer.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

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
        if (!context.walker) {
            return std::unexpected{TypeKind::error};
        }
        return context.walker->get().array_length(module, length, placement);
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

}  // namespace nex::analysis::detail
