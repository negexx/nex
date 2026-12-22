// throws, ?, throw, catch and the return forms (slice 5 spec, Results, throw and return; R9), and
// whether a block can complete. Which of these a body takes is in Body. ?, throw and return report
// nothing in the initializer of a constant: what is not constant there is the mistake.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// How a statement completes, by the statements that it holds.
enum class Ending : std::uint8_t { always, never, if_all, if_any };

// The value that a statement takes as it is, so that a match there is run with the statement.
[[nodiscard]] std::optional<ExprId> value_of(const StmtData& data) noexcept {
    if (const auto* statement = std::get_if<ExprStmt>(&data)) {
        return statement->expr;
    }
    if (const auto* discard = std::get_if<Discard>(&data)) {
        return discard->expr;
    }
    if (const auto* binding = std::get_if<Binding>(&data)) {
        return binding->init;
    }
    if (const auto* constant = std::get_if<ConstStmt>(&data)) {
        return constant->init;
    }
    if (const auto* assignment = std::get_if<Assignment>(&data)) {
        return assignment->value;
    }
    return std::nullopt;
}

// A match and a catch pass a place on from their arms and from the handler: appends those, and is
// false for any other expression. An arm or a handler that is a block is appended too, and is no
// place.
[[nodiscard]] bool push_passed(const SyntaxTree& syntax, ExprId expr, std::vector<ExprId>& into) {
    const ExprData& data = syntax.expr(expr).data;
    if (const auto* match = std::get_if<Match>(&data)) {
        for (const Arm arm : syntax.list(match->arms)) {
            into.push_back(arm.body);
        }
        return true;
    }
    if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        into.push_back(caught->handler);
        return true;
    }
    return false;
}

// A match completes when one of its arms that a value reaches does: a block when its statements do,
// another match when one of its arms does, and any other expression always. Appends the blocks of
// those arms to parts.
[[nodiscard]] Ending match_ending(const SyntaxTree& syntax, const Context& context,
                                  names::ModuleId module, ExprId expr, std::vector<StmtId>& parts) {
    std::vector<ExprId> stack{expr};
    while (!stack.empty()) {
        const ExprData& data = syntax.expr(stack.back()).data;
        stack.pop_back();
        if (const auto* paren = std::get_if<Paren>(&data)) {
            stack.push_back(paren->inner);
        } else if (const auto* match = std::get_if<Match>(&data)) {
            for (const Arm arm : syntax.list(match->arms)) {
                if (!context.unreached_arms.contains({module.index, arm.body.index})) {
                    stack.push_back(arm.body);
                }
            }
        } else if (const auto* block = std::get_if<BlockExpr>(&data)) {
            parts.push_back(block->block);
        } else {
            return Ending::always;
        }
    }
    return Ending::if_any;
}

// Appends to parts the statements that decide how this one completes.
[[nodiscard]] Ending ending_of(const SyntaxTree& syntax, const Context& context,
                               names::ModuleId module, StmtId at, std::vector<StmtId>& parts) {
    const StmtData& data = syntax.stmt(at).data;
    if (std::holds_alternative<Return>(data) || std::holds_alternative<Throw>(data)) {
        return Ending::never;
    }
    if (const auto* block = std::get_if<BlockStmt>(&data)) {
        const auto statements = syntax.list(block->statements);
        parts.insert(parts.end(), statements.begin(), statements.end());
        return Ending::if_all;
    }
    if (const auto* branch = std::get_if<If>(&data); branch != nullptr && branch->else_branch) {
        parts.push_back(branch->then_block);
        parts.push_back(*branch->else_branch);
        return Ending::if_any;
    }
    // A match ends a path where every arm does. One inside a larger expression is not looked for:
    // such a match has no value, which no operator or parameter of a concrete type takes.
    if (const std::optional<ExprId> value = value_of(data)) {
        return match_ending(syntax, context, module, *value, parts);
    }
    return Ending::always;
}

}  // namespace

