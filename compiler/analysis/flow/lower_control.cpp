// The control flow of a body (slice 7 spec, Lowering rules): conditions, the join local of && and
// || where their value is used, if, for, match, ? and catch.
#include "analysis/analysis.hpp"
#include "analysis/flow/builder.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// The payload of a case, at that position, of what is at the place.
[[nodiscard]] Place payload_of(Place place, std::string_view name,
                               std::optional<names::SymbolId> symbol = std::nullopt,
                               std::size_t position = 0) {
    place.projections.push_back({.kind = ProjectionKind::payload,
                                 .symbol = symbol,
                                 .name = name,
                                 .position = static_cast<std::uint32_t>(position)});
    return place;
}

}  // namespace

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
    const TempId condition = needed(pop_temp(), frame.expr);
    branch_on(condition, frame.on_true, frame.on_false, span_of(frame.expr));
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

void Lowerer::branch_on(TempId condition, BlockId on_true, BlockId on_false, Span span) {
    builder_.terminate(Branch{.condition = condition, .on_true = on_true, .on_false = on_false},
                       span);
}

// The join local is begun before the branches that write it.
void Lowerer::fork_value(const ExprFrame& frame, const Binary& binary) {
    const Span span = span_of(frame.expr);
    const LocalId join = builder_.local(
        {.kind = LocalKind::join, .name = {}, .type = info(frame.expr).type, .span = span});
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
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          Place{.root = frame.join, .projections = {}});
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
    const StmtId done = frame.step == 1 ? node.then_block : given(node.else_branch);
    if (builder_.current()) {
        builder_.terminate(Jump{.target = frame.join}, end_of(tree().span(tree().stmt(done).span)));
    }
    if (frame.step == 1 && node.else_branch) {
        enter(given(frame.else_block), *node.else_branch, 2);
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
    const std::optional<TempId> last = pop_temp();
    const TempId lower = needed(pop_temp(), loop.from);
    const TempId upper = needed(last, loop.to);
    const TypeRef type = tables().bindings.at(frame.stmt);

    ForFrame after = frame;
    after.step = 1;
    after.counter =
        builder_.local({.kind = LocalKind::counter, .name = {}, .type = type, .span = span});
    builder_.emit(Init{.local = after.counter, .value = lower}, span);
    after.head = builder_.new_block(span);
    const BlockId body = builder_.new_block(tree().span(tree().stmt(loop.body).span));
    after.exit = builder_.new_block(span);
    builder_.terminate(Jump{.target = after.head}, span);

    builder_.switch_to(after.head);
    const TempId count =
        given(take(Place{.root = after.counter, .projections = {}}, type, Site::read, span));
    const TempId below = temporary(boolean_, span);
    builder_.emit(BinaryInstr{.result = below, .op = BinaryOp::less, .lhs = count, .rhs = upper},
                  span);
    branch_on(below, body, after.exit, span);

    builder_.switch_to(body);
    if (!loop.wildcard) {
        const Span name = tree().span(loop.binding);
        const LocalId local = builder_.local(
            {.kind = LocalKind::binding, .name = spelled(name), .type = type, .span = name});
        builder_.begin(local, name);
        builder_.emit(Init{.local = local,
                           .value = take(Place{.root = after.counter, .projections = {}}, type,
                                         Site::read, name)},
                      name);
        locals_.emplace(given(queries_.declared(module_, names::SymbolKind::local, frame.stmt)),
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
        const TempId count =
            given(take(Place{.root = frame.counter, .projections = {}}, type, Site::read, closing));
        const TempId one = constant(std::uint64_t{1}, type, closing);
        const TempId next = temporary(type, closing);
        builder_.emit(BinaryInstr{.result = next, .op = BinaryOp::add, .lhs = count, .rhs = one},
                      closing);
        builder_.emit(Store{.place = {.root = frame.counter, .projections = {}}, .value = next},
                      closing);
        builder_.end_statement(closing);
        builder_.terminate(Jump{.target = frame.head}, closing);
    }
    builder_.switch_to(frame.exit);
    builder_.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

// ----- What cases are tested on -----

ExprFrame Lowerer::handled(ExprId operand) const {
    return {.expr = operand,
            .site = is_bare_binding(operand) ? std::optional{Site::transfer} : std::nullopt};
}

Place Lowerer::tested(const Value& value, ExprId operand) {
    if (const auto* temp = std::get_if<TempId>(&value)) {
        return {.root = *temp, .projections = {}};
    }
    if (std::holds_alternative<std::monostate>(value)) {
        return {.root = needed(std::nullopt, operand), .projections = {}};
    }
    const auto& place = std::get<Place>(value);
    const auto* local = std::get_if<LocalId>(&place.root);
    // Such a local holds the value of an expression, which the statement owns already.
    if (local != nullptr && place.projections.empty() &&
        graph_.locals[local->index].kind == LocalKind::join) {
        return place;
    }
    return {.root = given(take(place, info(operand).type, Site::read, value_span(operand))),
            .projections = {}};
}

LocalId Lowerer::bind(names::SymbolSite site, TypeRef type, Span name, const Place& place,
                      bool pattern) {
    const LocalId local = builder_.local(
        {.kind = LocalKind::binding, .name = spelled(name), .type = type, .span = name});
    builder_.begin(local, name);
    builder_.emit(Init{.local = local, .value = take(place, type, Site::transfer, name, pattern)},
                  name);
    locals_.emplace(given(queries_.declared(module_, names::SymbolKind::local, site)), local);
    return local;
}

TypeRef Lowerer::result_part(TypeRef type, std::size_t at) const {
    const TypeTable& types = analysis_.get().types;
    return types.get(type).kind == TypeKind::result ? types.argument(type, at) : handed_off_;
}

// A block where an expression stands has no value.
void Lowerer::expression(const ExprFrame& frame, const BlockExpr& block) {
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(StmtFrame{.stmt = block.block});
        return;
    }
    leave(frame, {});
}

// ----- match -----

// The scrutinee, then the local that the arms write, then the region that rejoins them.
void Lowerer::expression(const ExprFrame& frame, const Match& match) {
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(ExprFrame{.expr = match.scrutinee, .site = std::nullopt});
        return;
    }
    const Span span = span_of(frame.expr);
    Place scrutinee = tested(pop(), match.scrutinee);
    // An owned temporary moves into a local, so that an arm that binds the whole value does not
    // consume what the other arms read.
    if (const auto* temp = std::get_if<TempId>(&scrutinee.root);
        temp != nullptr && graph_.temps[temp->index].owned) {
        const Temp held = graph_.temps[temp->index];
        const LocalId local = builder_.local(
            {.kind = LocalKind::scrutinee, .name = {}, .type = held.type, .span = held.span});
        builder_.begin_join(local, held.span);
        builder_.emit(Init{.local = local, .value = *temp}, held.span);
        scrutinee = {.root = local, .projections = {}};
    }
    std::optional<LocalId> result;
    const TypeRef type = info(frame.expr).type;
    if (analysis_.get().types.get(type).kind != TypeKind::void_type) {
        result = builder_.local({.kind = LocalKind::join, .name = {}, .type = type, .span = span});
        builder_.begin_join(*result, span);
    }
    builder_.open_region();
    const BlockId fork = given(builder_.current());
    work_.emplace_back(MatchFrame{.expr = frame.expr,
                                  .site = frame.site,
                                  .scrutinee = std::move(scrutinee),
                                  .fork = fork,
                                  .join = builder_.new_block(span),
                                  .result = result,
                                  .tests = fork,
                                  .bindings = {}});
}

