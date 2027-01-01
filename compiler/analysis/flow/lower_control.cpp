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
            ++state_.graph.work.nodes;
            fork(frame, *binary);
        } else if (frame.step == 1) {
            state_.builder.switch_to(frame.rest);
            state_.work.emplace_back(CondFrame{.expr = frame.expr,
                                               .on_true = frame.on_true,
                                               .on_false = frame.on_false,
                                               .step = 2});
            state_.work.emplace_back(CondFrame{
                .expr = binary->rhs, .on_true = frame.on_true, .on_false = frame.on_false});
        } else {
            state_.builder.close_region();
        }
        return;
    }
    if (const auto* paren = std::get_if<Paren>(&data)) {
        ++state_.graph.work.nodes;
        state_.work.emplace_back(
            CondFrame{.expr = paren->inner, .on_true = frame.on_true, .on_false = frame.on_false});
        return;
    }
    if (const auto* unary = std::get_if<Unary>(&data);
        unary != nullptr && unary->op == UnaryOp::logical_not) {
        ++state_.graph.work.nodes;
        state_.work.emplace_back(CondFrame{
            .expr = unary->operand, .on_true = frame.on_false, .on_false = frame.on_true});
        return;
    }
    // Anything else is a value, which is branched on. Its own frame counts it.
    if (frame.step == 0) {
        state_.work.emplace_back(CondFrame{
            .expr = frame.expr, .on_true = frame.on_true, .on_false = frame.on_false, .step = 1});
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = Site::read});
        return;
    }
    const TempId condition = needed(pop_temp(), frame.expr);
    branch_on(condition, frame.on_true, frame.on_false, span_of(frame.expr));
}

// The fork rejoins, so what the statement makes from here on is begun before it: the region opens
// ahead of the left operand, which may fork itself.
void Lowerer::fork(const CondFrame& frame, const Binary& binary) {
    state_.builder.open_region();
    const BlockId rest = state_.builder.new_block(span_of(binary.rhs));
    const bool both = binary.op == BinaryOp::logical_and;
    state_.work.emplace_back(CondFrame{.expr = frame.expr,
                                       .on_true = frame.on_true,
                                       .on_false = frame.on_false,
                                       .step = 1,
                                       .rest = rest});
    state_.work.emplace_back(CondFrame{.expr = binary.lhs,
                                       .on_true = both ? rest : frame.on_true,
                                       .on_false = both ? frame.on_false : rest});
}

void Lowerer::branch_on(TempId condition, BlockId on_true, BlockId on_false, Span span) {
    state_.builder.terminate(
        Branch{.condition = condition, .on_true = on_true, .on_false = on_false}, span);
}

// The join local is begun before the branches that write it.
void Lowerer::fork_value(const ExprFrame& frame, const Binary& binary) {
    const Span span = span_of(frame.expr);
    const LocalId join = state_.builder.local(
        {.kind = LocalKind::join, .name = {}, .type = info(frame.expr).type, .span = span});
    state_.builder.begin_join(join, span);
    const BlockId on_true = state_.builder.new_block(span);
    const BlockId on_false = state_.builder.new_block(span);
    const BlockId joined = state_.builder.new_block(span);
    state_.work.emplace_back(JoinFrame{.expr = frame.expr,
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
        state_.builder.switch_to(value ? frame.on_true : frame.on_false);
        const TempId made = constant(value, type, span);
        state_.builder.emit(Init{.local = frame.join, .value = made}, span);
        state_.builder.terminate(Jump{.target = frame.joined}, span);
    }
    state_.builder.switch_to(frame.joined);
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          Place{.root = frame.join, .projections = {}});
}

// ----- if -----

void Lowerer::statement(const StmtFrame& frame, const If& branch) {
    state_.builder.begin_statement();
    const BlockId then_block =
        state_.builder.new_block(tree().span(tree().stmt(branch.then_block).span));
    std::optional<BlockId> else_block;
    if (branch.else_branch) {
        else_block = state_.builder.new_block(tree().span(tree().stmt(*branch.else_branch).span));
    }
    const BlockId join = state_.builder.new_block(tree().span(tree().stmt(frame.stmt).span));
    state_.work.emplace_back(IfFrame{
        .stmt = frame.stmt, .then_block = then_block, .else_block = else_block, .join = join});
    state_.work.emplace_back(CondFrame{
        .expr = branch.condition, .on_true = then_block, .on_false = else_block.value_or(join)});
}