bool Walker::completes_normally(names::ModuleId module, StmtId block) {
    const SyntaxTree& syntax_tree = tree(context_, module);
    std::vector<std::optional<bool>>& known = completes_[module.index];
    std::vector<StmtId> stack{block};
    std::vector<StmtId> parts;
    while (!stack.empty()) {
        const StmtId at = stack.back();
        if (known[at.index]) {
            stack.pop_back();
            continue;
        }
        parts.clear();
        const Ending ending = ending_of(syntax_tree, context_, module, at, parts);
        bool waits = false;
        for (const StmtId part : parts) {
            if (!known[part.index]) {
                stack.push_back(part);
                waits = true;
            }
        }
        if (waits) {
            continue;
        }
        const auto completes = [&known](StmtId part) { return known[part.index].value_or(true); };
        switch (ending) {
            case Ending::always:
                known[at.index] = true;
                break;
            case Ending::never:
                known[at.index] = false;
                break;
            case Ending::if_all:
                known[at.index] = std::ranges::all_of(parts, completes);
                break;
            case Ending::if_any:
                known[at.index] = std::ranges::any_of(parts, completes);
                break;
        }
        stack.pop_back();
    }
    return known[block.index].value_or(true);
}

// ----- What is written -----

bool Walker::writes_case(names::ModuleId module, ExprId named) const {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    const ExprData& data = syntax_tree.expr(named).data;
    if (std::holds_alternative<ContextCase>(data)) {
        return true;
    }
    const auto* path = std::get_if<PathExpr>(&data);
    if (path == nullptr) {
        return false;
    }
    const Span last = syntax_tree.list(path->path.segments).back();
    const auto use = names::use_at(context.resolution.get().modules[module.index], last.begin);
    if (!use) {
        return false;
    }
    if (const auto* found = std::get_if<names::Resolved>(&use->outcome)) {
        return names::symbol(context.resolution, found->symbol).kind == SymbolKind::enum_case;
    }
    // A case that an enum does not have, which name resolution leaves alone under a throw.
    const auto* deferred = std::get_if<names::Deferred>(&use->outcome);
    return deferred != nullptr && deferred->reason == names::DeferReason::later_rule;
}

bool Walker::calls_function(names::ModuleId module, ExprId expr) const {
    const SyntaxTree& syntax_tree = tree(context_, module);
    while (const auto* paren = std::get_if<Paren>(&syntax_tree.expr(expr).data)) {
        expr = paren->inner;
    }
    const auto* call = std::get_if<Call>(&syntax_tree.expr(expr).data);
    if (call == nullptr) {
        return false;
    }
    ExprId callee = call->callee;
    while (const auto* paren = std::get_if<Paren>(&syntax_tree.expr(callee).data)) {
        callee = paren->inner;
    }
    return !writes_case(module, callee);
}

// A generic call takes what its arguments do not fix from the result that is expected of it. A
// case is not asked for a Result: its type arguments come from what is written.
std::optional<TypeRef> Walker::asked_of_result(ExprId operand, std::optional<TypeRef> success,
                                               TypeRef failure) {
    if (!success || is_open(*success) || !calls_function(body_.module, operand)) {
        return std::nullopt;
    }
    const TypeKind kind = kind_of(*success);
    // Inside a generic use, what is not solved yet is still asked for: the call then waits for it.
    const bool waits = kind == TypeKind::handed_off && !inferences_.empty();
    if ((is_unknown(kind) && !waits) || kind == TypeKind::untyped_integer ||
        kind == TypeKind::untyped_float) {
        return std::nullopt;
    }
    Context& context = context_;
    // result_type would give error for a failure that is not known.
    return context.result.types.intern(
        TypeData{.kind = TypeKind::result,
                 .arguments = context.result.types.list(std::array{*success, failure}),
                 .length = {},
                 .symbol = {}});
}

// ----- ? -----

void Walker::expression(const ExprWork& work, const Propagate& propagate) {
    if (work.step == 0) {
        const TypeRef failure =
            body_.propagated ? *body_.propagated : of(TypeKind::handed_off);  // a test takes any
        resume(work);
        push(propagate.operand, asked_of_result(propagate.operand, work.expected, failure));
        return;
    }
    set_type(work.expr, propagated_type(work.expr, propagate.operand));
}

// The success of the operand. NX0502 is reported at the ?, which ends the expression.
TypeRef Walker::propagated_type(ExprId expr, ExprId operand) {
    const TypeRef type = type_of(operand);
    const TypeKind kind = kind_of(type);
    if (is_unknown(kind)) {
        return type;
    }
    const Span whole = span_of(expr);
    const Span mark{.file = whole.file, .begin = whole.end - 1, .end = whole.end};
    const bool reports = body_.kind != BodyKind::constant;
    if (kind != TypeKind::result) {
        if (reports) {
            report(kBadPropagate, mark, std::format("`?` takes a `Result`, not `{}`", spell(type)));
        }
        return of(TypeKind::error);
    }
    const TypeRef success = type_table().argument(type, 0);
    const TypeRef failure = type_table().argument(type, 1);
    if (!reports || body_.kind == BodyKind::test) {
        return success;
    }
    if (!body_.propagated) {
        report(kBadPropagate, mark, "`?` needs a function that returns a `Result`");
    } else if (!goes_with(failure, *body_.propagated)) {
        report(kBadPropagate, mark,
               std::format("the error is `{}`, and the function returns `{}`", spell(failure),
                           spell(*body_.propagated)));
    }
    return success;
}