void Lowerer::step(const MatchFrame& frame) {
    const auto arms = tree().list(std::get<Match>(tree().expr(frame.expr).data).arms);
    if (frame.arm == arms.size()) {
        close_match(frame);
    } else if (frame.step == 0) {
        start_arm(frame, arms[frame.arm]);
    } else if (frame.step == 1) {
        lower_arm(frame, arms[frame.arm]);
    } else {
        finish_arm(frame, arms[frame.arm]);
    }
}

// An arm that no value reaches, or that stands after one that takes every value, is not tested, and
// nothing leads to its block.
void Lowerer::start_arm(const MatchFrame& frame, const Arm& arm) {
    MatchFrame next = frame;
    next.step = 1;
    std::optional<BlockId> on_other;
    if (!frame.tests || analysis_.get().unreached_arms.contains({module_.index, arm.body.index})) {
        builder_.switch_to(builder_.new_block(span_of(arm.body)));
    } else {
        builder_.switch_to(*frame.tests);
        const PatternNode& pattern = tree().pattern(arm.pattern);
        const Span at = tree().span(pattern.span);
        if (std::holds_alternative<CasePattern>(pattern.data)) {
            on_other = builder_.new_block(at);
            next.tests = on_other;
        } else {
            next.tests.reset();
            // Nothing begins in the block where the region branched.
            if (frame.tests == frame.fork) {
                const BlockId body = builder_.new_block(at);
                builder_.terminate(Jump{.target = body}, at);
                builder_.switch_to(body);
            }
        }
    }
    work_.emplace_back(std::move(next));
    work_.emplace_back(
        PatternFrame{.pattern = arm.pattern, .place = frame.scrutinee, .on_other = on_other});
}

