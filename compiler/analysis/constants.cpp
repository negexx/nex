// The values of required constants: one frame for each expression that is being evaluated, on a
// stack of their own. A frame puts its children first and takes their values when they are done.
#include "analysis/constants.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/integer.hpp"
#include "analysis/literals.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;
using names::SymbolKind;

// As f32 keeps it: the nearest value of it, ties to even. From half of the step past its greatest
// value on, that is an infinity, and the conversion of the language does not say so.
[[nodiscard]] double to_single(double value) noexcept {
    constexpr auto kGreatest = static_cast<double>(std::numeric_limits<float>::max());
    constexpr double kInfinite = 0x1.ffffffp127;
    const double magnitude = std::abs(value);
    if (magnitude >= kInfinite) {
        return std::copysign(std::numeric_limits<double>::infinity(), value);
    }
    if (magnitude > kGreatest) {
        return std::copysign(kGreatest, value);
    }
    return static_cast<double>(static_cast<float>(value));
}

[[nodiscard]] constexpr TokenKind operator_token(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::multiply:
            return TokenKind::star;
        case BinaryOp::divide:
            return TokenKind::slash;
        case BinaryOp::remainder:
            return TokenKind::percent;
        case BinaryOp::add:
            return TokenKind::plus;
        default:
            return TokenKind::minus;  // the other operators cannot overflow
    }
}

[[nodiscard]] std::optional<bool> compared(BinaryOp op, const auto& left, const auto& right) {
    switch (op) {
        case BinaryOp::equal:
            return left == right;
        case BinaryOp::not_equal:
            return left != right;
        case BinaryOp::less:
            return left < right;
        case BinaryOp::less_equal:
            return left <= right;
        case BinaryOp::greater:
            return left > right;
        case BinaryOp::greater_equal:
            return left >= right;
        default:
            return std::nullopt;
    }
}

[[nodiscard]] std::optional<double> float_operation(BinaryOp op, double left,
                                                    double right) noexcept {
    switch (op) {
        case BinaryOp::multiply:
            return left * right;
        case BinaryOp::divide:
            return left / right;
        case BinaryOp::remainder:
            return std::fmod(left, right);
        case BinaryOp::add:
            return left + right;
        case BinaryOp::subtract:
            return left - right;
        default:
            return std::nullopt;
    }
}

// A field, or the length of an array: what a constant value has as a member.
[[nodiscard]] bool is_constant_member(const Target& target) noexcept {
    return target.kind == TargetKind::field ||
           (target.kind == TargetKind::builtin_member && target.builtin_member == "len");
}

[[nodiscard]] std::optional<ExactInteger> exact_operation(BinaryOp op, const ExactInteger& left,
                                                          const ExactInteger& right) {
    switch (op) {
        case BinaryOp::multiply:
            return left.multiply(right);
        case BinaryOp::divide:
            return left.divide(right);
        case BinaryOp::remainder:
            return left.remainder(right);
        case BinaryOp::add:
            return left.add(right);
        default:
            return left.subtract(right);
    }
}

[[nodiscard]] ConstantValue exported_integer(const ExactInteger& value) {
    if (const std::optional<std::uint64_t> magnitude = value.as_unsigned()) {
        return ConstantInteger{.magnitude = *magnitude};
    }
    if (const std::optional<std::uint64_t> magnitude = value.negated().as_unsigned()) {
        return ConstantInteger{.magnitude = *magnitude, .negative = true};
    }
    return ConstantUnsupported{};
}

}  // namespace

Evaluator::Evaluator(Context& context)
    : context_{context}, slots_{context.resolution.get().symbols.size()} {}

Evaluator::Slot& Evaluator::slot_at(SymbolId symbol) {
    return slots_.claim(symbol.index, 1, Slot{}).front();
}

std::optional<ValueId> Evaluator::evaluate(names::ModuleId module, ExprId expr, TypeRef expected) {
    if (!run(Frame{.module = module, .expr = expr})) {
        return std::nullopt;
    }
    evaluated_.emplace_back(module, expr);
    const ValueId value = results_.back();
    return is_of(value, expected) ? std::optional{value} : std::nullopt;
}

// A value of another kind is a mistake that typing reports.
bool Evaluator::is_of(ValueId value, TypeRef expected) const noexcept {
    const TypeKind kind = kind_of(expected);
    return (kind != TypeKind::boolean || std::holds_alternative<bool>(get(value))) &&
           (!is_integer(kind) || std::holds_alternative<ExactInteger>(get(value)));
}

bool Evaluator::run(const Frame& root) {
    root_ = root;
    frames_.assign(1, root_);
    results_.clear();
    failed_ = false;
    left_open_ = false;
    while (!failed_ && !frames_.empty()) {
        const Frame frame = frames_.back();
        step(frame);
    }
    if (!failed_) {
        return true;
    }
    // What was on the way has no value, and is not reported again.
    for (const Frame& frame : frames_) {
        if (frame.defines) {
            slot_at(*frame.defines) =
                Slot{.value = std::nullopt, .state = State::done, .left_open = left_open_};
        }
    }
    if (left_open_) {
        check_open_forms();
    }
    return false;
}

// A value that has no type stops the evaluation, but what is no constant form is one all the
// same, wherever it stands: in what was asked for and in each initializer on the way to the value,
// the innermost first. not_constant says it at the constant that the initializer stands in, so once
// for each of those, which also keeps its search down the frames to what has not been passed.
void Evaluator::check_open_forms() {
    const Context& context = context_;
    bool said = false;  // of the constant that is being walked
    for (std::size_t at = frames_.size(); at-- > 0;) {
        if (at != 0 && !frames_[at].defines) {
            continue;
        }
        const Frame initializer = frames_[at];
        if (!said) {
            const std::size_t reports = context.reports.size();
            frames_.resize(at + 1);  // where not_constant says it
            check_form(initializer.module, initializer.expr);
            said = context.reports.size() != reports;
        }
        if (initializer.defines && names_constant(*initializer.defines)) {
            said = false;
        }
    }
}