// ----- catch -----

// The steps: 1 binds the error and types the handler, and 2 checks it.
void Walker::expression(const ExprWork& work, const CatchExpr& node) {
    if (work.step == 0) {
        const TypeRef failure = of(TypeKind::handed_off);  // any: the handler takes it
        resume(work);
        push(node.lhs, asked_of_result(node.lhs, work.expected, failure));
        return;
    }
    if (work.step == 1) {
        const auto [given, failure] = caught_types(node.lhs);
        // Where what is expected is wrong already, as after NX0405, the success is a guess from
        // literals: nothing is checked against it.
        const bool guessed = work.expected && kind_of(*work.expected) == TypeKind::error;
        const TypeRef success = guessed ? of(TypeKind::error) : given;
        set_type(work.expr, success);
        if (node.capture && !inferences_.empty() && type_table().has_handed_off(failure)) {
            // The use around this may solve the error: the handler is typed with its reports held
            // and the name an error, and typed again, if the use does, at the end of the use. If it
            // does not, that use reports its parameter (NX0405) and the held reports are kept.
            bind_error(work.expr, of(TypeKind::error));
            catches_.insert_or_assign(work.expr.index, PendingCatch{.work = work,
                                                                    .operand = node.lhs,
                                                                    .handler = node.handler,
                                                                    .muted = true});
            ++context_.get().muted;
        } else if (node.capture) {
            bind_error(work.expr, type_table().closed(failure));
        }
        resume(work);
        push(node.handler, success, work.site);
        return;
    }
    if (const auto pending = catches_.find(work.expr.index);
        pending != catches_.end() && pending->second.muted) {
        pending->second.muted = false;
        --context_.get().muted;
    }
    if (const auto* block = std::get_if<BlockExpr>(&syntax().expr(node.handler).data)) {
        check_handler_block(node.handler, block->block, type_of(work.expr));
    } else {
        check_fallback(work, node.handler);
        TypeRef joined = type_of(work.expr);
        // Where the success is not solved, the fallback says what it is of, as an arm does.
        std::optional<Agreement> agreed = agreement_of(joined);
        join_value(joined, agreed, node.handler, type_of(node.handler), false);
        if (std::optional<ExprInfo>& info = tables().expressions[work.expr.index]) {
            info->type = joined;
        }
        if (agreed) {
            record_said(work.expr, agreed->type, joined);
        }
    }
}

// What the use has solved is the failure of its operand, which no handler can fix: the name has the
// type that a catch of a concrete failure gives it, and the handler is checked against the solved
// success, with the diagnostics of such a catch. Where the use has not solved it, the handler stays
// as it was typed and the use is reported.
bool Walker::retype_catches(const FillWork& net) {
    std::map<std::uint32_t, PendingCatch> pending = std::move(catches_);
    catches_.clear();
    std::vector<std::pair<ExprId, PendingCatch>> again;
    while (!pending.empty()) {
        const auto last = std::prev(pending.end());
        const ExprId catch_expr{.index = last->first};
        const PendingCatch found = last->second;
        pending.erase(last);
        const std::optional<ExprInfo>& operand = tables().expressions[found.operand.index];
        const std::optional<ExprInfo>& whole = tables().expressions[catch_expr.index];
        if (!operand || !whole || kind_of(operand->type) != TypeKind::result ||
            type_table().has_handed_off(operand->type) ||
            type_table().has_handed_off(whole->type)) {
            continue;
        }
        // A catch in the handler is typed again with it.
        pending.erase(pending.upper_bound(found.operand.index),
                      pending.upper_bound(found.handler.index));
        again.emplace_back(catch_expr, found);
    }
    // What the handlers reported while the failure was not solved is kept, unless it is typed
    // again. The handlers do not overlap, so the one that can hold a report is the last that
    // begins at or before it. What a handler that is typed again held as a use that nothing fixes
    // is not kept: it was typed with a name that had no type, and the new typing says it again if
    // it is so.
    Context& context = context_;
    FillWork then = net;
    std::vector<Span> handlers;
    handlers.reserve(again.size());
    for (const auto& each : again) {
        handlers.push_back(span_of(each.second.handler));
    }
    const auto before = [](const Span& left, const Span& right) {
        return std::tuple{left.file.index, left.file.revision, left.begin} <
               std::tuple{right.file.index, right.file.revision, right.begin};
    };
    std::ranges::sort(handlers, before);
    for (Report& report : context.held) {
        const auto next = std::ranges::upper_bound(handlers, report.at, before);
        const bool again_inside = report.module == body_.module && next != handlers.begin() &&
                                  std::prev(next)->file == report.at.file &&
                                  std::prev(next)->begin <= report.at.begin &&
                                  report.at.end <= std::prev(next)->end;
        if (!again_inside) {
            context.reports.push_back(std::move(report));
        } else if (report.code != kCannotInfer) {
            then.held.push_back(std::move(report));
        }
    }
    context.held.clear();
    then.held_from = context.reports.size();
    if (again.empty()) {
        return false;
    }
    work_.emplace_back(then);
    for (const auto& [catch_expr, found] : again) {
        take_back(found.operand, found.handler);
        const TypeRef failure = type_table().argument(type_of(found.operand), 1);
        bind_error(catch_expr, failure);
        work_.emplace_back(ExprWork{.expr = catch_expr,
                                    .step = 2,
                                    .expected = found.work.expected,
                                    .site = found.work.site,
                                    .returned = found.work.returned});
        push(found.handler, type_of(catch_expr), found.work.site);
    }
    return true;
}