// The condition is done at step 0, the then block at step 1 and the else branch at step 2. What the
// condition made ends after the whole statement.
void Lowerer::step(const IfFrame& frame) {
    const auto& node = std::get<If>(tree().stmt(frame.stmt).data);
    const auto enter = [this, &frame](BlockId block, StmtId body, std::uint32_t next) {
        state_.builder.switch_to(block);
        IfFrame after = frame;
        after.step = next;
        state_.work.emplace_back(after);
        state_.work.emplace_back(StmtFrame{.stmt = body});
    };
    if (frame.step == 0) {
        enter(frame.then_block, node.then_block, 1);
        return;
    }
    const StmtId done = frame.step == 1 ? node.then_block : given(node.else_branch);
    if (state_.builder.current()) {
        state_.builder.terminate(Jump{.target = frame.join},
                                 end_of(tree().span(tree().stmt(done).span)));
    }
    if (frame.step == 1 && node.else_branch) {
        enter(given(frame.else_block), *node.else_branch, 2);
        return;
    }
    state_.builder.switch_to(frame.join);
    state_.builder.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

// ----- for -----

// a, then b.
void Lowerer::statement(const StmtFrame& frame, const For& loop) {
    state_.builder.begin_statement();
    state_.work.emplace_back(ForFrame{.stmt = frame.stmt});
    state_.work.emplace_back(ExprFrame{.expr = loop.to, .site = Site::read});
    state_.work.emplace_back(ExprFrame{.expr = loop.from, .site = Site::read});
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
        state_.builder.local({.kind = LocalKind::counter, .name = {}, .type = type, .span = span});
    state_.builder.emit(Init{.local = after.counter, .value = lower}, span);
    after.head = state_.builder.new_block(span);
    const BlockId body = state_.builder.new_block(tree().span(tree().stmt(loop.body).span));
    after.exit = state_.builder.new_block(span);
    state_.builder.terminate(Jump{.target = after.head}, span);

    state_.builder.switch_to(after.head);
    const TempId count =
        given(take(Place{.root = after.counter, .projections = {}}, type, Site::read, span));
    const TempId below = temporary(boolean_, span);
    state_.builder.emit(
        BinaryInstr{.result = below, .op = BinaryOp::less, .lhs = count, .rhs = upper}, span);
    branch_on(below, body, after.exit, span);

    state_.builder.switch_to(body);
    if (!loop.wildcard) {
        const Span name = tree().span(loop.binding);
        const LocalId local = state_.builder.local(
            {.kind = LocalKind::binding, .name = spelled(name), .type = type, .span = name});
        state_.builder.begin(local, name);
        state_.builder.emit(Init{.local = local,
                                 .value = take(Place{.root = after.counter, .projections = {}},
                                               type, Site::read, name)},
                            name);
        keep_local(given(queries_.declared(state_.module, names::SymbolKind::local, frame.stmt)),
                   local);
        after.binding = local;
    }
    state_.work.emplace_back(after);
    state_.work.emplace_back(StmtFrame{.stmt = loop.body});
}

// The body is done: the binding ends, and the counter goes up by one.
void Lowerer::finish_loop(const ForFrame& frame) {
    const auto& loop = std::get<For>(tree().stmt(frame.stmt).data);
    const Span closing = end_of(tree().span(tree().stmt(loop.body).span));
    if (frame.binding) {
        state_.builder.end(*frame.binding, closing);
    }
    if (state_.builder.current()) {
        // What a step makes ends in it, as the next one makes it again.
        state_.builder.begin_statement();
        const TypeRef type = state_.graph.locals[frame.counter.index].type;
        const TempId count =
            given(take(Place{.root = frame.counter, .projections = {}}, type, Site::read, closing));
        const TempId one = constant(std::uint64_t{1}, type, closing);
        const TempId next = temporary(type, closing);
        state_.builder.emit(
            BinaryInstr{.result = next, .op = BinaryOp::add, .lhs = count, .rhs = one}, closing);
        state_.builder.emit(
            Store{.place = {.root = frame.counter, .projections = {}}, .value = next}, closing);
        state_.builder.end_statement(closing);
        state_.builder.terminate(Jump{.target = frame.head}, closing);
    }
    state_.builder.switch_to(frame.exit);
    state_.builder.end_statement(tree().span(tree().stmt(frame.stmt).span));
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
        state_.graph.locals[local->index].kind == LocalKind::join) {
        return place;
    }
    return {.root = given(take(place, info(operand).type, Site::read, value_span(operand))),
            .projections = {}};
}

