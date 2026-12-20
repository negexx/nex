// The control flow of a body (slice 7 spec, Lowering rules): conditions, the join local of && and
// || where their value is used, if and for.
#include "analysis/analysis.hpp"
#include "analysis/flow/builder.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <variant>

namespace nex::analysis::flow::detail {

// ----- Conditions -----

void Lowerer::step(const CondFrame& frame) {
    const ExprData& data = tree().expr(frame.expr).data;
    if (const auto* binary = std::get_if<Binary>(&data);
        binary != nullptr && is_short_circuit(binary->op)) {
        if (frame.step == 0) {
            ++graph_.work.nodes;
            fork(frame, *binary);
        } else if (frame.step == 1) {
            builder_.switch_to(frame.rest);
            work_.emplace_back(CondFrame{.expr = frame.expr,
                                         .on_true = frame.on_true,
                                         .on_false = frame.on_false,
                                         .step = 2});
            work_.emplace_back(CondFrame{
                .expr = binary->rhs, .on_true = frame.on_true, .on_false = frame.on_false});
        } else {
            builder_.close_region();
        }
        return;
    }
    if (const auto* paren = std::get_if<Paren>(&data)) {
        ++graph_.work.nodes;
        work_.emplace_back(
            CondFrame{.expr = paren->inner, .on_true = frame.on_true, .on_false = frame.on_false});
        return;
    }
    if (const auto* unary = std::get_if<Unary>(&data);
        unary != nullptr && unary->op == UnaryOp::logical_not) {
        ++graph_.work.nodes;
        work_.emplace_back(CondFrame{
            .expr = unary->operand, .on_true = frame.on_false, .on_false = frame.on_true});
        return;
    }
    // Anything else is a value, which is branched on. Its own frame counts it.
    if (frame.step == 0) {
        work_.emplace_back(CondFrame{
            .expr = frame.expr, .on_true = frame.on_true, .on_false = frame.on_false, .step = 1});
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = Site::read});
        return;
    }
    branch_on(pop_temp(), frame.on_true, frame.on_false, span_of(frame.expr));
}

// The fork rejoins, so what the statement makes from here on is begun before it: the region opens
// ahead of the left operand, which may fork itself.
void Lowerer::fork(const CondFrame& frame, const Binary& binary) {
    builder_.open_region();
    const BlockId rest = builder_.new_block(span_of(binary.rhs));
    const bool both = binary.op == BinaryOp::logical_and;
    work_.emplace_back(CondFrame{.expr = frame.expr,
                                 .on_true = frame.on_true,
                                 .on_false = frame.on_false,
                                 .step = 1,
                                 .rest = rest});
    work_.emplace_back(CondFrame{.expr = binary.lhs,
                                 .on_true = both ? rest : frame.on_true,
                                 .on_false = both ? frame.on_false : rest});
}

void Lowerer::branch_on(std::optional<TempId> condition, BlockId on_true, BlockId on_false,
                        Span span) {
    if (condition) {
        builder_.terminate(
            Branch{.condition = *condition, .on_true = on_true, .on_false = on_false}, span);
    } else {
        // A construct that is not lowered gives no value, and no edge is guessed for it.
        builder_.terminate(Unreachable{}, span);
    }
}

// The join local is begun before the branches that write it.
void Lowerer::fork_value(const ExprFrame& frame, const Binary& binary) {
    const Span span = span_of(frame.expr);
    const LocalId join =
        builder_.local({.kind = LocalKind::join, .type = info(frame.expr).type, .span = span});
    builder_.begin_join(join, span);
    const BlockId on_true = builder_.new_block(span);
    const BlockId on_false = builder_.new_block(span);
    const BlockId joined = builder_.new_block(span);
    work_.emplace_back(JoinFrame{.expr = frame.expr,
                                 .site = frame.site,
                                 .join = join,
                                 .on_true = on_true,
                                 .on_false = on_false,
                                 .joined = joined});
    fork(CondFrame{.expr = frame.expr, .on_true = on_true, .on_false = on_false}, binary);
}

void Lowerer::step(const JoinFrame& frame) {
    const Span span = span_of(frame.expr);
    const TypeRef type = info(frame.expr).type;
    for (const bool value : {true, false}) {
        builder_.switch_to(value ? frame.on_true : frame.on_false);
        const TempId made = constant(value, type, span);
        builder_.emit(Init{.local = frame.join, .value = made}, span);
        builder_.terminate(Jump{.target = frame.joined}, span);
    }
    builder_.switch_to(frame.joined);
    leave(ExprFrame{.expr = frame.expr, .site = frame.site}, Place{.root = frame.join});
}

// ----- if -----

void Lowerer::statement(const StmtFrame& frame, const If& branch) {
    builder_.begin_statement();
    const BlockId then_block = builder_.new_block(tree().span(tree().stmt(branch.then_block).span));
    std::optional<BlockId> else_block;
    if (branch.else_branch) {
        else_block = builder_.new_block(tree().span(tree().stmt(*branch.else_branch).span));
    }
    const BlockId join = builder_.new_block(tree().span(tree().stmt(frame.stmt).span));
    work_.emplace_back(IfFrame{
        .stmt = frame.stmt, .then_block = then_block, .else_block = else_block, .join = join});
    work_.emplace_back(CondFrame{
        .expr = branch.condition, .on_true = then_block, .on_false = else_block.value_or(join)});
}