void Evaluator::declare(SymbolId constant, names::ModuleId module, std::optional<ExprId> init,
                        TypeRef expected) {
    Slot slot;
    if (init) {
        slot.definition = Definition{.module = module, .init = *init, .expected = expected};
    } else {
        slot.state = State::done;
    }
    slot_at(constant) = slot;
}

void Evaluator::force(SymbolId constant) {
    Slot& slot = slot_at(constant);
    if (slot.state != State::untried || !slot.definition) {
        return;
    }
    const Definition at = *slot.definition;
    slot.state = State::evaluating;
    // A failure leaves no value, and is said where it happened.
    static_cast<void>(run(Frame{.module = at.module, .expr = at.init, .defines = constant}));
}

void Evaluator::forget(SymbolId symbol) noexcept { slots_.erase(symbol.index); }

// A field has a slot too, for its default: it is no constant.
std::optional<ValueId> Evaluator::value_of(SymbolId constant) {
    if (!names_constant(constant)) {
        return std::nullopt;
    }
    force(constant);
    const Slot& slot = slot_at(constant);
    Context& context = context_;
    if (slot.state == State::untried && context.early.pending[constant.index] != 0) {
        context.early.types.push_back(constant);  // typed first in the next try
    }
    return slot.value;
}

bool Evaluator::names_constant(SymbolId symbol) const noexcept {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, symbol);
    if (named.kind == SymbolKind::constant) {
        return true;
    }
    // A const of a block is a binding, as a let is.
    const auto* stmt = std::get_if<StmtId>(&named.site);
    return named.kind == SymbolKind::local && named.module && stmt != nullptr &&
           std::holds_alternative<ConstStmt>(syntax(*named.module).stmt(*stmt).data);
}

std::optional<std::uint64_t> Evaluator::as_unsigned(ValueId value) const noexcept {
    const auto* integer = std::get_if<ExactInteger>(&get(value));
    return integer != nullptr ? integer->as_unsigned() : std::nullopt;
}

bool Evaluator::is_false(ValueId value) const noexcept {
    const auto* boolean = std::get_if<bool>(&get(value));
    return boolean != nullptr && !*boolean;
}

// Arrays share their spread parts, so each value is looked at once.
bool Evaluator::is_wide(ValueId value) {
    std::vector<ValueId> stack{value};
    while (!stack.empty()) {
        const ValueId at = stack.back();
        if (wide_.contains(at.index)) {
            stack.pop_back();
            continue;
        }
        bool wide = false;
        bool waits = false;
        const auto take = [&](ValueId part) {
            if (const auto found = wide_.find(part.index); found != wide_.end()) {
                wide = wide || found->second;
            } else {
                stack.push_back(part);
                waits = true;
            }
        };
        const Value& data = get(at);
        if (const auto* integer = std::get_if<ExactInteger>(&data)) {
            wide = !integer_fits(*integer, TypeKind::i64);
        } else if (const auto* elements = std::get_if<Elements>(&data)) {
            for (const Part& part : elements->parts) {
                take(part.value);
            }
        } else if (const auto* enum_case = std::get_if<Case>(&data)) {
            std::ranges::for_each(enum_case->payload, take);
        }
        if (!waits) {
            wide_.emplace(at.index, wide);
            stack.pop_back();
        }
    }
    return wide_.at(value.index);
}

bool Evaluator::fits_itself(const FitKey& key, std::vector<FitKey>& parts) const {
    const Context& context = context_;
    const auto [at, wanted, spliced] = key;
    const TypeData& data = context.result.types.get(wanted);
    const Value& held = get(ValueId{.index = at});
    if (const auto* elements = std::get_if<Elements>(&held)) {
        if (spliced || (data.kind == TypeKind::array && data.arguments != ListRef{})) {
            const TypeRef element = spliced ? wanted : context.result.types.argument(wanted, 0);
            for (const Part& part : elements->parts) {
                parts.emplace_back(part.value.index, element, part.spread);
            }
        }
    } else if (const auto* integer = std::get_if<ExactInteger>(&held)) {
        return !is_integer(data.kind) || integer_fits(*integer, data.kind);
    } else if (const auto* number = std::get_if<double>(&held)) {
        return data.kind != TypeKind::f32 || !std::isinf(to_single(*number));
    } else if (const auto* enum_case = std::get_if<Case>(&held);
               enum_case != nullptr && data.kind == TypeKind::option &&
               data.arguments != ListRef{} && !enum_case->payload.empty()) {
        parts.emplace_back(enum_case->payload.front().index,
                           context.result.types.argument(wanted, 0), false);
    }
    return true;
}

// Constants are used often and arrays share their spread parts, so what fits is kept: each value is
// looked at once for each type. A spliced value is a spread array, which is asked about the type of
// its elements, so that one part of many arrays is looked at once.
bool Evaluator::fits(ValueId value, TypeRef type) {
    std::vector<FitKey> stack{{value.index, type, false}};
    std::vector<FitKey> seen;  // added to fits_ on the way
    bool all = true;
    while (all && !stack.empty()) {
        const FitKey key = stack.back();
        stack.pop_back();
        const auto [known, added] = fits_.try_emplace(key, true);
        if (!added) {
            all = known->second;
            continue;
        }
        seen.push_back(key);
        all = fits_itself(key, stack);
    }
    if (!all) {
        // What was on the way may hold what does not fit, or not: it is looked at again.
        for (const FitKey& key : seen) {
            fits_.erase(key);
        }
        fits_.insert_or_assign({value.index, type, false}, false);
    }
    return all;
}

