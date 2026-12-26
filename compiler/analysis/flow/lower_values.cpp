// The expressions of a body: where each value is, how its site takes it, and the calls.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

[[nodiscard]] constexpr Site site_of(std::optional<ParamMode> mode) noexcept {
    if (!mode) {
        return Site::open;
    }
    switch (*mode) {
        case ParamMode::read:
            return Site::read;
        case ParamMode::edit:
            return Site::edit;
        case ParamMode::take:
            return Site::transfer;
    }
    std::unreachable();
}

[[nodiscard]] constexpr ArgumentMode argument_mode(std::optional<ParamMode> mode) noexcept {
    if (!mode) {
        return ArgumentMode::open;
    }
    switch (*mode) {
        case ParamMode::read:
            return ArgumentMode::read;
        case ParamMode::edit:
            return ArgumentMode::edit;
        case ParamMode::take:
            return ArgumentMode::take;
    }
    std::unreachable();
}

// The mode of the parameter at that place; none where the callee declares no modes that are known.
[[nodiscard]] std::optional<ParamMode> param_at(const std::optional<CallModes>& modes,
                                                std::size_t index) noexcept {
    return modes ? std::optional{modes->params[index]} : std::nullopt;
}

[[nodiscard]] std::optional<ParamMode> receiver_of(const std::optional<CallModes>& modes) noexcept {
    return modes ? modes->receiver : std::nullopt;
}

// Whether the origin is the parameter at that place.
[[nodiscard]] bool is_origin(const std::optional<Origin>& origin, std::size_t parameter) noexcept {
    return origin && !origin->self && origin->parameter == parameter;
}

[[nodiscard]] Value value_of(std::optional<TempId> temp) noexcept {
    return temp ? Value{*temp} : Value{};
}

}  // namespace

// ----- What the tables and the tree say -----

const SyntaxTree& Lowerer::tree() const noexcept {
    return package_.get().modules[module_.index].tree;
}

const ModuleTypes& Lowerer::tables() const noexcept {
    return analysis_.get().modules[module_.index];
}

const ExprInfo& Lowerer::info(ExprId expr) const { return given(tables().expressions[expr.index]); }

Span Lowerer::span_of(ExprId expr) const noexcept { return tree().span(tree().expr(expr).span); }

Span Lowerer::value_span(ExprId expr) const noexcept {
    return span_of(without_parentheses(tree(), expr));
}

std::string_view Lowerer::spelled(Span span) const {
    return map_.get().text(span.file).value().substr(span.begin, span.end - span.begin);
}

bool Lowerer::is_local_const(names::SymbolId symbol) const {
    const auto* stmt = std::get_if<StmtId>(&names::symbol(resolution_.get(), symbol).site);
    return stmt != nullptr && std::holds_alternative<ConstStmt>(tree().stmt(*stmt).data);
}

bool Lowerer::is_bare_binding(ExprId expr) const {
    expr = without_parentheses(tree(), expr);
    const ExprData& data = tree().expr(expr).data;
    if (std::holds_alternative<SelfExpr>(data)) {
        return true;
    }
    const auto* path = std::get_if<PathExpr>(&data);
    if (path == nullptr || tree().list(path->path.segments).size() != 1) {
        return false;
    }
    const std::span<const SegmentInfo> found = tables().paths.find(expr.index);
    if (found.empty()) {
        return false;
    }
    const std::optional<Target>& target = found.front().target;
    return target && target->kind == TargetKind::binding && !is_local_const(given(target->symbol));
}

// ----- Values -----

Value Lowerer::pop() {
    Value value = std::move(values_.back());
    values_.pop_back();
    return value;
}

std::optional<TempId> Lowerer::pop_temp() {
    const Value value = pop();
    const auto* temp = std::get_if<TempId>(&value);
    return temp != nullptr ? std::optional{*temp} : std::nullopt;
}

std::vector<std::optional<TempId>> Lowerer::pop_temps(std::size_t count) {
    std::vector<std::optional<TempId>> taken(count);
    for (std::optional<TempId>& value : taken | std::views::reverse) {
        value = pop_temp();
    }
    return taken;
}

TempId Lowerer::open_value(ExprId expr, TypeRef type) {
    const Span span = value_span(expr);
    const TempId made = temporary(type, span);
    builder_.emit(OpenValue{.result = made, .name = spelled(span)}, span);
    return made;
}

TempId Lowerer::needed(std::optional<TempId> value, ExprId operand) {
    return value ? *value : open_value(operand, handed_off_);
}