void Walker::take_back(ExprId after, ExprId last) {
    Context& context = context_;
    const std::uint32_t module = body_.module.index;
    for (std::uint32_t at = after.index + 1; at <= last.index; ++at) {
        tables().expressions[at].reset();
        tables().targets[at].reset();
        tables().paths.erase(at);
        tables().generic_uses.erase(at);
        suspended_.erase(at);
        concluded_.erase(at);
        unnamed_.erase(at);
        said_.erase({module, at});
        context.unreached_arms.erase({module, at});
        sources_[module][at] = {};
    }
}

void Walker::keep_held(const FillWork& net) {
    Context& context = context_;
    // What was reported since is looked up in a sorted copy of its places, which adding to the
    // reports does not move.
    const auto key_of = [](const Report& report) {
        return std::tuple{report.module.index,     report.code.number(), report.at.file.index,
                          report.at.file.revision, report.at.begin,      report.at.end};
    };
    std::vector<decltype(key_of(std::declval<const Report&>()))> after;
    after.reserve(context.reports.size() - net.held_from);
    for (std::size_t at = net.held_from; at < context.reports.size(); ++at) {
        after.push_back(key_of(context.reports[at]));
    }
    std::ranges::sort(after);
    for (const Report& held : net.held) {
        if (!std::ranges::binary_search(after, key_of(held))) {
            context.reports.push_back(held);
        }
    }
}

// The success and the error of what is caught. A catch of anything else is NX0401.
std::pair<TypeRef, TypeRef> Walker::caught_types(ExprId caught) {
    const TypeRef type = type_of(caught);
    const TypeKind kind = kind_of(type);
    if (kind == TypeKind::result) {
        return {type_table().argument(type, 0), type_table().argument(type, 1)};
    }
    if (is_unknown(kind)) {
        return {type, type};
    }
    report(kTypeMismatch, span_of(caught),
           std::format("`catch` takes a `Result`, not `{}`", spell(type)));
    return {of(TypeKind::error), of(TypeKind::error)};
}

void Walker::bind_error(ExprId expr, TypeRef type) {
    Context& context = context_;
    tables().bindings.insert_or_assign(expr, type);
    if (const auto local = context.queries.declared(body_.module, SymbolKind::local, expr)) {
        context.declared.symbols[local->index] = type;
    }
}

// R9. A block has no value, so it leaves the function or has nothing to give.
void Walker::check_handler_block(ExprId handler, StmtId block, TypeRef success) {
    const TypeKind kind = kind_of(success);
    if (is_unknown(kind) || kind == TypeKind::void_type ||
        !completes_normally(body_.module, block)) {
        return;
    }
    // A type parameter is never void, so a block that completes gives no value of it either.
    report(
        kTypeMismatch, span_of(handler),
        std::format("the block has no value of `{}`: it must `return` or `throw`", spell(success)));
}