// What is not a constant is said from the form of the node; what has no type is reported already.
void Evaluator::step(const Frame& frame) {
    const ExprData& data = syntax(frame.module).expr(frame.expr).data;
    if (std::holds_alternative<Match>(data) || std::holds_alternative<CatchExpr>(data) ||
        std::holds_alternative<Propagate>(data) || std::holds_alternative<BlockExpr>(data) ||
        std::holds_alternative<SelfExpr>(data)) {
        not_constant();
        return;
    }
    const Context& context = context_;
    const std::optional<ExprInfo>& info =
        context.result.modules[frame.module.index].expressions[frame.expr.index];
    if (!info || is_unknown(kind_of(info->type))) {
        left_open_ = info && kind_of(info->type) == TypeKind::handed_off;
        fail();
        return;
    }
    if (const auto* node = std::get_if<Literal>(&data)) {
        literal(frame, *node);
    } else if (const auto* paren = std::get_if<Paren>(&data)) {
        if (frame.step == 0) {
            await(std::span{&paren->inner, 1});
        } else {
            finish(frame, results_.back(), 1);
        }
    } else if (const auto* negation = std::get_if<Unary>(&data)) {
        unary(frame, *negation);
    } else if (const auto* operation = std::get_if<Binary>(&data)) {
        binary(frame, *operation);
    } else if (std::holds_alternative<PathExpr>(data)) {
        path(frame);
    } else if (const auto* access = std::get_if<Member>(&data)) {
        member(frame, *access);
    } else if (std::holds_alternative<ContextCase>(data)) {
        context_case(frame);
    } else if (const auto* called = std::get_if<Call>(&data)) {
        call(frame, *called);
    } else if (const auto* list = std::get_if<ArrayLiteral>(&data)) {
        array(frame, *list);
    } else if (const auto* fields = std::get_if<StructLiteral>(&data)) {
        structure(frame, *fields);
    } else if (const auto* index = std::get_if<Index>(&data)) {
        element(frame, *index);
    } else {
        fail();  // an error node, which the parser reports
    }
}

// A literal that typing refused does not fit what it has.
void Evaluator::literal(const Frame& frame, const Literal& node) {
    const Context& context = context_;
    const std::string_view text = spelling(context, span_of(frame.module, frame.expr));
    const TypeKind kind = kind_of(type_of(frame));
    switch (node.kind) {
        case LiteralKind::integer: {
            std::optional<ExactInteger> value = ExactInteger::parse(text);
            if (!value) {
                overflow(frame,
                         std::format("the integer has over {} bits, a limit of this compiler",
                                     kMaxIntegerBits));
            } else if (is_integer(kind) && !integer_fits(*value, kind)) {
                fail();
            } else {
                finish(frame, Value{std::move(*value)});
            }
            return;
        }
        case LiteralKind::floating:
            finish(frame, Value{float_value(text, kind == TypeKind::f32)});
            return;
        case LiteralKind::string:
            finish(frame, Value{Text{.module = frame.module, .literal = frame.expr}});
            return;
        case LiteralKind::boolean_true:
        case LiteralKind::boolean_false:
            finish(frame, Value{node.kind == LiteralKind::boolean_true});
            return;
    }
}

void Evaluator::unary(const Frame& frame, const Unary& node) {
    const Context& context = context_;
    const TypeKind kind = kind_of(type_of(frame));
    const auto negated = [&](const ExactInteger& value) {
        ExactInteger result = value.negated();
        if (is_integer(kind) && !integer_fits(result, kind)) {
            report(frame.module, kConstantOverflow,
                   Span{.file = span_of(frame.module, frame.expr).file,
                        .begin = span_of(frame.module, frame.expr).begin,
                        .end = span_of(frame.module, frame.expr).begin + 1},
                   std::format("this constant overflows `{}`",
                               context.result.types.spell(type_of(frame), context.resolution)));
            return;
        }
        finish(frame, Value{std::move(result)}, 1);
    };
    if (frame.step == 0 && node.op == UnaryOp::negate) {
        // - over a literal is one value: the literal alone may not fit the type that the two do.
        const SyntaxTree& tree_of = syntax(frame.module);
        ExprId operand = node.operand;
        while (const auto* paren = std::get_if<Paren>(&tree_of.expr(operand).data)) {
            operand = paren->inner;
        }
        const auto* number = std::get_if<Literal>(&tree_of.expr(operand).data);
        const std::optional<ExactInteger> value =
            number != nullptr && number->kind == LiteralKind::integer
                ? ExactInteger::parse(spelling(context, span_of(frame.module, operand)))
                : std::nullopt;
        // A literal over the limit is evaluated as any other operand, which reports it.
        if (value) {
            if (!is_integer(kind) || integer_fits(value->negated(), kind)) {
                finish(frame, Value{value->negated()});
            } else {
                fail();  // typing reports it
            }
            return;
        }
    }
    if (frame.step == 0) {
        await(std::span{&node.operand, 1});
        return;
    }
    const Value& operand = get(results_.back());
    if (const auto* integer = std::get_if<ExactInteger>(&operand);
        integer != nullptr && node.op == UnaryOp::negate) {
        negated(*integer);
    } else if (const auto* number = std::get_if<double>(&operand);
               number != nullptr && node.op == UnaryOp::negate) {
        finish(frame, Value{-*number}, 1);
    } else if (const auto* boolean = std::get_if<bool>(&operand);
               boolean != nullptr && node.op == UnaryOp::logical_not) {
        finish(frame, Value{!*boolean}, 1);
    } else {
        fail();
    }
}

