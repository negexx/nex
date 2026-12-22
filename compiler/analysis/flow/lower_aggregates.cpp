// The literals that make a value of parts: structs with their omitted defaults, arrays, cases, and
// the views of static data.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// The nodes of an expression that literals alone make: literals, negated numbers, parentheses and
// array literals with no spread. None for any other. Iterative.
[[nodiscard]] std::optional<std::uint64_t> literal_nodes(const SyntaxTree& tree, ExprId root) {
    std::vector<ExprId> waiting{root};
    std::uint64_t nodes = 0;
    while (!waiting.empty()) {
        const ExprData& data = tree.expr(waiting.back()).data;
        waiting.pop_back();
        ++nodes;
        if (const auto* paren = std::get_if<Paren>(&data)) {
            waiting.push_back(paren->inner);
        } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
            for (const ArrayElement element : tree.list(array->elements)) {
                if (element.spread) {
                    return std::nullopt;
                }
                waiting.push_back(element.value);
            }
        } else if (const auto* unary = std::get_if<Unary>(&data)) {
            const std::optional<std::uint64_t> below = negated_number(tree, *unary);
            if (!below) {
                return std::nullopt;
            }
            nodes += *below;
        } else if (!std::holds_alternative<Literal>(data)) {
            return std::nullopt;
        }
    }
    return nodes;
}

}  // namespace

std::optional<names::SymbolId> Lowerer::resolved_at(Span name) const {
    const std::optional<names::NameUse> use =
        names::use_at(resolution_.get().modules[module_.index], name.begin);
    const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

// ----- Structs -----

std::optional<names::SymbolId> Lowerer::literal_struct(const StructLiteral& literal) const {
    const std::optional<names::SymbolId> named =
        resolved_at(tree().list(literal.path.segments).back());
    const std::optional<names::SymbolId> type = named ? queries_.unaliased(*named) : std::nullopt;
    if (!type || names::symbol(resolution_.get(), *type).kind != names::SymbolKind::struct_type) {
        return std::nullopt;
    }
    return type;
}

// Found once for each struct, so that a literal does not walk the methods of its struct again.
const std::vector<names::SymbolId>& Lowerer::defaulted_fields(names::SymbolId structure) {
    const auto [at, added] = defaulted_.try_emplace(structure);
    if (!added) {
        return at->second;
    }
    const names::Symbol& named = names::symbol(resolution_.get(), structure);
    const names::ModuleId owner = given(named.module);
    const SyntaxTree& declaring = package_.get().modules[owner.index].tree;
    const StructDecl& declared = declaring.struct_decl(std::get<StructId>(named.site));
    for (const MemberId member : declaring.list(declared.members)) {
        const auto* field = std::get_if<Field>(&declaring.member(member).data);
        if (field != nullptr && field->default_value) {
            at->second.push_back(given(queries_.declared(owner, names::SymbolKind::field, member)));
        }
    }
    return at->second;
}

// In declaration order. Each is a value of the default's own graph, which is not inlined.
void Lowerer::omitted_defaults(const ExprFrame& frame, names::SymbolId structure,
                               const std::set<names::SymbolId>& written, std::vector<Part>& parts) {
    const Span span = span_of(frame.expr);
    const TypeTable& types = analysis_.get().types;
    // Of an instance, the type of a field that names a type parameter is not given.
    const TypeRef own = given(analysis_.get().declared[structure.index]);
    const bool instance = types.arity(own) != 0 && info(frame.expr).type != own;
    for (const names::SymbolId field : defaulted_fields(structure)) {
        if (written.contains(field)) {
            continue;
        }
        const TypeRef declared = given(analysis_.get().declared[field.index]);
        const TempId result =
            temporary(instance && types.mentions_generic(declared) ? handed_off_ : declared, span);
        builder_.emit(DefaultValue{.result = result, .field = field}, span);
        depend(DependencyKind::field_default, field);
        parts.push_back({.value = result,
                         .field = field,
                         .name = names::symbol(resolution_.get(), field).name});
    }
}

// The written fields in written order, then the omitted defaults.
void Lowerer::expression(const ExprFrame& frame, const StructLiteral& literal) {
    const auto fields = tree().list(literal.fields);
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        for (std::size_t index = fields.size(); index-- > 0;) {
            work_.emplace_back(ExprFrame{.expr = fields[static_cast<std::ptrdiff_t>(index)].value,
                                         .site = Site::transfer});
        }
        return;
    }
    const std::vector<std::optional<TempId>> values = pop_temps(fields.size());
    // None for a literal of a type parameter, which the tables leave open.
    const std::optional<names::SymbolId> structure = literal_struct(literal);
    std::vector<Part> parts;
    std::set<names::SymbolId> written;
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const std::string_view name = spelled(fields[static_cast<std::ptrdiff_t>(index)].name);
        const std::optional<names::SymbolId> field =
            structure ? queries_.member_of(*structure, name) : std::nullopt;
        if (field) {
            written.insert(*field);
        }
        if (const std::optional<TempId> value = values[index]) {
            parts.push_back({.value = *value, .field = field, .name = name});
        }
    }
    if (structure) {
        omitted_defaults(frame, *structure, written, parts);
    }
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    builder_.emit(Aggregate{.result = result,
                            .kind = AggregateKind::structure,
                            .symbol = structure,
                            .name = {},
                            .parts = std::move(parts)},
                  span);
    leave(frame, result);
}