// The condition is done at step 0, the then block at step 1 and the else branch at step 2. What the
// condition made ends after the whole statement.
void Lowerer::step(const IfFrame& frame) {
    const auto& node = std::get<If>(tree().stmt(frame.stmt).data);
    const auto enter = [this, &frame](BlockId block, StmtId body, std::uint32_t next) {
        builder_.switch_to(block);
        IfFrame after = frame;
        after.step = next;
        work_.emplace_back(after);
        work_.emplace_back(StmtFrame{.stmt = body});
    };
    if (frame.step == 0) {
        enter(frame.then_block, node.then_block, 1);
        return;
    }
    const StmtId done = frame.step == 1 ? node.then_block : node.else_branch.value();
    if (builder_.current()) {
        builder_.terminate(Jump{.target = frame.join}, end_of(tree().span(tree().stmt(done).span)));
    }
    if (frame.step == 1 && node.else_branch) {
        enter(frame.else_block.value(), *node.else_branch, 2);
        return;
    }
    builder_.switch_to(frame.join);
    builder_.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

// ----- for -----

// a, then b.
void Lowerer::statement(const StmtFrame& frame, const For& loop) {
    builder_.begin_statement();
    work_.emplace_back(ForFrame{.stmt = frame.stmt});
    work_.emplace_back(ExprFrame{.expr = loop.to, .site = Site::read});
    work_.emplace_back(ExprFrame{.expr = loop.from, .site = Site::read});
}

void Lowerer::step(const ForFrame& frame) {
    if (frame.step == 0) {
        start_loop(frame);
    } else {
        finish_loop(frame);
    }
}

// The bounds are done: the hidden counter starts at the lower one, the head tests it and the body
// begins the binding from it.
void Lowerer::start_loop(const ForFrame& frame) {
    const auto& loop = std::get<For>(tree().stmt(frame.stmt).data);
    const Span span = tree().span(tree().stmt(frame.stmt).span);
    const std::optional<TempId> upper = pop_temp();
    const std::optional<TempId> lower = pop_temp();
    const TypeRef type = tables().bindings.at(frame.stmt);

    ForFrame after = frame;
    after.step = 1;
    after.counter = builder_.local({.kind = LocalKind::counter, .type = type, .span = span});
    if (lower) {
        builder_.emit(Init{.local = after.counter, .value = lower}, span);
    }
    after.head = builder_.new_block(span);
    const BlockId body = builder_.new_block(tree().span(tree().stmt(loop.body).span));
    after.exit = builder_.new_block(span);
    builder_.terminate(Jump{.target = after.head}, span);

    builder_.switch_to(after.head);
    std::optional<TempId> below;
    if (upper) {
        const TempId count = take(Place{.root = after.counter}, type, Site::read, span).value();
        below = temporary(boolean_, span);
        builder_.emit(
            BinaryInstr{.result = *below, .op = BinaryOp::less, .lhs = count, .rhs = *upper}, span);
    }
    branch_on(below, body, after.exit, span);

    builder_.switch_to(body);
    if (!loop.wildcard) {
        const Span name = tree().span(loop.binding);
        const LocalId local = builder_.local(
            {.kind = LocalKind::binding, .name = spelled(name), .type = type, .span = name});
        builder_.begin(local, name);
        builder_.emit(Init{.local = local,
                           .value = take(Place{.root = after.counter}, type, Site::read, name)},
                      name);
        locals_.emplace(queries_.declared(module_, names::SymbolKind::local, frame.stmt).value(),
                        local);
        after.binding = local;
    }
    work_.emplace_back(after);
    work_.emplace_back(StmtFrame{.stmt = loop.body});
}

// The body is done: the binding ends, and the counter goes up by one.
void Lowerer::finish_loop(const ForFrame& frame) {
    const auto& loop = std::get<For>(tree().stmt(frame.stmt).data);
    const Span closing = end_of(tree().span(tree().stmt(loop.body).span));
    if (frame.binding) {
        builder_.end(*frame.binding, closing);
    }
    if (builder_.current()) {
        // What a step makes ends in it, as the next one makes it again.
        builder_.begin_statement();
        const TypeRef type = graph_.locals[frame.counter.index].type;
        const TempId count = take(Place{.root = frame.counter}, type, Site::read, closing).value();
        const TempId one = constant(std::uint64_t{1}, type, closing);
        const TempId next = temporary(type, closing);
        builder_.emit(BinaryInstr{.result = next, .op = BinaryOp::add, .lhs = count, .rhs = one},
                      closing);
        builder_.emit(Store{.place = {.root = frame.counter}, .value = next}, closing);
        builder_.end_statement(closing);
        builder_.terminate(Jump{.target = frame.head}, closing);
    }
    builder_.switch_to(frame.exit);
    builder_.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

}  // namespace nex::analysis::flow::detail