// The right side of && and || is evaluated only where the left one does not decide (reference).
// It is a constant form all the same.
void Evaluator::short_circuit(const Frame& frame, const Binary& node) {
    if (frame.step == 0) {
        await(std::span{&node.lhs, 1});
        return;
    }
    const auto* last = std::get_if<bool>(&get(results_.back()));
    if (last == nullptr) {
        fail();  // an operand of a mistake that typing reports
        return;
    }
    if (frame.step == 2) {
        finish(frame, results_.back(), 2);
    } else if (*last == (node.op == BinaryOp::logical_or)) {
        check_form(frame.module, node.rhs);
        if (!failed_) {
            finish(frame, results_.back(), 1);
        }
    } else {
        frames_.back().step = 2;
        frames_.push_back(Frame{.module = frame.module, .expr = node.rhs});
    }
}

// NX0701 where the expression is no constant form. What has no type is reported already.
void Evaluator::check_form(names::ModuleId module, ExprId root) {
    std::vector<ExprId> stack{root};
    while (!stack.empty()) {
        const ExprId expr = stack.back();
        stack.pop_back();
        if (!is_constant_form(module, expr, stack)) {
            left_open_ = false;  // said here, so it is not left open as well
            not_constant();
            return;
        }
    }
}

// Whether a callee with no target can be a case with its values: .case, or a path that names one. A
// case whose type arguments are left open has none.
bool Evaluator::names_case(names::ModuleId module, ExprId callee) const {
    const Context& context = context_;
    const SyntaxTree& tree_of = syntax(module);
    while (const auto* paren = std::get_if<Paren>(&tree_of.expr(callee).data)) {
        callee = paren->inner;
    }
    const ExprData& data = tree_of.expr(callee).data;
    if (std::holds_alternative<ContextCase>(data)) {
        return true;
    }
    const auto* path = std::get_if<PathExpr>(&data);
    if (path == nullptr) {
        return false;
    }
    const Span last = tree_of.list(path->path.segments).back();
    const auto use = names::use_at(context.resolution.get().modules[module.index], last.begin);
    const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
    return found != nullptr &&
           names::symbol(context.resolution, found->symbol).kind == names::SymbolKind::enum_case;
}

bool Evaluator::is_constant_form(names::ModuleId module, ExprId expr,
                                 std::vector<ExprId>& parts) const {
    const Context& context = context_;
    const SyntaxTree& tree_of = syntax(module);
    const ModuleTypes& tables = context.result.modules[module.index];
    const ExprData& data = tree_of.expr(expr).data;
    const std::optional<Target>& target = tables.targets[expr.index];
    if (const auto* paren = std::get_if<Paren>(&data)) {
        parts.push_back(paren->inner);
    } else if (const auto* negation = std::get_if<Unary>(&data)) {
        parts.push_back(negation->operand);
    } else if (const auto* operation = std::get_if<Binary>(&data)) {
        parts.push_back(operation->lhs);
        parts.push_back(operation->rhs);
    } else if (std::holds_alternative<PathExpr>(data)) {
        const std::span<const SegmentInfo> found = tables.paths.find(expr.index);
        return found.empty() || is_constant_path(found);
    } else if (const auto* access = std::get_if<Member>(&data)) {
        parts.push_back(access->base);
        return !target || is_constant_member(*target);
    } else if (const auto* called = std::get_if<Call>(&data)) {
        std::ranges::transform(tree_of.list(called->args), std::back_inserter(parts),
                               &CallArg::value);
        // A function or a method is called, whatever its type, known or not.
        return target
                   ? target->kind == TargetKind::conversion || target->kind == TargetKind::enum_case
                   : names_case(module, called->callee);
    } else if (const auto* list = std::get_if<ArrayLiteral>(&data)) {
        for (const ArrayElement element : tree_of.list(list->elements)) {
            parts.push_back(element.value);
        }
    } else if (const auto* fields = std::get_if<StructLiteral>(&data)) {
        for (const FieldInit field : tree_of.list(fields->fields)) {
            parts.push_back(field.value);
        }
    } else if (const auto* index = std::get_if<Index>(&data)) {
        parts.push_back(index->base);
        const Subscript& subscript = index->subscript;
        if (subscript.is_range || !subscript.lower) {
            return false;
        }
        parts.push_back(*subscript.lower);
    } else {
        return std::holds_alternative<Literal>(data) || std::holds_alternative<ContextCase>(data) ||
               std::holds_alternative<ErrorExpr>(data);
    }
    return true;
}

// A case, or a constant and its members.
bool Evaluator::is_constant_path(std::span<const SegmentInfo> segments) const noexcept {
    const auto head = std::ranges::find_if(
        segments, [](const SegmentInfo& segment) { return segment.target.has_value(); });
    if (head == segments.end()) {
        return true;  // reported by typing
    }
    const std::optional<Target>& value = head->target;
    if (value && value->kind != TargetKind::enum_case && value->symbol &&
        !names_constant(*value->symbol)) {
        return false;
    }
    return std::all_of(std::next(head), segments.end(), [](const SegmentInfo& segment) {
        return !segment.target || is_constant_member(*segment.target);
    });
}