void Lowerer::leave(const ExprFrame& frame, Value value) {
    if (!frame.site) {
        values_.push_back(std::move(value));
        return;
    }
    const ExprInfo& known = info(frame.expr);
    const Span span = span_of(frame.expr);
    const std::optional<TypeRef> converted = converted_of(frame.expr);
    if (converted && !std::holds_alternative<std::monostate>(value)) {
        const Access access = analysis_.get().types.get(*converted).kind == TypeKind::view_mut
                                  ? Access::view_edit
                                  : Access::view_read;
        const auto* temp = std::get_if<TempId>(&value);
        Place viewed = temp != nullptr ? Place{.root = *temp, .projections = {}}
                                       : std::get<Place>(std::move(value));
        values_.emplace_back(read(access, std::move(viewed), *converted, span));
        return;
    }
    values_.push_back(value_of(take(value, known.type, *frame.site, span)));
}

std::optional<TempId> Lowerer::take(const Value& value, TypeRef type, Site site, Span span,
                                    bool pattern) {
    if (const auto* place = std::get_if<Place>(&value)) {
        const Access access = access_at(site, modes_.copyness(type), modes_.holds_view(type));
        return read(access, *place, type, span, pattern);
    }
    const auto* temp = std::get_if<TempId>(&value);
    if (temp == nullptr) {
        return std::nullopt;
    }
    // A copy: a read of the temporary makes another, which may move them all.
    const TypeRef own = graph_.temps[temp->index].type;
    const Copyness copy = modes_.copyness(own);
    // A transfer consumes the temporary itself, and a Copy one is passed as it is.
    if (site == Site::transfer || (site != Site::edit && copy == Copyness::yes)) {
        return *temp;
    }
    return read(access_at(site, copy, modes_.holds_view(own)),
                Place{.root = *temp, .projections = {}}, own, span, pattern);
}

TempId Lowerer::read(Access access, Place place, TypeRef type, Span span, bool pattern) {
    const bool loan = access == Access::borrow_read || access == Access::borrow_edit ||
                      access == Access::view_read || access == Access::view_edit;
    const TempId result = temporary(type, span, loan ? TempKind::loan : TempKind::value);
    builder_.emit(
        Read{.result = result, .access = access, .pattern = pattern, .place = std::move(place)},
        span);
    return result;
}

TempId Lowerer::temporary(TypeRef type, Span span, TempKind kind) {
    const bool owned = kind == TempKind::value && modes_.copyness(type) != Copyness::yes;
    const TempId made = builder_.temp(type, span, kind, owned);
    if (owned) {
        builder_.begin_owned(made, span);
    }
    return made;
}

TempId Lowerer::constant(decltype(Const::value) value, TypeRef type, Span span) {
    const TempId result = temporary(type, span);
    builder_.emit(Const{.result = result, .value = value}, span);
    return result;
}

void Lowerer::depend(DependencyKind kind, names::SymbolId symbol) {
    if (used_.insert(symbol).second) {
        graph_.dependencies.push_back({.kind = kind, .symbol = symbol});
    }
}

// The names that resolution found between the ends of the expression, in source order.
void Lowerer::depend_on_constants(ExprId expr) {
    const Span span = span_of(expr);
    const std::vector<names::NameUse>& uses = resolution_.get().modules[module_.index].uses;
    for (auto use = std::ranges::lower_bound(
             uses, span.begin, {}, [](const names::NameUse& used) { return used.name.begin; });
         use != uses.end() && use->name.begin < span.end; ++use) {
        const auto* found = std::get_if<names::Resolved>(&use->outcome);
        if (found != nullptr &&
            names::symbol(resolution_.get(), found->symbol).kind == names::SymbolKind::constant) {
            depend(DependencyKind::constant, found->symbol);
        }
    }
}

// ----- Places -----

Value Lowerer::path_value(ExprId path, std::size_t end) {
    const std::span<const SegmentInfo> infos = tables().paths.find(path.index);
    if (infos.empty()) {
        return {};
    }
    const auto segments = tree().list(std::get<PathExpr>(tree().expr(path).data).path.segments);
    // What stands before the value, such as a module, has no target.
    std::size_t head = 0;
    while (head < end && !infos[head].target) {
        ++head;
    }
    if (head == end) {
        return {};
    }
    const Span at = span_of(path);
    Value value = head_value(given(infos[head].target), infos[head].type,
                             segments[static_cast<std::ptrdiff_t>(head)], at);
    for (std::size_t index = head + 1; index < end; ++index) {
        const SegmentInfo& segment = infos[index];
        if (segment.target && segment.target->builtin_member == "len") {
            value = length(value, infos[index - 1].type, segment.type, at);
        } else {
            project(value, segment.target, segment.type,
                    segments[static_cast<std::ptrdiff_t>(index)]);
        }
    }
    return value;
}