// The tests of a pattern, the outer before the inner ones, each on the edge that passed the one
// before. What it binds is noted, to be begun once all of them have passed.
void Lowerer::step(const PatternFrame& frame) {
    ++graph_.work.nodes;
    const PatternNode& pattern = tree().pattern(frame.pattern);
    if (std::holds_alternative<BindingPattern>(pattern.data)) {
        bound_.push_back(frame);
        return;
    }
    const auto* named = std::get_if<CasePattern>(&pattern.data);
    if (named == nullptr) {
        return;  // a wildcard
    }
    // A built-in case, and one that the tables leave open, is known by its name alone.
    const std::optional<Target>& target = tables().patterns[frame.pattern.index];
    const std::optional<names::SymbolId> symbol = target ? target->symbol : std::nullopt;
    const std::string_view name = spelled(tree().list(named->path.segments).back());
    if (frame.on_other) {
        const Span at = tree().span(pattern.span);
        const BlockId on_match = builder_.new_block(at);
        builder_.terminate(
            builder_.case_test({.place = frame.place, .symbol = symbol, .name = name}, on_match,
                               *frame.on_other),
            at);
        builder_.switch_to(on_match);
    }
    const auto payload = tree().list(named->payload);
    for (std::size_t index = payload.size(); index-- > 0;) {
        work_.emplace_back(PatternFrame{.pattern = payload[index],
                                        .place = payload_of(frame.place, name, symbol, index),
                                        .on_other = frame.on_other});
    }
}

// An arm of a match that has a value transfers its own into the join local.
void Lowerer::lower_arm(const MatchFrame& frame, const Arm& arm) {
    MatchFrame next = frame;
    next.step = 2;
    next.bindings.clear();
    for (const PatternFrame& bound : bound_) {
        const Span name =
            tree().span(std::get<BindingPattern>(tree().pattern(bound.pattern).data).name);
        next.bindings.push_back(
            bind(bound.pattern, tables().bindings.at(bound.pattern), name, bound.place, true));
    }
    bound_.clear();
    work_.emplace_back(std::move(next));
    work_.emplace_back(ExprFrame{
        .expr = arm.body,
        .site = frame.result ? std::optional{Site::transfer} : std::nullopt,
    });
}

void Lowerer::finish_arm(const MatchFrame& frame, const Arm& arm) {
    const Value value = pop();
    const Span closing = end_of(span_of(arm.body));
    const auto* temp = std::get_if<TempId>(&value);
    if (builder_.current() && frame.result && temp != nullptr) {
        builder_.emit(Init{.local = *frame.result, .value = *temp}, closing);
    }
    for (const LocalId binding : frame.bindings | std::views::reverse) {
        builder_.end(binding, closing);
    }
    if (builder_.current()) {
        builder_.terminate(Jump{.target = frame.join}, closing);
    }
    MatchFrame next = frame;
    ++next.arm;
    next.step = 0;
    work_.emplace_back(std::move(next));
}

// What passes the last test has no arm. Where no arm leads to the join, nothing does.
void Lowerer::close_match(const MatchFrame& frame) {
    if (frame.tests) {
        builder_.switch_to(*frame.tests);
        builder_.terminate(Unreachable{}, span_of(frame.expr));
    }
    builder_.switch_to(frame.join);
    builder_.close_region();
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          frame.result ? Value{Place{.root = *frame.result, .projections = {}}} : Value{});
}

// ----- ? -----

void Lowerer::expression(const ExprFrame& frame, const Propagate& propagate) {
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(handled(propagate.operand));
        return;
    }
    finish_propagate(frame, propagate.operand);
}