void Evaluator::binary(const Frame& frame, const Binary& node) {
    if (node.op == BinaryOp::logical_and || node.op == BinaryOp::logical_or) {
        short_circuit(frame, node);
        return;
    }
    if (frame.step == 0) {
        await(std::array{node.lhs, node.rhs});
        return;
    }
    const Value& left = get(results_[results_.size() - 2]);
    const Value& right = get(results_.back());
    std::optional<Value> result;
    if (const auto* lhs = std::get_if<ExactInteger>(&left)) {
        const auto* rhs = std::get_if<ExactInteger>(&right);
        if (rhs != nullptr && is_arithmetic(node.op)) {
            if (const std::optional<ValueId> value = integer_operation(frame, node, *lhs, *rhs)) {
                finish(frame, *value, 2);
            }
            return;
        }
        if (rhs != nullptr) {
            result = compared(node.op, *lhs, *rhs);
        }
    } else if (const auto* first = std::get_if<double>(&left)) {
        if (const auto* second = std::get_if<double>(&right)) {
            if (const auto value = float_operation(node.op, *first, *second)) {
                result = *value;
            } else {
                result = compared(node.op, *first, *second);
            }
        }
    } else if (const auto* one = std::get_if<bool>(&left)) {
        if (const auto* other = std::get_if<bool>(&right)) {
            result = compared(node.op, *one, *other);
        }
    }
    if (result) {
        finish(frame, std::move(*result), 2);
    } else {
        fail();  // the operands of a mistake that typing reports
    }
}

std::optional<ValueId> Evaluator::integer_operation(const Frame& frame, const Binary& node,
                                                    const ExactInteger& left,
                                                    const ExactInteger& right) {
    std::optional<ExactInteger> value = exact_operation(node.op, left, right);
    const TypeKind kind = kind_of(type_of(frame));
    if (value && (!is_integer(kind) || integer_fits(*value, kind))) {
        return add(Value{std::move(*value)});
    }
    const Context& context = context_;
    std::string message;
    if (value) {
        message = std::format("this constant overflows `{}`",
                              context.result.types.spell(type_of(frame), context.resolution));
    } else if (right.is_zero() && (node.op == BinaryOp::divide || node.op == BinaryOp::remainder)) {
        message = "this constant divides by zero";
    } else {
        message = std::format("this constant has over {} bits, a limit of this compiler",
                              kMaxIntegerBits);
    }
    const Span before = span_of(frame.module, node.lhs);
    const Span gap{
        .file = before.file, .begin = before.end, .end = span_of(frame.module, node.rhs).begin};
    report(frame.module, kConstantOverflow, token_in(context, gap, operator_token(node.op)),
           std::move(message));
    return std::nullopt;
}

// The segments of a path that names a value: the value, and then a member of it for each segment.
// step counts the segments that are done, from the one that names the value.
void Evaluator::path(const Frame& frame) {
    const Context& context = context_;
    const ModuleTypes& tables = context.result.modules[frame.module.index];
    const std::span<const SegmentInfo> segments = tables.paths.find(frame.expr.index);
    if (segments.empty()) {
        fail();
        return;
    }
    const auto head = std::ranges::find_if(
        segments, [](const SegmentInfo& segment) { return segment.target.has_value(); });
    const std::optional<Target> named = head == segments.end() ? std::nullopt : head->target;
    if (!named) {
        fail();
        return;
    }
    if (frame.step == 0) {
        if (const std::optional<ValueId> value = named_value(*named)) {
            results_.push_back(*value);
            frames_.back().step = 1;
        }
        return;
    }
    const std::size_t at = static_cast<std::size_t>(head - segments.begin()) + frame.step;
    if (at >= segments.size()) {
        const ValueId value = results_.back();
        finish(frame, value, 1);
        return;
    }
    if (const std::optional<ValueId> value = member_value(results_.back(), segments[at].target)) {
        results_.back() = *value;
        ++frames_.back().step;
    }
}

std::optional<ValueId> Evaluator::named_value(const Target& target) {
    const Context& context = context_;
    if (!target.symbol) {
        fail();
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, *target.symbol);
    if (target.kind == TargetKind::enum_case) {
        if (named.module && !payload_types(context, *target.symbol).empty()) {
            fail();  // a case that takes arguments, which typing reports
            return std::nullopt;
        }
        return add(Value{Case{.symbol = *target.symbol, .payload = {}}});
    }
    if (target.kind != TargetKind::constant && !names_constant(*target.symbol)) {
        not_constant();
        return std::nullopt;
    }
    Slot& slot = slot_at(*target.symbol);
    if (slot.state == State::evaluating) {
        in_cycle(*target.symbol);
        return std::nullopt;
    }
    if (slot.state == State::untried) {
        if (const std::optional<Definition> at = slot.definition) {
            slot.state = State::evaluating;  // first, and then what reads it looks again
            frames_.push_back(
                Frame{.module = at->module, .expr = at->init, .defines = target.symbol});
            return std::nullopt;
        }
        if (context.early.pending[target.symbol->index] != 0) {
            note_early(*target.symbol);
        }
        fail();
        return std::nullopt;
    }
    if (!slot.value) {
        left_open_ = slot.left_open;
        fail();
    }
    return slot.value;
}

void Evaluator::note_early(SymbolId read) {
    Context& context = context_;
    (names_constant(read) ? context.early.types : context.early.defaults).push_back(read);
    std::optional<SymbolId> reader;
    for (const Frame& frame : frames_) {
        if (!frame.defines) {
            continue;
        }
        if (reader) {
            context.early.values.emplace_back(*reader, *frame.defines);
        }
        reader = frame.defines;
    }
    if (reader) {
        context.early.values.emplace_back(*reader, read);
    }
}