// The place is borrowed even where the value is Copy or a temporary: what may be changed is asked
// of the loan (mutability.cpp).
Place Lowerer::matched_to_edit(const Value& value, ExprId operand) {
    const auto* place = std::get_if<Place>(&value);
    Place from = place != nullptr
                     ? *place
                     : Place{.root = needed(temp_of(value), operand), .projections = {}};
    const Span span = value_span(operand);
    const TempId lent = temporary(info(operand).type, span, TempKind::loan);
    state_.builder.emit(Read{.result = lent,
                             .access = Access::borrow_edit,
                             .matched = true,
                             .place = std::move(from)},
                        span);
    return {.root = lent, .projections = {}};
}

LocalId Lowerer::bind(names::SymbolSite site, TypeRef type, Span name, const Place& place,
                      bool pattern) {
    const LocalId local = begin_binding(site, type, name);
    state_.builder.emit(
        Init{.local = local, .value = take(place, type, Site::transfer, name, pattern)}, name);
    return local;
}

LocalId Lowerer::lend(names::SymbolSite site, TypeRef type, Span name, const Place& payload,
                      AccessMode mode) {
    const LocalId local = begin_binding(site, type, name, mode);
    const Access access = mode == AccessMode::edit ? Access::borrow_edit : Access::borrow_read;
    state_.builder.emit(Init{.local = local, .value = read(access, payload, type, name, true)},
                        name);
    return local;
}

LocalId Lowerer::begin_binding(names::SymbolSite site, TypeRef type, Span name,
                               std::optional<AccessMode> lent) {
    const LocalId local = state_.builder.local({.kind = lent ? LocalKind::lent : LocalKind::binding,
                                                .name = spelled(name),
                                                .type = type,
                                                .span = name,
                                                .mode = lent});
    state_.builder.begin(local, name);
    keep_local(given(queries_.declared(state_.module, names::SymbolKind::local, site)), local);
    return local;
}

TypeRef Lowerer::result_part(TypeRef type, std::size_t at) const {
    const TypeTable& types = analysis_.get().types;
    return types.get(type).kind == TypeKind::result ? types.argument(type, at) : handed_off_;
}

// A block where an expression stands has no value.
void Lowerer::expression(const ExprFrame& frame, const BlockExpr& block) {
    if (frame.step == 0) {
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        state_.work.emplace_back(StmtFrame{.stmt = block.block});
        return;
    }
    leave(frame, {});
}

// ----- match -----

// The scrutinee, then the local that the arms write, then the region that rejoins them.
void Lowerer::expression(const ExprFrame& frame, const Match& match) {
    if (frame.step == 0) {
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        const Site use = match.mode == AccessMode::edit ? Site::edit : Site::read;
        state_.work.emplace_back(
            ExprFrame{.expr = match.scrutinee, .site = std::nullopt, .use = use});
        return;
    }
    const Span span = span_of(frame.expr);
    Value value = pop();
    // `match take` transfers a place into a value of its own (ADR 0056, rows 6 to 10). What a
    // hidden local holds is one already.
    if (const auto* place = std::get_if<Place>(&value);
        match.mode == AccessMode::take && place != nullptr) {
        const auto* local = std::get_if<LocalId>(&place->root);
        if (local == nullptr || !place->projections.empty() ||
            state_.graph.locals[local->index].kind != LocalKind::join) {
            value = given(take(value, info(match.scrutinee).type, Site::transfer,
                               value_span(match.scrutinee)));
        }
    }
    Place scrutinee = match.mode == AccessMode::edit ? matched_to_edit(value, match.scrutinee)
                                                     : tested(value, match.scrutinee);
    // An owned temporary moves into a local, so that an arm that binds the whole value does not
    // consume what the other arms read.
    if (const auto* temp = std::get_if<TempId>(&scrutinee.root);
        temp != nullptr && state_.graph.temps[temp->index].owned) {
        const Temp held = state_.graph.temps[temp->index];
        const LocalId local = state_.builder.local(
            {.kind = LocalKind::scrutinee, .name = {}, .type = held.type, .span = held.span});
        state_.builder.begin_join(local, held.span);
        state_.builder.emit(Init{.local = local, .value = *temp}, held.span);
        scrutinee = {.root = local, .projections = {}};
    }
    // An arm owns what it takes of a value that a hidden local holds and that is not Copy.
    const auto* hidden = std::get_if<LocalId>(&scrutinee.root);
    const bool unpacks = hidden != nullptr && scrutinee.projections.empty() &&
                         (state_.graph.locals[hidden->index].kind == LocalKind::scrutinee ||
                          state_.graph.locals[hidden->index].kind == LocalKind::join) &&
                         modes_.copyness(state_.graph.locals[hidden->index].type) != Copyness::yes;
    std::optional<LocalId> result;
    const TypeRef type = info(frame.expr).type;
    if (analysis_.get().types.get(type).kind != TypeKind::void_type) {
        result =
            state_.builder.local({.kind = LocalKind::join, .name = {}, .type = type, .span = span});
        state_.builder.begin_join(*result, span);
    }
    state_.builder.open_region();
    const BlockId fork = given(state_.builder.current());
    state_.work.emplace_back(MatchFrame{.expr = frame.expr,
                                        .site = frame.site,
                                        .scrutinee = std::move(scrutinee),
                                        .fork = fork,
                                        .join = state_.builder.new_block(span),
                                        .result = result,
                                        .tests = fork,
                                        .bindings = {},
                                        .unpacks = unpacks});
}

