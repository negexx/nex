// The instructions of a body: reads of places, operators, checks, views, calls and
// constants. What scope.cpp leaves out does not come here.
#include "analysis/analysis.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/flow/graph.hpp"
#include "frontend/syntax.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

[[nodiscard]] constexpr std::optional<ir::BinaryOp> arithmetic(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::add:
            return ir::BinaryOp::add;
        case BinaryOp::subtract:
            return ir::BinaryOp::sub;
        case BinaryOp::multiply:
            return ir::BinaryOp::mul;
        case BinaryOp::divide:
            return ir::BinaryOp::div;
        case BinaryOp::remainder:
            return ir::BinaryOp::rem;
        default:
            return std::nullopt;
    }
}

[[nodiscard]] constexpr std::optional<ir::CompareOp> comparison(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::equal:
            return ir::CompareOp::eq;
        case BinaryOp::not_equal:
            return ir::CompareOp::ne;
        case BinaryOp::less:
            return ir::CompareOp::lt;
        case BinaryOp::less_equal:
            return ir::CompareOp::le;
        case BinaryOp::greater:
            return ir::CompareOp::gt;
        case BinaryOp::greater_equal:
            return ir::CompareOp::ge;
        default:
            return std::nullopt;
    }
}

[[nodiscard]] constexpr ir::Integer to_ir(analysis::ConstantInteger value) noexcept {
    return {.magnitude = value.magnitude, .negative = value.negative};
}

[[nodiscard]] ir::Place at_slot(ir::SlotId slot) { return {.root = slot, .steps = {}}; }

[[nodiscard]] ir::Place at_global(ir::GlobalId global) { return {.root = global, .steps = {}}; }

[[nodiscard]] constexpr bool same_span(Span a, Span b) noexcept {
    return a.file == b.file && a.begin == b.begin && a.end == b.end;
}

[[nodiscard]] ExprId without_parentheses(const SyntaxTree& tree, ExprId expr) noexcept {
    while (const auto* paren = std::get_if<Paren>(&tree.expr(expr).data)) {
        expr = paren->inner;
    }
    return expr;
}

[[nodiscard]] std::vector<analysis::ConstantId> parts_in(const analysis::ConstantValue& value) {
    if (const auto* array = std::get_if<analysis::ConstantArray>(&value)) {
        return array->parts | std::views::transform(&analysis::ConstantPart::value) |
               std::ranges::to<std::vector>();
    }
    if (const auto* made = std::get_if<analysis::ConstantStruct>(&value)) {
        return made->given | std::views::transform(&analysis::ConstantField::value) |
               std::ranges::to<std::vector>();
    }
    const auto* chosen = std::get_if<analysis::ConstantCase>(&value);
    return chosen != nullptr ? chosen->payload : std::vector<analysis::ConstantId>{};
}

}  // namespace