Value Lowerer::head_value(const Target& target, TypeRef type, Span name, Span at) {
    switch (target.kind) {
        case TargetKind::binding: {
            const names::SymbolId symbol = given(target.symbol);
            if (is_local_const(symbol)) {
                return constant(symbol, type, at);
            }
            const bool self =
                names::symbol(resolution_.get(), symbol).kind == names::SymbolKind::self_value;
            return Place{.root = self ? given(self_) : locals_.at(symbol), .projections = {}};
        }
        case TargetKind::field: {
            Value field = Place{.root = given(self_), .projections = {}};
            project(field, target, type, name);
            return field;
        }
        case TargetKind::constant:
            depend(DependencyKind::constant, given(target.symbol));
            return constant(given(target.symbol), type, at);
        case TargetKind::enum_case:
            return emit_case(target, name, {}, type, at);
        default:
            return {};  // names no value
    }
}

void Lowerer::project(Value& value, const std::optional<Target>& target, TypeRef type,
                      Span name) const {
    const bool known =
        target && target->kind == TargetKind::field && !is_open_type(analysis_.get().types, type);
    if (const auto* temp = std::get_if<TempId>(&value)) {
        value = Place{.root = *temp, .projections = {}};
    }
    std::get<Place>(value).projections.push_back(
        {.kind = known ? ProjectionKind::field : ProjectionKind::open_field,
         .symbol = known ? target->symbol : std::nullopt,
         .name = spelled(name)});
}

Value Lowerer::length(const Value& base, TypeRef base_type, TypeRef type, Span span) {
    const TempId taken = given(take(base, base_type, Site::read, span));
    const TempId result = temporary(type, span);
    builder_.emit(Len{.result = result, .base = taken}, span);
    return result;
}

// ----- Expressions -----

// An accepted tree has no error node.
void Lowerer::expression(const ExprFrame& /*frame*/, const ErrorExpr& /*error*/) {
    throw std::logic_error{"an expression that was not parsed is lowered"};
}

void Lowerer::step(const ExprFrame& frame) {
    if (frame.step == 0) {
        ++graph_.work.nodes;
        // What views static data is lowered as a whole: its literal is not evaluated.
        if (frame.site && static_view(frame)) {
            return;
        }
    }
    std::visit([this, &frame](const auto& node) { this->expression(frame, node); },
               tree().expr(frame.expr).data);
}

void Lowerer::expression(const ExprFrame& frame, const Literal& /*literal*/) {
    const Span span = span_of(frame.expr);
    leave(frame, constant(span, info(frame.expr).type, span));
}

void Lowerer::expression(const ExprFrame& frame, const PathExpr& path) {
    const auto segments = tree().list(path.path.segments);
    Value value = path_value(frame.expr, segments.size());
    // A case that the tables leave open has no target that would give its value.
    if (std::holds_alternative<std::monostate>(value) && names_case(frame.expr)) {
        value = emit_case(std::nullopt, segments.back(), {}, info(frame.expr).type,
                          span_of(frame.expr));
    }
    // Nor has a member of a type parameter, or one that only a generic impl supplies.
    const TypeRef type = info(frame.expr).type;
    if (std::holds_alternative<std::monostate>(value) &&
        analysis_.get().types.get(type).kind != TypeKind::void_type) {
        value = open_value(frame.expr, type);
    }
    leave(frame, std::move(value));
}

void Lowerer::expression(const ExprFrame& frame, const SelfExpr& /*self*/) {
    leave(frame, self_ ? Value{Place{.root = *self_, .projections = {}}} : Value{});
}

// Parentheses lower as what they hold, in the position they stand in: the same site, the same use
// and the same conversion to a view. They make no instruction and no temporary, so the spans of the
// graph are those of the inner expression.
void Lowerer::expression(const ExprFrame& frame, const Paren& paren) {
    if (const std::optional<TypeRef> converted = converted_of(frame.expr)) {
        converted_.insert_or_assign(paren.inner.index, *converted);
    }
    work_.emplace_back(ExprFrame{.expr = paren.inner, .site = frame.site, .use = frame.use});
}

void Lowerer::expression(const ExprFrame& frame, const Unary& unary) {
    const Span span = span_of(frame.expr);
    if (frame.step == 0) {
        // A negated number is one literal, which need not fit its type without the sign.
        if (const std::optional<std::uint64_t> below = negated_number(tree(), unary)) {
            graph_.work.nodes += *below;
            leave(frame, constant(span, info(frame.expr).type, span));
            return;
        }
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(ExprFrame{.expr = unary.operand, .site = Site::read});
        return;
    }
    const TempId operand = needed(pop_temp(), unary.operand);
    const TempId result = temporary(info(frame.expr).type, span);
    builder_.emit(UnaryInstr{.result = result, .op = unary.op, .operand = operand}, span);
    leave(frame, result);
}