void Lowerer::step(MatchFrame& frame) {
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
void Lowerer::start_arm(MatchFrame& frame, const Arm& arm) {
    frame.step = 1;
    std::optional<BlockId> on_other;
    if (!frame.tests ||
        analysis_.get().unreached_arms.contains({state_.module.index, arm.body.index})) {
        state_.builder.switch_to(state_.builder.new_block(span_of(arm.body)));
    } else {
        state_.builder.switch_to(*frame.tests);
        const PatternNode& pattern = tree().pattern(arm.pattern);
        const Span at = tree().span(pattern.span);
        if (std::holds_alternative<CasePattern>(pattern.data)) {
            on_other = state_.builder.new_block(at);
            frame.tests = on_other;
        } else {
            // Nothing begins in the block where the region branched.
            if (frame.tests == frame.fork) {
                const BlockId body = state_.builder.new_block(at);
                state_.builder.terminate(Jump{.target = body}, at);
                state_.builder.switch_to(body);
            }
            frame.tests.reset();
        }
    }
    state_.unpacking = frame.unpacks;
    PatternFrame whole{.pattern = arm.pattern, .place = frame.scrutinee, .on_other = on_other};
    state_.work.emplace_back(std::move(frame));
    state_.work.emplace_back(std::move(whole));
}

// The tests of a pattern, the outer before the inner ones, each on the edge that passed the one
// before. What it binds is noted, to be begun once all of them have passed.
void Lowerer::step(const PatternFrame& frame) {
    ++state_.graph.work.nodes;
    const PatternNode& pattern = tree().pattern(frame.pattern);
    if (std::holds_alternative<BindingPattern>(pattern.data) ||
        (state_.unpacking && std::holds_alternative<WildcardPattern>(pattern.data))) {
        state_.bound.push_back(frame);
        return;
    }
    const auto* named = std::get_if<CasePattern>(&pattern.data);
    if (named == nullptr) {
        return;
    }
    // A built-in case, and one that the tables leave open, is known by its name alone.
    const std::optional<Target>& target = tables().patterns[frame.pattern.index];
    const std::optional<names::SymbolId> symbol = target ? target->symbol : std::nullopt;
    const std::string_view name = spelled(tree().list(named->path.segments).back());
    if (frame.on_other) {
        const Span at = tree().span(pattern.span);
        const BlockId on_match = state_.builder.new_block(at);
        state_.builder.terminate(
            state_.builder.case_test({.place = frame.place, .symbol = symbol, .name = name},
                                     on_match, *frame.on_other),
            at);
        state_.builder.switch_to(on_match);
    }
    const auto payload = tree().list(named->payload);
    for (std::size_t index = payload.size(); index-- > 0;) {
        state_.work.emplace_back(PatternFrame{.pattern = payload[index],
                                              .place = payload_of(frame.place, name, symbol, index),
                                              .on_other = frame.on_other});
    }
}

// An arm of a match that has a value transfers its own into the join local.
void Lowerer::lower_arm(MatchFrame& frame, const Arm& arm) {
    frame.step = 2;
    frame.bindings.clear();
    if (frame.unpacks) {
        unpack_arm(frame, arm);
    } else {
        const bool edits = std::get<Match>(tree().expr(frame.expr).data).mode == AccessMode::edit;
        const AccessMode mode = edits ? AccessMode::edit : AccessMode::read;
        for (const PatternFrame& bound : state_.bound) {
            const Span name =
                tree().span(std::get<BindingPattern>(tree().pattern(bound.pattern).data).name);
            const TypeRef type = tables().bindings.at(bound.pattern);
            // A binding of the whole value is not lent it, but moves it (ADR 0056, row 11).
            const bool lends =
                !bound.place.projections.empty() && modes_.copyness(type) == Copyness::no;
            frame.bindings.push_back(lends ? lend(bound.pattern, type, name, bound.place, mode)
                                           : bind(bound.pattern, type, name, bound.place, true));
        }
    }
    state_.bound.clear();
    const ExprFrame body{
        .expr = arm.body,
        .site = frame.result ? std::optional{Site::transfer} : std::nullopt,
    };
    state_.work.emplace_back(std::move(frame));
    state_.work.emplace_back(body);
}

// The bindings begin, and one instruction then takes the value apart: it moves each payload that a
// binding names, and cleans each that has none (ADR 0056, rows 18, 19 and 25). Nothing of the
// program runs between the tests of the arm and it.
void Lowerer::unpack_arm(MatchFrame& frame, const Arm& arm) {
    Unpack unpack{.source = std::get<LocalId>(frame.scrutinee.root), .parts = {}};
    unpack.parts.reserve(state_.bound.size());
    for (PatternFrame& bound : state_.bound) {
        Unpacked part{.path = std::move(bound.place.projections)};
        if (const auto* binding =
                std::get_if<BindingPattern>(&tree().pattern(bound.pattern).data)) {
            const LocalId local = begin_binding(bound.pattern, tables().bindings.at(bound.pattern),
                                                tree().span(binding->name));
            part.binding = local;
            frame.bindings.push_back(local);
        }
        unpack.parts.push_back(std::move(part));
    }
    state_.builder.emit(std::move(unpack), tree().span(tree().pattern(arm.pattern).span));
}

void Lowerer::finish_arm(MatchFrame& frame, const Arm& arm) {
    const Value value = pop();
    const Span closing = end_of(span_of(arm.body));
    const auto* temp = std::get_if<TempId>(&value);
    if (state_.builder.current() && frame.result && temp != nullptr) {
        state_.builder.emit(Init{.local = *frame.result, .value = *temp}, closing);
    }
    for (const LocalId binding : frame.bindings | std::views::reverse) {
        state_.builder.end(binding, closing);
    }
    if (state_.builder.current()) {
        state_.builder.terminate(Jump{.target = frame.join}, closing);
    }
    ++frame.arm;
    frame.step = 0;
    state_.work.emplace_back(std::move(frame));
}

// What passes the last test has no arm. Where no arm leads to the join, nothing does.
void Lowerer::close_match(const MatchFrame& frame) {
    if (frame.tests) {
        state_.builder.switch_to(*frame.tests);
        state_.builder.terminate(Unreachable{}, span_of(frame.expr));
    }
    state_.builder.switch_to(frame.join);
    state_.builder.close_region();
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          frame.result ? Value{Place{.root = *frame.result, .projections = {}}} : Value{});
}