// R12: the first constant of the cycle in diagnostic order says it. A cycle of defaults alone is
// none of constants, and what reads it is what is not constant.
void Evaluator::in_cycle(SymbolId read) {
    const Context& context = context_;
    const auto first = std::ranges::find(frames_, std::optional{read}, &Frame::defines);
    const Frame* found = nullptr;
    names::SymbolId defined{};  // by it
    const auto place = [this](const Frame& frame) {
        return std::pair{frame.module.index, span_of(frame.module, frame.expr).begin};
    };
    for (const Frame& frame : std::ranges::subrange{first, frames_.end()}) {
        if (frame.defines && names_constant(*frame.defines) &&
            (found == nullptr || place(frame) < place(*found))) {
            found = &frame;
            defined = *frame.defines;
        }
    }
    if (found == nullptr) {
        not_constant();
        return;
    }
    report(found->module, kNotConstant, span_of(found->module, found->expr),
           std::format("`{}` is in a cycle of constants",
                       names::symbol(context.resolution, defined).name));
}

std::optional<ValueId> Evaluator::member_value(ValueId base, const std::optional<Target>& target) {
    if (target && target->kind == TargetKind::field && target->symbol) {
        return field_value(base, *target->symbol);
    }
    if (target && target->kind == TargetKind::builtin_member && target->builtin_member == "len") {
        if (const auto* elements = std::get_if<Elements>(&get(base))) {
            const std::uint64_t length = length_of(*elements);
            return add(Value{ExactInteger::parse(std::to_string(length)).value_or(ExactInteger{})});
        }
    }
    not_constant();
    return std::nullopt;
}

// A field that a literal does not give has its default, which is evaluated once, when it is first
// read. One that reads itself is in a cycle.
std::optional<ValueId> Evaluator::field_value(ValueId base, SymbolId field) {
    const auto* fields = std::get_if<Fields>(&get(base));
    if (fields == nullptr) {
        fail();
        return std::nullopt;
    }
    const auto found = std::ranges::lower_bound(fields->given, field, {}, &Given::field);
    if (found != fields->given.end() && found->field == field) {
        return found->value;
    }
    const Context& context = context_;
    if (context.early.unchecked[field.index]) {
        note_early(field);  // typed first in the next try
        fail();
        return std::nullopt;
    }
    const Slot& slot = slot_at(field);
    if (slot.state == State::evaluating) {
        in_cycle(field);
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, field);
    const auto* member = std::get_if<MemberId>(&named.site);
    const Field* declared = named.module && member != nullptr
                                ? std::get_if<Field>(&syntax(*named.module).member(*member).data)
                                : nullptr;
    const std::optional<names::ModuleId> home = named.module;
    const std::optional<ExprId> initial =
        declared != nullptr ? declared->default_value : std::nullopt;
    if (slot.state == State::done || !home || !initial) {
        if (!slot.value) {
            left_open_ = slot.left_open;
            fail();
        }
        return slot.value;
    }
    Context& writable = context_;
    writable.written.defaults.push_back(field);
    slot_at(field).state = State::evaluating;
    frames_.push_back(Frame{.module = *home, .expr = *initial, .defines = field});
    return std::nullopt;
}

void Evaluator::member(const Frame& frame, const Member& node) {
    if (frame.step == 0) {
        await(std::span{&node.base, 1});
        return;
    }
    if (const std::optional<ValueId> value = member_value(results_.back(), target_of(frame))) {
        finish(frame, *value, 1);
    }
}

void Evaluator::context_case(const Frame& frame) {
    const std::optional<Target> target = target_of(frame);
    if (!target || target->kind != TargetKind::enum_case || !target->symbol) {
        fail();
        return;
    }
    finish(frame, Value{Case{.symbol = *target->symbol, .payload = {}}});
}

// A conversion, which keeps every value, or a case with its values. A call of a function is no
// constant.
void Evaluator::call(const Frame& frame, const Call& node) {
    const std::optional<Target> target = target_of(frame);
    const bool conversion = target && target->kind == TargetKind::conversion;
    const std::optional<names::SymbolId> named_case =
        target && target->kind == TargetKind::enum_case ? target->symbol : std::nullopt;
    if (!conversion && !named_case) {
        not_constant();
        return;
    }
    const std::span<const CallArg> arguments = syntax(frame.module).list(node.args);
    if (frame.step == 0) {
        std::vector<ExprId> values;
        std::ranges::transform(arguments, std::back_inserter(values), &CallArg::value);
        await(values);
        return;
    }
    if (conversion) {
        if (arguments.size() == 1) {
            finish(frame, results_.back(), 1);
        } else {
            fail();
        }
        return;
    }
    const auto first = results_.end() - static_cast<std::ptrdiff_t>(arguments.size());
    finish(frame, Value{Case{.symbol = *named_case, .payload = {first, results_.end()}}},
           arguments.size());
}

void Evaluator::array(const Frame& frame, const ArrayLiteral& node) {
    const std::span<const ArrayElement> elements = syntax(frame.module).list(node.elements);
    if (frame.step == 0) {
        std::vector<ExprId> values;
        values.reserve(elements.size());
        for (const ArrayElement each : elements) {
            values.push_back(each.value);
        }
        await(values);
        return;
    }
    Elements result;
    result.parts.reserve(elements.size());
    std::uint64_t length = 0;
    std::optional<std::pair<ValueId, std::uint64_t>> longest;  // spread, and where it starts
    std::uint64_t most = 0;                                    // the length of that
    const std::size_t first = results_.size() - elements.size();
    for (std::size_t at = 0; at < elements.size(); ++at) {
        const ValueId value = results_[first + at];
        std::uint64_t count = 1;
        if (elements[at].spread) {
            const auto* spread = std::get_if<Elements>(&get(value));
            if (spread == nullptr) {
                fail();
                return;
            }
            count = length_of(*spread);
        }
        if (count > std::numeric_limits<std::uint64_t>::max() - length) {
            fail();  // typing reports the length
            return;
        }
        if (elements[at].spread && count > most) {
            longest.emplace(value, length);
            most = count;
        }
        length += count;
        result.parts.push_back(Part{.value = value, .end = length, .spread = elements[at].spread});
    }
    if (longest) {
        link(result, longest->first, longest->second);
    }
    finish(frame, Value{std::move(result)}, elements.size());
}