// A fallback has the success type, and passes the site of a view through.
void Walker::check_fallback(const ExprWork& work, ExprId fallback) {
    const TypeRef success = type_of(work.expr);
    const TypeRef actual = type_of(fallback);
    if (goes_with(actual, success) || form_view(fallback, success, work.site)) {
        return;
    }
    report_mismatch(kTypeMismatch, span_of(fallback), success, actual);
    // Where the success does not fit what is expected either, that is the same mistake.
    if (work.expected && !goes_with(success, *work.expected)) {
        set_type(work.expr, of(TypeKind::error));
    }
}

// ----- throw -----

// What a thrown value names: the callee of a call, else the value itself.
ExprId Walker::thrown_name(ExprId thrown) const noexcept {
    const ExprId value = without_parentheses(thrown);
    const auto* call = std::get_if<Call>(&syntax().expr(value).data);
    return call != nullptr ? without_parentheses(call->callee) : value;
}

// Whether the thrown value is written as a case that cannot be one of the error type, with that
// many values: decided before it is typed, so that the throw reports it and nothing else does.
bool Walker::wrong_case(ExprId thrown, TypeRef failure) {
    const Context& context = context_;
    const TypeKind kind = kind_of(failure);
    const ExprId named = thrown_name(thrown);
    if (is_unknown(kind) || !writes_case(body_.module, named)) {
        return false;
    }
    const std::optional<names::SymbolId> owner = owner_of(failure);
    std::optional<names::SymbolId> found;
    if (const auto* name = std::get_if<ContextCase>(&syntax().expr(named).data)) {
        if (has_cases(kind) && owner) {
            found = context.queries.member_of(*owner, spelling(context, syntax().span(name->name)));
        }
    } else if (const auto* path = std::get_if<PathExpr>(&syntax().expr(named).data)) {
        found = resolved(syntax().list(path->path.segments).back());
    }
    if (!found) {
        return true;
    }
    const names::Symbol& symbol = names::symbol(context.resolution, *found);
    if (symbol.kind != SymbolKind::enum_case || symbol.parent != owner) {
        return true;
    }
    const std::size_t arity = case_of(failure, *found, 0).payload.size();
    const auto* call = std::get_if<Call>(&syntax().expr(without_parentheses(thrown)).data);
    if (call == nullptr) {
        return arity != 0;
    }
    // A case that is declared with no payload is no function, so it is not called.
    return declares_no_payload(*found) || syntax().list(call->args).size() != arity;
}

// Types what is thrown where the throw is the mistake already: nothing is asked of it. A case that
// is written there is not looked at, and its values are typed by themselves.
void Walker::skip_thrown(ExprId thrown) {
    if (!writes_case(body_.module, thrown_name(thrown))) {
        push(thrown, of(TypeKind::error));
        return;
    }
    set_callee_type(thrown, of(TypeKind::error));  // the parentheses, and the call or the case
    const ExprId value = without_parentheses(thrown);
    if (const auto* call = std::get_if<Call>(&syntax().expr(value).data)) {
        set_callee_type(call->callee, of(TypeKind::error));
        skip_call(ExprWork{.expr = value, .step = 0, .expected = std::nullopt}, *call,
                  of(TypeKind::error));
    }
}

void Walker::statement(const StmtWork& work, const Throw& node) {
    const Span at = syntax().span(syntax().stmt(work.stmt).span);
    if (body_.kind == BodyKind::constant) {
        push(node.value, of(TypeKind::error));
        return;
    }
    if (work.step != 0) {
        require(type_of(node.value), body_.thrown.value_or(of(TypeKind::error)), at, kBadThrow);
        return;
    }
    if (!body_.thrown) {
        report(kBadThrow, at, "`throw` needs a function with `throws(E)`");
        skip_thrown(node.value);
        return;
    }
    const TypeRef asked = *body_.thrown;
    if (wrong_case(node.value, asked)) {
        report(kBadThrow, at,
               std::format("this is not a case of `{}` with these values", spell(asked)));
        skip_thrown(node.value);
        return;
    }
    const ExprId value = without_parentheses(node.value);
    const ExprId named = thrown_name(value);
    if (value != named && writes_case(body_.module, named)) {
        thrown_calls_.emplace(std::pair{body_.module.index, value.index}, at);
    }
    resume(work);
    push(node.value, asked);
}