// ----- Arrays -----

// A spread copies what it reads, and every other element is transferred into the array.
void Lowerer::expression(const ExprFrame& frame, const ArrayLiteral& literal) {
    const auto elements = tree().list(literal.elements);
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        for (const ArrayElement element : elements | std::views::reverse) {
            work_.emplace_back(ExprFrame{.expr = element.value,
                                         .site = element.spread ? Site::read : Site::transfer});
        }
        return;
    }
    const std::vector<std::optional<TempId>> values = pop_temps(elements.size());
    std::vector<Part> parts;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (const std::optional<TempId> value = values[index]) {
            parts.push_back({.value = *value, .spread = elements[index].spread, .name = {}});
        }
    }
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    builder_.emit(
        Aggregate{
            .result = result, .kind = AggregateKind::array, .name = {}, .parts = std::move(parts)},
        span);
    leave(frame, result);
}

// An array literal of literals that is viewed where it stands is static data: it has no owner, and
// none of its elements is evaluated. A ViewMut is formed of a place, so it is never one of these.
bool Lowerer::static_view(const ExprFrame& frame) {
    // Only an array literal is static data, so no other expression is asked for its types.
    const auto* literal =
        std::get_if<ArrayLiteral>(&tree().expr(without_parentheses(tree(), frame.expr)).data);
    if (literal == nullptr) {
        return false;
    }
    const std::optional<TypeRef> converted = converted_of(frame.expr);
    if (!converted || analysis_.get().types.get(*converted).kind != TypeKind::view) {
        return false;
    }
    const std::optional<std::uint64_t> nodes = literal_nodes(tree(), frame.expr);
    if (!nodes) {
        return false;
    }
    // The expression itself is counted already.
    graph_.work.nodes += *nodes - 1;
    const Span span = value_span(frame.expr);
    const TempId result = temporary(*converted, span, TempKind::static_view);
    const auto elements = static_cast<std::uint32_t>(tree().list(literal->elements).size());
    builder_.emit(Static{.result = result, .elements = elements}, span);
    values_.emplace_back(result);
    return true;
}

// ----- Cases -----

bool Lowerer::names_case(ExprId path) const {
    const auto* named = std::get_if<PathExpr>(&tree().expr(path).data);
    if (named == nullptr) {
        return false;
    }
    const std::optional<names::SymbolId> symbol =
        resolved_at(tree().list(named->path.segments).back());
    return symbol && names::symbol(resolution_.get(), *symbol).kind == names::SymbolKind::enum_case;
}

bool Lowerer::builds_case(ExprId call, ExprId callee) const {
    const std::optional<Target>& target = tables().targets[call.index];
    if (target) {
        return target->kind == TargetKind::enum_case;
    }
    return std::holds_alternative<ContextCase>(tree().expr(callee).data) || names_case(callee);
}

TempId Lowerer::emit_case(const std::optional<Target>& target, Span name, std::vector<Part> parts,
                          TypeRef type, Span span) {
    const TempId result = temporary(type, span);
    Aggregate made{.result = result, .name = {}, .parts = std::move(parts)};
    if (target) {
        made.kind = AggregateKind::enum_case;
        made.symbol = target->symbol;
    } else {
        made.kind = AggregateKind::open_case;
        made.name = spelled(name);
    }
    builder_.emit(std::move(made), span);
    return result;
}

void Lowerer::expression(const ExprFrame& frame, const ContextCase& name) {
    leave(frame, emit_case(tables().targets[frame.expr.index], tree().span(name.name), {},
                           info(frame.expr).type, span_of(frame.expr)));
}

// The payloads are lowered: a case with them is an aggregate, not a call.
void Lowerer::finish_case(const ExprFrame& frame, const Call& call) {
    const ExprData& callee = tree().expr(without_parentheses(tree(), call.callee)).data;
    const auto* dotted = std::get_if<ContextCase>(&callee);
    const Span name = dotted != nullptr
                          ? tree().span(dotted->name)
                          : tree().list(std::get<PathExpr>(callee).path.segments).back();
    std::vector<Part> parts;
    // A payload of void has no value, and so no part.
    for (const std::optional<TempId>& value : pop_temps(tree().list(call.args).size())) {
        if (value) {
            parts.push_back({.value = *value, .name = {}});
        }
    }
    leave(frame, emit_case(tables().targets[frame.expr.index], name, std::move(parts),
                           info(frame.expr).type, span_of(frame.expr)));
}

}  // namespace nex::analysis::flow::detail