std::uint64_t Evaluator::length_of(const Elements& array) noexcept {
    return array.parts.empty() ? 0 : array.parts.back().end;
}

const Evaluator::Elements& Evaluator::elements_of(ValueId value) const noexcept {
    return *std::get_if<Elements>(&get(value));
}

// The jump goes twice as far as that of the next where the next two jumps are of one length, and
// else to the next.
void Evaluator::link(Elements& made, ValueId longest, std::uint64_t start) const noexcept {
    const Elements& next = elements_of(longest);
    const ValueId first = next.jump.value_or(longest);
    const Elements& once = elements_of(first);
    const ValueId second = once.jump.value_or(first);
    const bool even = next.depth - once.depth == once.depth - elements_of(second).depth;
    made.longest = longest;
    made.jump = even ? second : longest;
    made.before = start + next.before;
    made.depth = next.depth + 1;
}

ValueId Evaluator::element_at(const Elements& array, std::uint64_t at) const noexcept {
    const Elements* top = &array;
    while (true) {
        // Those of the chain from top that hold the element come first: the last of them is found.
        const auto holds = [top, at](const Elements& down) {
            const std::uint64_t start = top->before - down.before;
            return start <= at && at - start < length_of(down);
        };
        const Elements* last = top;
        while (last->longest && last->jump) {
            if (const Elements& far = elements_of(*last->jump); holds(far)) {
                last = &far;
            } else if (const Elements& next = elements_of(*last->longest); holds(next)) {
                last = &next;
            } else {
                break;
            }
        }
        at -= top->before - last->before;
        const auto part = std::ranges::upper_bound(last->parts, at, {}, &Part::end);
        if (!part->spread) {
            return part->value;
        }
        at -= part == last->parts.begin() ? 0 : std::prev(part)->end;
        top = &elements_of(part->value);
    }
}

void Evaluator::structure(const Frame& frame, const StructLiteral& node) {
    const Context& context = context_;
    const FieldInitList fields = syntax(frame.module).list(node.fields);
    if (frame.step == 0) {
        std::vector<ExprId> values;
        values.reserve(fields.size());
        for (const FieldInit field : fields) {
            values.push_back(field.value);
        }
        await(values);
        return;
    }
    const std::optional<SymbolId> structure = context.result.types.get(type_of(frame)).symbol;
    if (!structure) {
        fail();
        return;
    }
    Fields result;
    result.given.reserve(fields.size());
    std::size_t at = results_.size() - fields.size();
    for (const FieldInit field : fields) {
        if (const auto symbol =
                context.queries.member_of(*structure, spelling(context, field.name))) {
            result.given.push_back({.field = *symbol,
                                    .value = results_[at],
                                    .written = static_cast<std::uint32_t>(result.given.size())});
        }
        ++at;
    }
    std::ranges::sort(result.given, {}, &Given::field);
    finish(frame, Value{std::move(result)}, fields.size());
}

// The element at an index of a constant array, found through the spreads that hold it. A range
// makes a view, which is no constant.
void Evaluator::element(const Frame& frame, const Index& node) {
    const Subscript& subscript = node.subscript;
    if (subscript.is_range || !subscript.lower) {
        not_constant();
        return;
    }
    if (frame.step == 0) {
        await(std::array{node.base, *subscript.lower});
        return;
    }
    const auto* elements = std::get_if<Elements>(&get(results_[results_.size() - 2]));
    const std::optional<std::uint64_t> index = as_unsigned(results_.back());
    if (elements == nullptr || !index) {
        fail();
        return;
    }
    const std::uint64_t length = length_of(*elements);
    const bool from_end = subscript.lower_from_end;
    const bool outside = from_end ? *index == 0 || *index > length : *index >= length;
    if (outside) {
        report(frame.module, kBadIndex, span_of(frame.module, *subscript.lower),
               std::format("outside an array of length {}", length));
        return;
    }
    finish(frame, element_at(*elements, from_end ? length - *index : *index), 2);
}

void Evaluator::await(std::span<const ExprId> children) {
    frames_.back().step = 1;
    const names::ModuleId module = frames_.back().module;
    for (const ExprId child : children | std::views::reverse) {
        frames_.push_back(Frame{.module = module, .expr = child});
    }
}

// A value of f32 is rounded to it. The value of a constant or of the default of a field is kept for
// it, and the frame that reads it then looks again.
void Evaluator::finish(const Frame& frame, ValueId value, std::size_t children) {
    if (const auto* number = std::get_if<double>(&get(value));
        number != nullptr && kind_of(type_of(frame)) == TypeKind::f32 &&
        to_single(*number) != *number) {
        value = add(Value{to_single(*number)});
    }
    results_.resize(results_.size() - children);
    frames_.pop_back();
    if (frame.defines) {
        Slot& slot = slot_at(*frame.defines);
        std::optional<ValueId> kept = value;
        if (slot.definition && !is_of(value, slot.definition->expected)) {
            kept.reset();  // a mistake that typing reports
        }
        slot = Slot{.value = kept, .state = State::done};
        if (names_constant(*frame.defines)) {
            evaluated_.emplace_back(frame.module, frame.expr);
        }
        return;
    }
    results_.push_back(value);
}