// A value of another type than the payload of a thrown case is the mistake of the throw.
bool Walker::check_thrown_case(ExprId call, const Callee& callee,
                               std::span<const ExprId> arguments) {
    const auto found = thrown_calls_.find({body_.module.index, call.index});
    if (found == thrown_calls_.end()) {
        return false;
    }
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const TypeRef payload = callee.params[at];
        const TypeRef actual = type_of(arguments[at]);
        if (!goes_with(actual, payload)) {
            report_mismatch(kBadThrow, found->second, payload, actual);
            break;
        }
    }
    return true;
}

// ----- return -----

bool Walker::is_borrowed_name(ExprId named) {
    const Context& context = context_;
    if (!body_.function) {
        return false;
    }
    const auto types = fn_types(context, *body_.function);
    if (!types) {
        return false;
    }
    const bool receiver_taken = types->get().receiver == Receiver::take;
    const ExprData& data = syntax().expr(named).data;
    std::optional<names::SymbolId> root;
    if (std::holds_alternative<SelfExpr>(data)) {
        root = resolved(span_of(named));
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        root = resolved(syntax().list(path->path.segments).front());
    }
    if (!root) {
        return false;
    }
    const names::Symbol& symbol = names::symbol(context.resolution, *root);
    switch (symbol.kind) {
        case SymbolKind::self_value:
        case SymbolKind::field:  // a bare field is a part of self
            return !receiver_taken;
        case SymbolKind::param:
            return symbol.parent == body_.function && symbol.index < types->get().modes.size() &&
                   types->get().modes[symbol.index] != AccessMode::take;
        default:
            return false;
    }
}

bool Walker::is_borrowed_place(ExprId place) {
    std::vector<ExprId> places{place};
    while (!places.empty()) {
        // Down to the name that the place starts at, through parentheses, members and indexes.
        ExprId at = places.back();
        places.pop_back();
        for (;;) {
            const ExprData& data = syntax().expr(at).data;
            if (const auto* paren = std::get_if<Paren>(&data)) {
                at = paren->inner;
            } else if (const auto* member = std::get_if<Member>(&data)) {
                at = member->base;
            } else if (const auto* index = std::get_if<Index>(&data)) {
                at = index->base;
            } else {
                break;
            }
        }
        // A part of what a match or a catch passes on is a part of each of those places.
        if (!push_passed(syntax(), at, places) && is_borrowed_name(at)) {
            return true;
        }
    }
    return false;
}

// What is returned moves out of its place. A type parameter that is not Copy cannot move out of a
// parameter or receiver that is only read or edited. A match or a catch returns what one of its
// arms or its fallback yields, so each of those is a returned value of its own. What ? and the
// operand of a catch take out of a Result, and what a pattern binds, is moved there and not here
// (slice 8).
void Walker::check_returned(ExprId value) {
    const TypeRef type = type_of(value);
    if (kind_of(type) != TypeKind::generic_param || is_copy(type)) {
        return;
    }
    std::vector<ExprId> yielded{value};
    while (!yielded.empty()) {
        const ExprId at = yielded.back();
        yielded.pop_back();
        // One that is in error, or a block, yields no value of the type.
        if (!push_passed(syntax(), without_parentheses(at), yielded) &&
            kind_of(type_of(at)) == TypeKind::generic_param && is_borrowed_place(at)) {
            report(
                kBadOperand, span_of(at),
                std::format("`{}` is read here, and it is not `Copy`: take it, or declare `Copy`",
                            spell(type)));
        }
    }
}

void Walker::statement(const StmtWork& work, const Return& value) {
    const Span at = syntax().span(syntax().stmt(work.stmt).span);
    const bool none = kind_of(body_.result) == TypeKind::void_type;
    if (work.step != 0) {
        if (value.value) {  // only a value is waited for
            check_returned(*value.value);
            require_at(*value.value, body_.result, ViewSite::value, at, kBadReturn);
        }
        return;
    }
    std::optional<TypeRef> refused;  // what the value is asked for, where it is not returned
    if (body_.kind == BodyKind::constant) {
        refused = of(TypeKind::error);
    } else if (body_.kind == BodyKind::field_default) {
        report(kBadReturn, at, "`return` needs a function");
        refused = of(TypeKind::error);
    } else if (value.value && none) {
        report(kBadReturn, at, "there is no result type, so `return` takes no value");
        refused = of(TypeKind::error);
    } else if (!value.value && !none) {
        report(kBadReturn, at, std::format("`return` needs a value of `{}`", spell(body_.result)));
    }
    if (!value.value) {
        return;
    }
    if (refused) {
        push(*value.value, refused);
        return;
    }
    resume(work);
    push(*value.value, body_.result, ViewSite::value, true);
}

}  // namespace nex::analysis::detail