std::optional<Scalar> scalar_of(const analysis::ConstantValue& value) {
    if (const auto* number = std::get_if<analysis::ConstantInteger>(&value)) {
        return to_ir(*number);
    }
    if (const auto* flag = std::get_if<bool>(&value)) {
        return *flag;
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    return std::nullopt;
}

std::optional<Scalar> small_scalar_of(const analysis::ConstantValue& value) {
    return std::holds_alternative<std::string>(value) ? std::nullopt : scalar_of(value);
}

void Lowerer::lower(const flow::InstructionData& instruction, Point point) {
    if (const auto* made = std::get_if<flow::Read>(&instruction)) {
        read(*made);
    } else if (const auto* value = std::get_if<flow::Const>(&instruction)) {
        constant(*value);
    } else if (const auto* view = std::get_if<flow::Static>(&instruction)) {
        static_view(*view);
    } else if (const auto* one = std::get_if<flow::UnaryInstr>(&instruction)) {
        unary(*one);
    } else if (const auto* two = std::get_if<flow::BinaryInstr>(&instruction)) {
        binary(*two, point);
    } else if (const auto* converted = std::get_if<flow::Convert>(&instruction)) {
        convert(*converted);
    } else if (const auto* len = std::get_if<flow::Len>(&instruction)) {
        length(*len);
    } else if (const auto* index = std::get_if<flow::CheckIndex>(&instruction)) {
        emit(ir::CheckIndex{.index = operand(index->index), .length = operand(index->length)});
    } else if (const auto* range = std::get_if<flow::CheckRange>(&instruction)) {
        emit(ir::CheckRange{.lower = operand(range->lower),
                            .upper = operand(range->upper),
                            .length = operand(range->length)});
    } else if (const auto* cut = std::get_if<flow::Subview>(&instruction)) {
        subview(*cut);
    } else if (const auto* called = std::get_if<flow::CallInstr>(&instruction)) {
        call(*called, point);
    } else if (const auto* parts = std::get_if<flow::Aggregate>(&instruction)) {
        aggregate(*parts, point);
    } else if (const auto* omitted = std::get_if<flow::DefaultValue>(&instruction)) {
        default_value(*omitted);
    } else if (const auto* failed = std::get_if<flow::FailTest>(&instruction)) {
        emit(ir::FailTest{.error = is_void(failed->error) ? std::nullopt
                                                          : std::optional{operand(failed->error)}});
    } else if (const auto* first = std::get_if<flow::Init>(&instruction)) {
        init(*first);
    } else if (const auto* later = std::get_if<flow::Store>(&instruction)) {
        store(*later, point);
    } else if (const auto* taken = std::get_if<flow::Unpack>(&instruction)) {
        unpack(*taken);
    } else if (std::holds_alternative<flow::EndScope>(instruction)) {
        emit_drops(point);
    } else if (!std::holds_alternative<flow::Begin>(instruction)) {
        fault(std::format("{} has an instruction with no IR", body_.name));
    }
}

// ----- Places and operands -----

const ir::Type& Lowerer::type_in(ir::SlotId slot) const {
    return module_.types.get(body_.slots[slot.index].type);
}

ir::SlotId Lowerer::slot_of(flow::TempId temp) {
    const std::optional<ir::SlotId> slot = temps_[temp.index];
    if (!slot) {
        fault(std::format("{} uses a value of void", body_.name));
    }
    return slot.value_or(ir::SlotId{});
}

ir::SlotId Lowerer::operand(flow::TempId temp) {
    const ir::SlotId slot = slot_of(temp);
    if (const std::optional<ir::GlobalId> global = aliases_[temp.index]) {
        emit(ir::Copy{.dst = at_slot(slot), .source = at_global(*global)});
    }
    return slot;
}

ir::Place Lowerer::behind(ir::SlotId slot) const {
    ir::Place place = at_slot(slot);
    if (type_in(slot).kind == ir::TypeKind::reference) {
        place.steps.push_back({.kind = ir::StepKind::deref});
    }
    return place;
}

ir::Place Lowerer::whole(flow::TempId temp) {
    const std::optional<ir::GlobalId> global = aliases_[temp.index];
    return global ? at_global(*global) : behind(slot_of(temp));
}

ir::Place Lowerer::place(const flow::Place& place) {
    ir::Place found;
    std::size_t taken = 0;  // the steps that lead to the part of a constant that is made
    if (const auto* local = std::get_if<flow::LocalId>(&place.root)) {
        const std::optional<ir::SlotId> slot = locals_[local->index];
        if (!slot) {
            fault(std::format("{} uses a local of void", body_.name));
            return found;
        }
        found = behind(*slot);
    } else {
        const flow::TempId root = std::get<flow::TempId>(place.root);
        if (const auto part = made_parts_.find(root); part != made_parts_.end()) {
            found = part->second;
            taken = parts_read_.at(root).path.size() - 1;
        } else {
            found = whole(root);
        }
    }
    for (const flow::Projection& step : place.projections | std::views::drop(taken)) {
        if (step.kind == flow::ProjectionKind::element && step.index) {
            found.steps.push_back(
                {.kind = ir::StepKind::element, .subscript = operand(step.index.value())});
        } else if (step.kind == flow::ProjectionKind::field && step.symbol) {
            found.steps.push_back(
                {.kind = ir::StepKind::field, .index = field_index(step.symbol.value())});
        } else if (step.kind == flow::ProjectionKind::payload) {
            found.steps.push_back(payload_step(step));
        } else {
            fault(std::format("{} reaches a part with no IR", body_.name));
            return found;
        }
    }
    return found;
}

void Lowerer::put(ir::Place dst, flow::TempId value) {
    ir::Place source = whole(value);
    if (graph_->temps[value.index].owned && !aliases_[value.index]) {
        emit(ir::Move{.dst = std::move(dst), .source = std::move(source)});
    } else {
        emit(ir::Copy{.dst = std::move(dst), .source = std::move(source)});
    }
}

void Lowerer::read(const flow::Read& read) {
    if (is_void(read.result)) {
        return;
    }
    const ir::SlotId dst = slot_of(read.result);
    ir::Place source = place(read.place);
    switch (read.access) {
        case flow::Access::copy:
            emit(ir::Copy{.dst = at_slot(dst), .source = std::move(source)});
            return;
        case flow::Access::move:
            // Nothing moves out of a global.
            if (std::holds_alternative<ir::GlobalId>(source.root)) {
                emit(ir::Copy{.dst = at_slot(dst), .source = std::move(source)});
            } else {
                emit(ir::Move{.dst = at_slot(dst), .source = std::move(source)});
            }
            return;
        case flow::Access::borrow_read:
        case flow::Access::borrow_edit:
            // A view is lent as itself.
            if (type_in(dst).kind == ir::TypeKind::reference) {
                emit(ir::Ref{.dst = dst, .source = std::move(source)});
            } else {
                emit(ir::Copy{.dst = at_slot(dst), .source = std::move(source)});
            }
            return;
        case flow::Access::view_read:
        case flow::Access::view_edit:
            emit(ir::View{.dst = dst, .source = std::move(source)});
            return;
        case flow::Access::transfer_open:
        case flow::Access::access_open:
            fault(std::format("{} has an open read", body_.name));
            return;
    }
    std::unreachable();
}

// One move for each binding, then one drop for each part that is cleaned, the last first (ADR
// 0056, row 26). A part of void has no value, and so no place in the IR.
void Lowerer::unpack(const flow::Unpack& unpack) {
    const auto part_of = [&](const flow::Unpacked& part) {
        return place({.root = unpack.source, .projections = part.path});
    };
    for (const flow::Unpacked& part : unpack.parts) {
        const std::optional<ir::SlotId> slot =
            part.binding ? locals_[part.binding->index] : std::nullopt;
        if (slot) {
            emit(ir::Move{.dst = at_slot(*slot), .source = part_of(part)});
        }
    }
    // The IR has no payload for a part of void, so the place of one is that of another.
    const auto is_void_part = [this](const flow::Unpacked& part) {
        if (part.path.empty() || !part.path.back().symbol) {
            return false;  // a built-in case has no payload after the one of void
        }
        const auto found = analysis_.get().payloads.find(*part.path.back().symbol);
        return found != analysis_.get().payloads.end() &&
               kind_of(found->second[part.path.back().position]) == analysis::TypeKind::void_type;
    };
    for (const flow::Unpacked& part : unpack.parts | std::views::reverse) {
        if (part.binding || !locals_[unpack.source.index] || is_void_part(part)) {
            continue;
        }
        ir::Place cleaned = part_of(part);
        const auto type = ir::type_of(module_, body_, cleaned);
        if (type && ir::needs_cleanup(module_, *type)) {
            emit(ir::Drop{std::move(cleaned)});
        }
    }
}

// ----- Operators -----

void Lowerer::unary(const flow::UnaryInstr& unary) {
    emit(ir::Unary{.op = unary.op == UnaryOp::negate ? ir::UnaryOp::neg : ir::UnaryOp::logical_not,
                   .dst = slot_of(unary.result),
                   .operand = operand(unary.operand)});
}

// A bound from the end is the length, taken at the subscript itself, less what is written. A length
// that the program subtracts from has a span of its own, inside the subtraction.
void Lowerer::binary(const flow::BinaryInstr& binary, Point point) {
    const ir::SlotId dst = slot_of(binary.result);
    const ir::SlotId lhs = operand(binary.lhs);
    const ir::SlotId rhs = operand(binary.rhs);
    if (const std::optional<ir::CompareOp> op = comparison(binary.op)) {
        emit(ir::Compare{.op = *op, .dst = dst, .lhs = lhs, .rhs = rhs});
        return;
    }
    const std::optional<ir::BinaryOp> op = arithmetic(binary.op);
    if (!op) {
        fault(std::format("{} has an operator with no IR", body_.name));
        return;
    }
    const std::optional<Span> measured = lengths_[binary.lhs.index];
    if (*op == ir::BinaryOp::sub && measured && same_span(*measured, span_)) {
        emit(ir::CheckBound{.kind = bound_trap(point, binary.lhs), .offset = rhs, .length = lhs});
    }
    emit(ir::Binary{.op = *op, .dst = dst, .lhs = lhs, .rhs = rhs});
}

// The check is at most three instructions on: another bound may stand between.
ir::TrapKind Lowerer::bound_trap(Point point, flow::TempId length) const {
    for (const flow::Instruction& next :
         graph_->blocks[point.block].instructions | std::views::drop(point.at + 1)) {
        if (const auto* index = std::get_if<flow::CheckIndex>(&next.data);
            index != nullptr && index->length == length) {
            return ir::TrapKind::index;
        }
        if (std::holds_alternative<flow::CheckRange>(next.data)) {
            break;
        }
    }
    return ir::TrapKind::range;
}

void Lowerer::convert(const flow::Convert& convert) {
    const ir::SlotId dst = slot_of(convert.result);
    const ir::SlotId source = operand(convert.operand);
    // T(x) with x: T, which bool has too.
    if (body_.slots[dst.index].type == body_.slots[source.index].type) {
        emit(ir::Copy{.dst = at_slot(dst), .source = at_slot(source)});
    } else {
        emit(ir::Convert{.dst = dst, .operand = source});
    }
}

void Lowerer::length(const flow::Len& len) {
    lengths_[len.result.index] = span_;
    emit(ir::Len{.dst = slot_of(len.result), .source = whole(len.base)});
}

// The one place that cuts a str, also a constant or a literal. The check_range of the graph comes
// before it.
void Lowerer::subview(const flow::Subview& cut) {
    const ir::SlotId dst = slot_of(cut.result);
    const ir::TypeId type = body_.slots[dst.index].type;
    ir::SlotId base = slot_of(cut.base);
    if (body_.slots[base.index].type == type) {
        base = operand(cut.base);
    } else {
        base = new_slot(type);
        emit(ir::View{.dst = base, .source = whole(cut.base)});
    }
    const ir::SlotId lower = operand(cut.lower);
    const ir::SlotId upper = operand(cut.upper);
    if (module_.types.get(type).kind == ir::TypeKind::str) {
        emit(ir::CheckBoundary{.text = base, .offset = lower});
        emit(ir::CheckBoundary{.text = base, .offset = upper});
    }
    emit(ir::Subview{.dst = dst, .base = base, .lower = lower, .upper = upper});
}

// ----- Calls -----

void Lowerer::call(const flow::CallInstr& call, Point point) {
    const flow::Callee& callee = graph_->callees[call.callee.index];
    if (!callee.symbol) {
        builtin(call, point);
        return;
    }
    const std::optional<ir::FunctionId> function = callees_.at(*callee.symbol).function;
    if (!function) {
        fault(std::format("{} calls what is not declared", body_.name));
        return;
    }
    const std::vector<ir::SlotId> parameters = module_.functions[function->index].parameters;
    ir::Call made{.callee = *function, .arguments = {}};
    for (const flow::Argument& argument : call.arguments) {
        if (is_void(argument.value)) {
            continue;
        }
        const std::size_t at = made.arguments.size();
        if (at == parameters.size()) {
            fault(std::format("{} gives a call too many arguments", body_.name));
            return;
        }
        made.arguments.push_back(argument_for(
            module_.functions[function->index].slots[parameters[at].index].type, argument.value));
    }
    if (call.result && !is_void(*call.result)) {
        made.dst = destination(*call.result, point);
    }
    emit(std::move(made));
}

// A Copy value is passed as itself, also to a parameter that is a reference to it.
ir::SlotId Lowerer::argument_for(ir::TypeId parameter, flow::TempId value) {
    const bool lent = module_.types.get(parameter).kind == ir::TypeKind::reference;
    if (!lent || type_in(slot_of(value)).kind == ir::TypeKind::reference) {
        return operand(value);
    }
    const ir::SlotId reference = new_slot(parameter);
    emit(ir::Ref{.dst = reference, .source = whole(value)});
    return reference;
}

// ----- Constants -----

void Lowerer::constant(const flow::Const& made) {
    if (is_void(made.result)) {
        return;
    }
    if (const auto* span = std::get_if<Span>(&made.value)) {
        literal(made, *span);
    } else if (const auto* symbol = std::get_if<names::SymbolId>(&made.value)) {
        named_constant(made.result, *symbol);
    } else if (const auto* flag = std::get_if<bool>(&made.value)) {
        emit(ir::Const{.dst = slot_of(made.result), .value = *flag});
    } else {
        emit(ir::Const{.dst = slot_of(made.result),
                       .value = ir::Integer{.magnitude = std::get<std::uint64_t>(made.value)}});
    }
}

void Lowerer::literal(const flow::Const& made, Span span) {
    const ir::SlotId dst = slot_of(made.result);
    const ir::TypeKind kind = type_in(dst).kind;
    const std::string_view written = spelled(span);
    if (kind == ir::TypeKind::boolean) {
        emit(ir::Const{.dst = dst, .value = written == "true"});
    } else if (kind == ir::TypeKind::str) {
        emit(ir::Const{.dst = dst, .value = analysis::text_literal(written)});
    } else if (const auto number = analysis::integer_literal(written)) {
        emit(ir::Const{.dst = dst, .value = to_ir(*number)});
    } else {
        fault(std::format("the literal {} has no value", written));
    }
}

// A number or bool is made where it is used. So is what is read of a constant that needs the
// default of a field, which only runs. Any other is a global, so that a view of it is one of static
// data, a long text is there once, and the temporary stands for that.
void Lowerer::named_constant(flow::TempId result, names::SymbolId symbol) {
    const analysis::ConstantTable& table = analysis_.get().constants;
    const auto found = table.constants.find(symbol);
    if (found == table.constants.end()) {
        fault(std::format("the constant {} has no value",
                          names::symbol(resolution_.get(), symbol).name));
        return;
    }
    const ir::SlotId dst = slot_of(result);
    const analysis::ConstantValue& value = table.values[found->second.index];
    const ir::TypeId type = body_.slots[dst.index].type;
    if (std::optional<Scalar> scalar = small_scalar_of(value)) {
        emit(ir::Const{.dst = dst, .value = *std::move(scalar)});
    } else if (const auto part = parts_read_.find(result); part != parts_read_.end()) {
        make_part(result, part->second);
    } else {
        aliases_[result.index] = global_of({symbol}, {.value = found->second, .type = type});
    }
}

void Lowerer::static_view(const flow::Static& made) {
    const ir::SlotId dst = slot_of(made.result);
    const ir::TypeId type = module_.types.intern(
        {.kind = ir::TypeKind::array, .element = type_in(dst).element, .length = made.elements});
    const ir::GlobalId global =
        add_global(std::format("{}.static", body_.name), type, literal_constant(made.literal));
    emit(ir::View{.dst = dst, .source = at_global(global)});
}

ir::GlobalId Lowerer::global_of(const std::vector<names::SymbolId>& path, TypedConstant constant) {
    const std::pair key{path, constant.type};
    if (const auto found = globals_.find(key); found != globals_.end()) {
        return found->second;
    }
    std::string name = constant_name(path.front());
    for (const names::SymbolId field : path | std::views::drop(1)) {
        name += std::format(".{}", names::symbol(resolution_.get(), field).name);
    }
    const ir::GlobalId made =
        add_global(std::move(name), constant.type, constant_of(constant.value));
    globals_.emplace(key, made);
    return made;
}

// A constant of a block is named after the function that has it.
std::string Lowerer::constant_name(names::SymbolId constant) const {
    const names::Symbol& named = names::symbol(resolution_.get(), constant);
    const bool local = std::holds_alternative<StmtId>(named.site);
    return local || !named.module ? std::format("{}.{}", body_.name, named.name)
                                  : qualified(*named.module, constant);
}

ir::GlobalId Lowerer::global_of_part(TypedConstant part, names::SymbolId constant) {
    if (const auto found = part_globals_.find(part); found != part_globals_.end()) {
        return found->second;
    }
    const ir::GlobalId made = add_global(std::format("{}.part", constant_name(constant)), part.type,
                                         constant_of(part.value));
    part_globals_.emplace(part, made);
    return made;
}

// Names that repeat are numbered from the second on: "main.k", "main.k#2".
ir::GlobalId Lowerer::add_global(std::string name, ir::TypeId type, ir::ConstantId value) {
    const std::size_t count = ++global_names_[name];
    if (count > 1) {
        name += std::format("#{}", count);
    }
    module_.globals.push_back({.name = std::move(name), .type = type, .value = value});
    return {.index = static_cast<std::uint32_t>(module_.globals.size() - 1)};
}

ir::ConstantId Lowerer::add_constant(ir::Constant constant) {
    module_.constants.push_back(std::move(constant));
    return {.index = static_cast<std::uint32_t>(module_.constants.size() - 1)};
}

// What it is made of is found first and then made in the order of the table, where a part comes
// before what has it.
ir::ConstantId Lowerer::constant_of(analysis::ConstantId id) {
    const std::vector<analysis::ConstantValue>& values = analysis_.get().constants.values;
    std::set<analysis::ConstantId> missing;
    std::vector<analysis::ConstantId> waiting{id};
    while (!waiting.empty()) {
        const analysis::ConstantId next = waiting.back();
        waiting.pop_back();
        if (!constants_.contains(next) && missing.insert(next).second) {
            waiting.append_range(parts_in(values[next.index]));
        }
    }
    for (const analysis::ConstantId next : missing) {
        constants_.emplace(next, make_constant(values[next.index]));
    }
    return constants_.at(id);
}

ir::ConstantId Lowerer::make_constant(const analysis::ConstantValue& value) {
    if (std::optional<Scalar> scalar = scalar_of(value)) {
        return add_scalar(*std::move(scalar));
    }
    if (const auto* array = std::get_if<analysis::ConstantArray>(&value)) {
        ir::ArrayConstant made;
        for (const auto& [part, spread] : array->parts) {
            made.parts.push_back({.value = constants_.at(part), .spread = spread});
        }
        return add_constant({std::move(made)});
    }
    if (const auto* fields = std::get_if<analysis::ConstantStruct>(&value)) {
        // Every field is given, as takes_default is false.
        ir::StructConstant made{.fields = std::vector<ir::ConstantId>(fields->given.size())};
        for (const auto& [field, part] : fields->given) {
            made.fields[field_index(field)] = constants_.at(part);
        }
        return add_constant({std::move(made)});
    }
    if (const auto* chosen = std::get_if<analysis::ConstantCase>(&value)) {
        ir::CaseConstant made{.case_index = case_index(chosen->symbol, {}), .payloads = {}};
        for (const analysis::ConstantId part : chosen->payload) {
            made.payloads.push_back(constants_.at(part));
        }
        return add_constant({std::move(made)});
    }
    fault(std::format("{} uses a constant with no IR", body_.name));
    return add_constant({});
}

ir::ConstantId Lowerer::add_scalar(Scalar scalar) {
    return std::visit([this](auto value) { return add_constant({.value = std::move(value)}); },
                      std::move(scalar));
}

std::optional<Scalar> Lowerer::scalar_literal(ExprId literal) const {
    const SyntaxTree& syntax = tree(graph_->module);
    const ExprNode& node = syntax.expr(literal);
    const std::string_view written = spelled(syntax.span(node.span));
    if (const auto* scalar = std::get_if<Literal>(&node.data)) {
        if (scalar->kind == LiteralKind::string) {
            return analysis::text_literal(written);
        }
        if (scalar->kind == LiteralKind::boolean_true ||
            scalar->kind == LiteralKind::boolean_false) {
            return scalar->kind == LiteralKind::boolean_true;
        }
    }
    // A negated number is one literal.
    if (const auto number = analysis::integer_literal(written)) {
        return to_ir(*number);
    }
    return std::nullopt;
}

ir::ConstantId Lowerer::literal_constant(ExprId literal) {
    struct Open {
        std::vector<ExprId> elements;
        ir::ArrayConstant made;
    };

    const SyntaxTree& syntax = tree(graph_->module);
    std::vector<Open> open;
    const auto enter = [&](ExprId array) {
        Open next;
        for (const ArrayElement element :
             syntax.list(std::get<ArrayLiteral>(syntax.expr(array).data).elements)) {
            next.elements.push_back(without_parentheses(syntax, element.value));
        }
        open.push_back(std::move(next));
    };
    enter(literal);
    for (;;) {
        Open& top = open.back();
        std::optional<ir::ConstantId> done;
        if (top.made.parts.size() == top.elements.size()) {
            done = add_constant({std::move(top.made)});
            open.pop_back();
            if (open.empty()) {
                return *done;
            }
        } else if (const ExprId next = top.elements[top.made.parts.size()];
                   std::holds_alternative<ArrayLiteral>(syntax.expr(next).data)) {
            enter(next);
            continue;
        } else if (std::optional<Scalar> scalar = scalar_literal(next)) {
            done = add_scalar(*std::move(scalar));
        } else {
            fault(std::format("{} views a literal with no value", body_.name));
            done = add_constant({});
        }
        open.back().made.parts.push_back({.value = *done});
    }
}

}  // namespace nex::lower::detail