void Evaluator::finish(const Frame& frame, Value value, std::size_t children) {
    finish(frame, add(std::move(value)), children);
}

ValueId Evaluator::add(Value value) {
    values_.push_back(std::move(value));
    return ValueId{.index = static_cast<std::uint32_t>(values_.size() - 1)};
}

void Evaluator::reach_parts(const Value& value, std::span<std::uint8_t> reached) noexcept {
    const auto reach = [reached](ValueId part) { reached[part.index] = 1; };
    if (const auto* elements = std::get_if<Elements>(&value)) {
        std::ranges::for_each(elements->parts, reach, &Part::value);
    } else if (const auto* fields = std::get_if<Fields>(&value)) {
        std::ranges::for_each(fields->given, reach, &Given::value);
    } else if (const auto* enum_case = std::get_if<Case>(&value)) {
        std::ranges::for_each(enum_case->payload, reach);
    }
}

ConstantValue Evaluator::exported(const Value& value, std::span<const ConstantId> ids) const {
    const auto id_of = [ids](ValueId part) { return ids[part.index]; };
    if (const auto* text = std::get_if<Text>(&value)) {
        return text_literal(spelling(context_, span_of(text->module, text->literal)));
    }
    if (const auto* integer = std::get_if<ExactInteger>(&value)) {
        return exported_integer(*integer);
    }
    if (const auto* boolean = std::get_if<bool>(&value)) {
        return *boolean;
    }
    if (const auto* elements = std::get_if<Elements>(&value)) {
        ConstantArray array;
        array.parts.reserve(elements->parts.size());
        for (const Part& part : elements->parts) {
            array.parts.push_back({.value = id_of(part.value), .spread = part.spread});
        }
        return array;
    }
    if (const auto* fields = std::get_if<Fields>(&value)) {
        ConstantStruct structure;
        structure.given.resize(fields->given.size());
        for (const Given& given : fields->given) {
            structure.given[given.written] = {.field = given.field, .value = id_of(given.value)};
        }
        return structure;
    }
    if (const auto* enum_case = std::get_if<Case>(&value)) {
        ConstantCase made{.symbol = enum_case->symbol, .payload = {}};
        made.payload.reserve(enum_case->payload.size());
        std::ranges::transform(enum_case->payload, std::back_inserter(made.payload), id_of);
        return made;
    }
    return ConstantUnsupported{};  // a float
}

// A value is added after those that it holds, so one pass down the values finds all that the
// constants reach, and one pass up gives each its new ID after those of its parts.
ConstantTable Evaluator::table() const {
    std::vector<std::pair<SymbolId, ValueId>> roots;
    std::vector<std::uint8_t> reached(values_.size());  // bytes, as those of TypeTable
    for (std::size_t at = 0; at < slots_.keys(); ++at) {
        const std::span<const Slot> slot = slots_.find(at);
        const SymbolId symbol{.index = static_cast<std::uint32_t>(at)};
        if (!slot.empty() && slot.front().value && names_constant(symbol)) {
            roots.emplace_back(symbol, *slot.front().value);
            reached[slot.front().value->index] = 1;
        }
    }
    for (std::size_t at = values_.size(); at-- > 0;) {
        if (reached[at] != 0) {
            reach_parts(values_[at], reached);
        }
    }
    ConstantTable made;
    made.values.reserve(static_cast<std::size_t>(std::ranges::count(reached, std::uint8_t{1})));
    std::vector<ConstantId> ids(values_.size());  // by ValueId, of those that are reached
    for (std::size_t at = 0; at < values_.size(); ++at) {
        if (reached[at] != 0) {
            ids[at] = ConstantId{.index = static_cast<std::uint32_t>(made.values.size())};
            made.values.push_back(exported(values_[at], ids));
        }
    }
    for (const auto& [symbol, value] : roots) {
        made.constants.emplace_hint(made.constants.end(), symbol, ids[value.index]);
    }
    return made;
}

// Said at the initializer of the constant that is being evaluated, or else at what was asked for.
void Evaluator::not_constant() {
    const auto reversed = frames_ | std::views::reverse;
    const auto found = std::ranges::find_if(reversed, [this](const Frame& frame) {
        return frame.defines && names_constant(*frame.defines);
    });
    const Frame& at = found == reversed.end() ? root_ : *found;
    report(at.module, kNotConstant, span_of(at.module, at.expr),
           "this is not a compile-time constant");
}

void Evaluator::overflow(const Frame& frame, std::string message) {
    report(frame.module, kConstantOverflow, span_of(frame.module, frame.expr), std::move(message));
}

void Evaluator::report(names::ModuleId module, DiagnosticCode code, Span at, std::string message) {
    detail::report(context_, module, code, at, std::move(message));
    fail();
}

const SyntaxTree& Evaluator::syntax(names::ModuleId module) const noexcept {
    return tree(context_, module);
}

Span Evaluator::span_of(names::ModuleId module, ExprId expr) const noexcept {
    return syntax(module).span(syntax(module).expr(expr).span);
}

TypeKind Evaluator::kind_of(TypeRef type) const noexcept {
    const Context& context = context_;
    return context.result.types.get(type).kind;
}

TypeRef Evaluator::type_of(const Frame& frame) const {
    Context& context = context_;
    const std::optional<ExprInfo>& info =
        context.result.modules[frame.module.index].expressions[frame.expr.index];
    return info ? info->type : context.result.types.of(TypeKind::error);
}

std::optional<Target> Evaluator::target_of(const Frame& frame) const noexcept {
    const Context& context = context_;
    return context.result.modules[frame.module.index].targets[frame.expr.index];
}

}  // namespace nex::analysis::detail