void Lowerer::expression(const ExprFrame& frame, const Binary& binary) {
    if (is_short_circuit(binary.op)) {
        fork_value(frame, binary);
        return;
    }
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(ExprFrame{.expr = binary.rhs, .site = Site::read});
        work_.emplace_back(ExprFrame{.expr = binary.lhs, .site = Site::read});
        return;
    }
    const std::optional<TempId> right = pop_temp();
    const TempId lhs = needed(pop_temp(), binary.lhs);
    const TempId rhs = needed(right, binary.rhs);
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    builder_.emit(BinaryInstr{.result = result, .op = binary.op, .lhs = lhs, .rhs = rhs}, span);
    leave(frame, result);
}

void Lowerer::expression(const ExprFrame& frame, const Member& member) {
    const std::optional<Target>& target = tables().targets[frame.expr.index];
    const bool is_length = target && target->builtin_member == "len";
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        // A length is only read, whatever is done with it.
        work_.emplace_back(ExprFrame{.expr = member.base,
                                     .site = std::nullopt,
                                     .use = is_length ? Site::read : use_of(frame)});
        return;
    }
    Value base = pop();
    // A base of no value is as open as an operand of none.
    if (std::holds_alternative<std::monostate>(base)) {
        base = needed(std::nullopt, member.base);
    }
    const TypeRef type = info(frame.expr).type;
    if (is_length) {
        leave(frame, length(base, info(member.base).type, type, span_of(frame.expr)));
        return;
    }
    project(base, target, type, tree().span(member.name));
    leave(frame, std::move(base));
}

// ----- Calls -----

void Lowerer::expression(const ExprFrame& frame, const Call& call) {
    if (frame.step == 0) {
        start_call(frame, call);
        return;
    }
    const std::optional<Target>& target = tables().targets[frame.expr.index];
    if (target && target->kind == TargetKind::conversion) {
        finish_conversion(frame, tree().list(call.args).front());
    } else if (builds_case(frame.expr, without_parentheses(tree(), call.callee))) {
        finish_case(frame, call);
    } else {
        finish_call(frame, call);
    }
}

Lowerer::Receiving Lowerer::receiving(ExprId callee) const {
    const ExprData& data = tree().expr(callee).data;
    if (const auto* member = std::get_if<Member>(&data)) {
        return {.base = member->base};
    }
    const std::span<const SegmentInfo> found = tables().paths.find(callee.index);
    // A value before the name is called on. A module or a type has no target.
    if (std::holds_alternative<PathExpr>(data) && !found.empty() &&
        std::ranges::any_of(found.first(found.size() - 1), [](const SegmentInfo& segment) {
            return segment.target.has_value();
        })) {
        return {.segments = found.size() - 1};
    }
    return {};
}

void Lowerer::start_call(const ExprFrame& frame, const Call& call) {
    const ExprId callee = without_parentheses(tree(), call.callee);
    const std::optional<Target>& target = tables().targets[frame.expr.index];
    const auto arguments = tree().list(call.args);
    const ExprFrame again{.expr = frame.expr, .site = frame.site, .step = 1};
    if (target && target->kind == TargetKind::conversion) {
        work_.emplace_back(again);
        work_.emplace_back(ExprFrame{.expr = arguments.front(), .site = Site::read});
        return;
    }
    if (builds_case(frame.expr, callee)) {
        work_.emplace_back(again);
        for (const ExprId argument : arguments | std::views::reverse) {
            work_.emplace_back(ExprFrame{.expr = argument, .site = Site::transfer});
        }
        return;
    }
    const Receiving from = receiving(callee);
    const std::optional<CallModes> modes =
        target ? modes_.call_modes(*target, callee_of(target, callee, from).owner) : std::nullopt;
    work_.emplace_back(again);
    for (std::size_t index = arguments.size(); index-- > 0;) {
        work_.emplace_back(
            ExprFrame{.expr = arguments[index], .site = site_of(param_at(modes, index))});
    }
    const Site site = site_of(receiver_of(modes));
    if (from.base) {
        work_.emplace_back(ExprFrame{.expr = *from.base, .site = site});
    } else if (from.segments != 0) {
        // The segments of a path are no expression, so its receiver is read here, first.
        const TypeRef type = tables().paths.find(callee.index)[from.segments - 1].type;
        values_.push_back(
            value_of(take(path_value(callee, from.segments), type, site, span_of(callee))));
    }
}