// ----- ? -----

void Lowerer::expression(const ExprFrame& frame, const Propagate& propagate) {
    if (frame.step == 0) {
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        state_.work.emplace_back(handled(propagate.operand));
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
    const BlockId on_ok = state_.builder.new_block(span);
    const BlockId on_err = state_.builder.new_block(span);
    state_.builder.terminate(
        state_.builder.case_test({.place = result, .name = "ok"}, on_ok, on_err), span);
    // The value is numbered first, and begun on its own edge: the error leaves without it.
    std::optional<TempId> value;
    if (analysis_.get().types.get(success).kind != TypeKind::void_type) {
        value = state_.builder.temp(success, span, TempKind::value,
                                    modes_.copyness(success) != Copyness::yes);
    }

    state_.builder.switch_to(on_err);
    // The error is of this edge alone, which leaves: it is no item of the statement on the other.
    const bool owned = modes_.copyness(failure) != Copyness::yes;
    const TempId error = state_.builder.temp(failure, span, TempKind::value, owned);
    if (owned) {
        state_.builder.begin(error, span);
    }
    const Access taken =
        access_at(Site::transfer, modes_.copyness(failure), modes_.holds_view(failure));
    state_.builder.emit(Read{.result = error, .access = taken, .place = payload_of(result, "err")},
                        span);
    // Through a `from` case the function's error is the case that holds this one (ADR 0044). It is
    // of this edge alone, as the error is.
    const std::optional<Target>& wrapping = tables().targets[frame.expr.index];
    std::optional<TempId> wrapped;
    bool wrapped_owned = false;
    if (wrapping && state_.graph.result) {
        const TypeRef whole = result_part(state_.graph.locals[state_.graph.result->index].type, 1);
        wrapped_owned = modes_.copyness(whole) != Copyness::yes;
        wrapped = state_.builder.temp(whole, span, TempKind::value, wrapped_owned);
        if (wrapped_owned) {
            state_.builder.begin(*wrapped, span);
        }
        state_.builder.emit(Aggregate{.result = *wrapped,
                                      .kind = AggregateKind::enum_case,
                                      .symbol = wrapping->symbol,
                                      .parts = {Part{.value = error, .name = {}}}},
                            span);
    }
    if (state_.graph.kind == GraphKind::test) {
        state_.builder.emit(FailTest{.error = error}, span);
    } else if (state_.graph.result) {
        state_.builder.emit(Init{.local = *state_.graph.result,
                                 .value = wrapped.value_or(error),
                                 .wrap = Wrap::err},
                            span);
    }
    // A function with no $ret cannot take the error. The checker lets ? stand in one only where the
    // operand is open, so the edge just leaves.
    state_.builder.exit(span);
    if (wrapped_owned) {
        state_.builder.end(*wrapped, span);  // pops it, and emits nothing
    }
    if (owned) {
        state_.builder.end(error, span);  // likewise
    }

    state_.builder.switch_to(on_ok);
    if (!value) {
        leave(frame, {});
        return;
    }
    if (state_.graph.temps[value->index].owned) {
        state_.builder.begin_owned(*value, span);
    }
    const Access moved =
        access_at(Site::transfer, modes_.copyness(success), modes_.holds_view(success));
    state_.builder.emit(Read{.result = *value, .access = moved, .place = payload_of(result, "ok")},
                        span);
    leave(frame, *value);
}

// ----- catch -----

void Lowerer::expression(const ExprFrame& frame, const CatchExpr& node) {
    if (frame.step == 0) {
        state_.work.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        state_.work.emplace_back(handled(node.lhs));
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
        next.result = state_.builder.local(
            {.kind = LocalKind::join, .name = {}, .type = success, .span = span});
        state_.builder.begin_join(*next.result, span);
    }
    state_.builder.open_region();
    const BlockId on_ok = state_.builder.new_block(span);
    const BlockId on_err = state_.builder.new_block(span_of(node.handler));
    next.join = state_.builder.new_block(span);
    state_.builder.terminate(
        state_.builder.case_test({.place = result, .name = "ok"}, on_ok, on_err), span);

    state_.builder.switch_to(on_ok);
    if (next.result) {
        const std::optional<TempId> value =
            take(payload_of(result, "ok"), success, Site::transfer, span);
        state_.builder.emit(Init{.local = *next.result, .value = value}, span);
    }
    state_.builder.terminate(Jump{.target = next.join}, span);

    state_.builder.switch_to(on_err);
    if (node.capture) {
        next.capture = bind(frame.expr, tables().bindings.at(frame.expr),
                            tree().span(*node.capture), payload_of(result, "err"), false);
    }
    const std::optional<Site> site =
        next.result ? std::optional{Site::transfer} : std::optional<Site>{};
    state_.work.emplace_back(next);
    state_.work.emplace_back(ExprFrame{.expr = node.handler, .site = site});
}

// A handler that returned or threw does not join.
void Lowerer::step(const CatchFrame& frame) {
    const Value value = pop();
    const Span closing = end_of(span_of(std::get<CatchExpr>(tree().expr(frame.expr).data).handler));
    const auto* temp = std::get_if<TempId>(&value);
    if (state_.builder.current() && frame.result && temp != nullptr) {
        state_.builder.emit(Init{.local = *frame.result, .value = *temp}, closing);
    }
    if (frame.capture) {
        state_.builder.end(*frame.capture, closing);
    }
    if (state_.builder.current()) {
        state_.builder.terminate(Jump{.target = frame.join}, closing);
    }
    state_.builder.switch_to(frame.join);
    state_.builder.close_region();
    leave(ExprFrame{.expr = frame.expr, .site = frame.site},
          frame.result ? Value{Place{.root = *frame.result, .projections = {}}} : Value{});
}

}  // namespace nex::analysis::flow::detail