// The error edge leaves, so it rejoins nothing and needs no region.
void Lowerer::finish_propagate(const ExprFrame& frame, ExprId operand) {
    const Span span = span_of(frame.expr);
    const Place result = tested(pop(), operand);
    const TypeRef success = info(frame.expr).type;
    const TypeRef failure = result_part(info(operand).type, 1);
    const BlockId on_ok = builder_.new_block(span);
    const BlockId on_err = builder_.new_block(span);
    builder_.terminate(builder_.case_test({.place = result, .name = "ok"}, on_ok, on_err), span);
    // The value is numbered first, and begun on its own edge: the error leaves without it.
    std::optional<TempId> value;
    if (analysis_.get().types.get(success).kind != TypeKind::void_type) {
        value = builder_.temp(success, span, TempKind::value,
                              modes_.copyness(success) != Copyness::yes);
    }

    builder_.switch_to(on_err);
    // The error is of this edge alone, which leaves: it is no item of the statement on the other.
    const bool owned = modes_.copyness(failure) != Copyness::yes;
    const TempId error = builder_.temp(failure, span, TempKind::value, owned);
    if (owned) {
        builder_.begin(error, span);
    }
    const Access taken =
        access_at(Site::transfer, modes_.copyness(failure), modes_.holds_view(failure));
    builder_.emit(Read{.result = error, .access = taken, .place = payload_of(result, "err")}, span);
    // Through a `from` case the function's error is the case that holds this one (ADR 0044). It is
    // of this edge alone, as the error is.
    const std::optional<Target>& wrapping = tables().targets[frame.expr.index];
    std::optional<TempId> wrapped;
    bool wrapped_owned = false;
    if (wrapping && graph_.result) {
        const TypeRef whole = result_part(graph_.locals[graph_.result->index].type, 1);
        wrapped_owned = modes_.copyness(whole) != Copyness::yes;
        wrapped = builder_.temp(whole, span, TempKind::value, wrapped_owned);
        if (wrapped_owned) {
            builder_.begin(*wrapped, span);
        }
        builder_.emit(Aggregate{.result = *wrapped,
                                .kind = AggregateKind::enum_case,
                                .symbol = wrapping->symbol,
                                .parts = {Part{.value = error, .name = {}}}},
                      span);
    }
    if (graph_.kind == GraphKind::test) {
        builder_.emit(FailTest{.error = error}, span);
    } else if (graph_.result) {
        builder_.emit(
            Init{.local = *graph_.result, .value = wrapped.value_or(error), .wrap = Wrap::err},
            span);
    }
    // A function with no $ret cannot take the error. The checker lets ? stand in one only where the
    // operand is open, so the edge just leaves.
    builder_.exit(span);
    if (wrapped_owned) {
        builder_.end(*wrapped, span);  // pops it, and emits nothing
    }
    if (owned) {
        builder_.end(error, span);  // likewise
    }

    builder_.switch_to(on_ok);
    if (!value) {
        leave(frame, {});
        return;
    }
    if (graph_.temps[value->index].owned) {
        builder_.begin_owned(*value, span);
    }
    const Access moved =
        access_at(Site::transfer, modes_.copyness(success), modes_.holds_view(success));
    builder_.emit(Read{.result = *value, .access = moved, .place = payload_of(result, "ok")}, span);
    leave(frame, *value);
}

// ----- catch -----

void Lowerer::expression(const ExprFrame& frame, const CatchExpr& node) {
    if (frame.step == 0) {
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        work_.emplace_back(handled(node.lhs));
        return;
    }
    start_handler(frame, node);
}

// The success edge first, then the handler on the error edge.
void Lowerer::start_handler(const ExprFrame& frame, const CatchExpr& node) {
    const Span span = span_of(frame.expr);
    const Place result = tested(pop(), node.lhs);
    const TypeRef success = info(frame.expr).type;
    CatchFrame next{.expr = frame.expr, .site = frame.site};
    if (analysis_.get().types.get(success).kind != TypeKind::void_type) {
        next.result =
            builder_.local({.kind = LocalKind::join, .name = {}, .type = success, .span = span});
        builder_.begin_join(*next.result, span);
    }
    builder_.open_region();
    const BlockId on_ok = builder_.new_block(span);
    const BlockId on_err = builder_.new_block(span_of(node.handler));
    next.join = builder_.new_block(span);
    builder_.terminate(builder_.case_test({.place = result, .name = "ok"}, on_ok, on_err), span);

    builder_.switch_to(on_ok);
    if (next.result) {
        const std::optional<TempId> value =
            take(payload_of(result, "ok"), success, Site::transfer, span);
        builder_.emit(Init{.local = *next.result, .value = value}, span);
    }
    builder_.terminate(Jump{.target = next.join}, span);

    builder_.switch_to(on_err);
    if (node.capture) {
        next.capture = bind(frame.expr, tables().bindings.at(frame.expr),
                            tree().span(*node.capture), payload_of(result, "err"), false);
    }
    const std::optional<Site> site =
        next.result ? std::optional{Site::transfer} : std::optional<Site>{};
    work_.emplace_back(next);
    work_.emplace_back(ExprFrame{.expr = node.handler, .site = site});
}

// A handler that returned or threw does not join.
void Lowerer::step(const CatchFrame& frame) {
    const Value value = pop();
    const Span closing = end_of(span_of(std::get<CatchExpr>(tree().expr(frame.expr).data).handler));
    const auto* temp = std::get_if<TempId>(&value);
    if (builder_.current() && frame.result && temp != nullptr) {
        builder_.emit(Init{.local = *frame.result, .value = *temp}, closing);
    }
    if (frame.capture) {
        builder_.end(*frame.capture, closing);
    }
    if (builder_.current()) {
        builder_.terminate(Jump{.target = frame.join}, closing);
    }
    builder_.switch_to(frame.join);
    builder_.close_region();
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          frame.result ? Value{Place{.root = *frame.result, .projections = {}}} : Value{});
}

}  // namespace nex::analysis::flow::detail