void Lowerer::finish_conversion(const ExprFrame& frame, ExprId argument) {
    const TempId operand = needed(pop_temp(), argument);
    const Span span = span_of(frame.expr);
    const TempId result = temporary(info(frame.expr).type, span);
    builder_.emit(Convert{.result = result, .operand = operand}, span);
    leave(frame, result);
}

void Lowerer::finish_call(const ExprFrame& frame, const Call& call) {
    const ExprId callee = without_parentheses(tree(), call.callee);
    const std::optional<Target>& target = tables().targets[frame.expr.index];
    const Receiving from = receiving(callee);

    // A void argument gives no value, and so no operand.
    const std::vector<std::optional<TempId>> taken = pop_temps(tree().list(call.args).size());
    const Callee named = callee_of(target, callee, from);
    CallInstr instruction{.arguments = {}};
    const std::optional<CallModes> modes =
        target ? modes_.call_modes(*target, named.owner) : std::nullopt;
    const Span span = span_of(frame.expr);
    const TypeRef type = info(frame.expr).type;
    // Only a built-in method has one with no view in the result, as get of a Buffer does.
    const std::optional<Origin> origin =
        modes && modes_.holds_view(type) ? modes->origin : std::nullopt;
    if (from.base || from.segments != 0) {
        if (origin && origin->self) {
            instruction.origin = 0;
        }
        const std::optional<TempId> receiver = pop_temp();
        // One of void gives no operand either, and the method has no use for it.
        if (receiver || !from.base ||
            analysis_.get().types.get(info(*from.base).type).kind != TypeKind::void_type) {
            instruction.arguments.push_back({.value = needed(receiver, from.base.value_or(callee)),
                                             .mode = argument_mode(receiver_of(modes))});
            instruction.receiver = true;
        }
    }
    for (std::size_t index = 0; index < taken.size(); ++index) {
        if (const std::optional<TempId> argument = taken[index]) {
            if (is_origin(origin, index)) {
                instruction.origin = static_cast<std::uint32_t>(instruction.arguments.size());
            }
            instruction.arguments.push_back(
                {.value = *argument, .mode = argument_mode(param_at(modes, index))});
        }
    }

    if (analysis_.get().types.get(type).kind != TypeKind::void_type) {
        instruction.result = temporary(type, span);
    }
    const std::optional<TempId> result = instruction.result;
    const std::optional<names::SymbolId> called = named.symbol;
    instruction.callee = builder_.add_callee(named);
    builder_.emit(std::move(instruction), span);
    if (called && names::symbol(resolution_.get(), *called).module) {
        depend(DependencyKind::function, *called);
    }
    leave(frame, value_of(result));
}

Callee Lowerer::callee_of(const std::optional<Target>& target, ExprId callee,
                          const Receiving& from) const {
    const ExprData& data = tree().expr(callee).data;
    const auto* member = std::get_if<Member>(&data);
    const Span name = member != nullptr
                          ? tree().span(member->name)
                          : tree().list(std::get<PathExpr>(data).path.segments).back();
    if (!target) {
        return {.kind = CalleeKind::open, .owner = {}, .name = spelled(name)};
    }
    if (target->kind == TargetKind::function) {
        return {.kind = CalleeKind::function, .symbol = target->symbol, .owner = {}, .name = {}};
    }
    if (target->kind == TargetKind::method) {
        return {.kind = CalleeKind::method, .symbol = target->symbol, .owner = {}, .name = {}};
    }
    if (target->kind == TargetKind::builtin_function) {
        return {.kind = CalleeKind::builtin_function,
                .owner = {},
                .name = names::symbol(resolution_.get(), given(target->symbol)).name};
    }
    std::string_view owner;
    if (from.base || from.segments != 0) {
        const TypeRef type = from.base ? info(*from.base).type
                                       : tables().paths.find(callee.index)[from.segments - 1].type;
        owner = builtin_type_name(analysis_.get().types.get(type).kind);
    } else {
        // A static member or one of expect: the owner of what the name resolved to.
        const names::NameUse use =
            given(names::use_at(resolution_.get().modules[module_.index], name.begin));
        const names::Symbol& named =
            names::symbol(resolution_.get(), std::get<names::Resolved>(use.outcome).symbol);
        owner = names::symbol(resolution_.get(), given(named.parent)).name;
    }
    return {.kind = CalleeKind::builtin_member, .owner = owner, .name = target->builtin_member};
}

}  // namespace nex::analysis::flow::detail
