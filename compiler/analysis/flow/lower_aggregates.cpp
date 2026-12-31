// The literals that make a value of parts: structs with their omitted defaults, arrays, cases, and
// the views of static data.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <span>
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
        names::use_at(resolution_.get().modules[state_.module.index], name.begin);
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

std::size_t Lowerer::count_omitted(names::SymbolId structure,
                                   std::span<const names::SymbolId> written) {
    return static_cast<std::size_t>(
        std::ranges::count_if(defaulted_fields(structure), [written](names::SymbolId field) {
            return !std::ranges::binary_search(written, field);
        }));
}

// In declaration order. Each is a value of the default's own graph, which is not inlined.
void Lowerer::omitted_defaults(const ExprFrame& frame, names::SymbolId structure,
                               std::span<const names::SymbolId> written, std::vector<Part>& parts) {
    const Span span = span_of(frame.expr);
    for (const names::SymbolId field : defaulted_fields(structure)) {
        if (std::ranges::binary_search(written, field)) {
            continue;
        }
        // Of an instance too: the tables are const and cannot intern the substituted type. The
        // aggregate consumes the value at once, and a user generic holds no view (NX0602), so no
        // ownership rule needs more.
        const TempId result = temporary(given(analysis_.get().declared[field.index]), span);
        state_.builder.emit(DefaultValue{.result = result, .field = field}, span);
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
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        for (std::size_t index = fields.size(); index-- > 0;) {
            state_.work.emplace_back(ExprFrame{
                .expr = fields[static_cast<std::ptrdiff_t>(index)].value, .site = Site::transfer});
        }
        return;
    }
    // None for a literal of a type parameter, which the tables leave open.
    const std::optional<names::SymbolId> structure = literal_struct(literal);
    const auto field_of = [this, &structure](const auto& written) {
        return structure ? queries_.member_of(*structure, spelled(written.name)) : std::nullopt;
    };
    // The fields that are written, sorted. A literal of up to 64 of them needs no heap for the
    // list.
    alignas(names::SymbolId) std::array<std::byte, 64 * sizeof(names::SymbolId)> room{};
    std::pmr::monotonic_buffer_resource memory{room.data(), room.size()};
    std::pmr::vector<names::SymbolId> named{&memory};
    named.reserve(fields.size());
    for (const auto& written : fields) {
        if (const std::optional<names::SymbolId> field = field_of(written)) {
            named.push_back(*field);
        }
    }
    std::ranges::sort(named);
    const std::span<const Value> values = operands(fields.size());
    std::vector<Part> parts;
    parts.reserve(count_temps(values) + (structure ? count_omitted(*structure, named) : 0U));
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const auto& written = fields[static_cast<std::ptrdiff_t>(index)];
        if (const std::optional<TempId> value = temp_of(values[index])) {
            parts.push_back(
                {.value = *value, .field = field_of(written), .name = spelled(written.name)});
        }
    }
    drop(fields.size());
    if (structure) {
        omitted_defaults(frame, *structure, named, parts);
    }
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    state_.builder.emit(Aggregate{.result = result,
                                  .kind = AggregateKind::structure,
                                  .symbol = structure,
                                  .parts = std::move(parts)},
                        span);
    leave(frame, result);
}

// ----- Arrays -----

// A spread copies what it reads, and every other element is transferred into the array.
void Lowerer::expression(const ExprFrame& frame, const ArrayLiteral& literal) {
    const auto elements = tree().list(literal.elements);
    if (frame.step == 0) {
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        for (const ArrayElement element : elements | std::views::reverse) {
            state_.work.emplace_back(ExprFrame{
                .expr = element.value, .site = element.spread ? Site::read : Site::transfer});
        }
        return;
    }
    const std::span<const Value> values = operands(elements.size());
    std::vector<Part> parts;
    parts.reserve(count_temps(values));
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (const std::optional<TempId> value = temp_of(values[index])) {
            parts.push_back({.value = *value, .spread = elements[index].spread, .name = {}});
        }
    }
    drop(elements.size());
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    state_.builder.emit(
        Aggregate{.result = result, .kind = AggregateKind::array, .parts = std::move(parts)}, span);
    leave(frame, result);
}

// An array literal of literals that is viewed where it stands is static data: it has no owner, and
// none of its elements is evaluated. A ViewMut is formed of a place, so it is never one of these.
bool Lowerer::static_view(const ExprFrame& frame) {
    // Only an array literal is static data, so no other expression is asked for its types.
    const ExprId inner = without_parentheses(tree(), frame.expr);
    const auto* literal = std::get_if<ArrayLiteral>(&tree().expr(inner).data);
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
    state_.graph.work.nodes += *nodes - 1;
    const Span span = value_span(frame.expr);
    const TempId result = temporary(*converted, span, TempKind::static_view);
    const auto elements = static_cast<std::uint32_t>(tree().list(literal->elements).size());
    state_.builder.emit(Static{.result = result, .elements = elements, .literal = inner}, span);
    state_.values.emplace_back(result);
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
    Aggregate made{.result = result, .parts = std::move(parts)};
    if (target) {
        made.kind = AggregateKind::enum_case;
        made.symbol = target->symbol;
    } else {
        made.kind = AggregateKind::open_case;
        made.open_name = state_.builder.add_open_name(spelled(name));
    }
    state_.builder.emit(std::move(made), span);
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
    const std::size_t count = tree().list(call.args).size();
    const std::span<const Value> values = operands(count);
    std::vector<Part> parts;
    parts.reserve(count_temps(values));
    // A payload of void has no value, and so no part.
    for (const Value& value : values) {
        if (const std::optional<TempId> temp = temp_of(value)) {
            parts.push_back({.value = *temp, .name = {}});
        }
    }
    drop(count);
    leave(frame, emit_case(tables().targets[frame.expr.index], name, std::move(parts),
                           info(frame.expr).type, span_of(frame.expr)));
}

}  // namespace nex::analysis::flow::detail
