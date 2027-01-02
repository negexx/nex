// The stack of the walk, the bodies that it walks and what every rule shares.
#include "analysis/walker.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conditions.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/handling.hpp"
#include "analysis/instances.hpp"
#include "analysis/literals.hpp"
#include "analysis/member_tables.hpp"
#include "analysis/needs.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolKind;

}  // namespace

Walker::Walker(Context& context, Learned& learned)
    : context_{context}, evaluator_{context}, handling_{context}, endings_{context},
      copies_{context}, members_{context}, needs_{context}, learned_{learned},
      generic_signatures_{context}, engine_{context, generic_signatures_},
      boolean_{context.result.types.of(TypeKind::boolean)} {
    for (const names::ParsedModule& parsed : context.package.get().modules) {
        sources_.emplace_back(parsed.tree.expr_count());
    }
    await_constants();
    context.walker = *this;
}

void Walker::check_bodies() {
    // The declarations and constants have grown the logs to their own sizes. Their storage is
    // freed here, once; from here on each log keeps that of the largest body. A braced empty list
    // would keep the storage, so each is given an empty vector.
    Context& logged = context_;
    logged.written.expressions = decltype(Written::expressions){};
    logged.written.types = decltype(Written::types){};
    const Context& context = context_;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax_tree = tree(context, module);
        for (const DeclId item : syntax_tree.items()) {
            check_item(module, syntax_tree.declaration_of(item));
        }
    }
    check_conformances(context_);
    // Name resolution leaves a constraint, a conformance or an impl path that names no interface
    // and no built-in constraint to the checker: NX0401.
    for (const names::DeferredLookup& lookup : context.resolution.get().deferred) {
        if (std::holds_alternative<std::monostate>(lookup.node) &&
            lookup.reason == names::DeferReason::wrong_kind) {
            Context& writable = context_;
            detail::report(
                writable, lookup.module, kTypeMismatch, lookup.name,
                std::format("`{}` is neither an interface nor a constraint", lookup.member));
        }
    }
}

void Walker::list_instances() { detail::list_instances(context_, generic_signatures_, engine_); }

void Walker::check_item(ModuleId module, DeclId id) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    const DeclData& data = syntax_tree.decl(id).data;
    const auto check_methods = [&](const auto& members) {
        for (const MemberId member : members) {
            if (const auto* method = std::get_if<MethodDecl>(&syntax_tree.member(member).data)) {
                check_function(module, method->fn);
            } else if (const auto* block =
                           std::get_if<DropBlock>(&syntax_tree.member(member).data)) {
                check_drop_block(module, member, block->body);
            }
        }
    };
    if (const auto* asserted = std::get_if<ComptimeAssert>(&data)) {
        empty_logs();
        check_assert(module, id, *asserted);
    } else if (const auto* fn = std::get_if<FnId>(&data)) {
        check_function(module, *fn);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        check_methods(syntax_tree.list(syntax_tree.struct_decl(*structure).members));
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        check_methods(syntax_tree.list(syntax_tree.enum_decl(*enumeration).methods));
    } else if (const auto* impl = std::get_if<ImplId>(&data)) {
        check_methods(syntax_tree.list(syntax_tree.impl_decl(*impl).methods));
    } else if (const auto* test = std::get_if<TestDecl>(&data)) {
        check_test(module, test->body);
    }
}

void Walker::check_function(ModuleId module, FnId fn) {
    empty_logs();
    const Context& context = context_;
    const std::optional<names::Signature> signature = context.queries.function(module, fn);
    if (!signature) {
        return;
    }
    const auto types = fn_types(context, signature->symbol);
    if (!types) {
        return;
    }
    const TypeRef result = types->get().result;
    const std::optional<TypeRef> thrown = types->get().throws;
    // ? returns an error: that of throws(E), else that of a Result which is the result.
    std::optional<TypeRef> propagated = thrown;
    if (!propagated && kind_of(result) == TypeKind::result) {
        propagated = context.result.types.argument(result, 1);
    }
    body_ = Body{.module = module,
                 .result = result,
                 .self_type = signature->self_value.and_then(
                     [&context](names::SymbolId self) { return declared_type(context, self); }),
                 .thrown = thrown,
                 .propagated = propagated,
                 .function = signature->symbol};
    const FnBody& body = tree(context, module).fn(fn).body;
    if (const auto* block = std::get_if<StmtId>(&body)) {
        push(*block);
        run();
        check_closing_brace(*block);
    } else if (const auto* value = std::get_if<ExprId>(&body)) {
        // An expression body is the value of a return.
        push(*value, result, ViewSite::value, true);
        run();
        check_returned(*value);
        require_at(*value, result, ViewSite::value, span_of(*value), kBadReturn);
    }
    // The type parameters of the function and of its struct that count as results: a value of one
    // is handled as a Result, and what that would report is a condition on it (S9).
    set_conditional(signature->symbol);
    owned_.clear();
    for (std::size_t at = 0; at < signature->params.size(); ++at) {
        const TypeRef parameter = types->get().params[at];
        if (types->get().modes[at] != AccessMode::take) {
            continue;
        }
        if (kind_of(parameter) == TypeKind::result) {
            owned_.push_back(Owned{.symbol = signature->params[at], .condition = std::nullopt});
        } else if (std::ranges::binary_search(conditional_, parameter)) {
            owned_.push_back(Owned{.symbol = signature->params[at], .condition = parameter});
        }
    }
    handling_.check(module, body, owned_, conditional_);
}

void Walker::set_conditional(names::SymbolId declared) {
    conditional_.clear();
    if (const auto generic = generic_signatures_.of(declared)) {
        const auto add = [this](const GenericSignature& from) {
            std::ranges::copy_if(
                from.own, std::back_inserter(conditional_),
                [this](TypeRef parameter) { return counts_as_result(context_, parameter); });
        };
        if (generic->get().owner) {
            add(generic->get().owner->get());
        }
        add(generic->get());
        std::ranges::sort(conditional_);
    }
}

// The drop block of a struct is typed as an edit fn with no parameters, no result and no throws
// (ADR 0057). It has no symbol but that of its self.
void Walker::check_drop_block(ModuleId module, MemberId member, StmtId block) {
    empty_logs();
    const Context& context = context_;
    const auto self = context.queries.declared(module, SymbolKind::self_value, member);
    if (!self) {
        return;
    }
    const std::optional<names::SymbolId> owner = names::symbol(context.resolution, *self).parent;
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = declared_type(context, *self),
                 .owner = owner};
    push(block);
    run();
    if (owner) {
        set_conditional(*owner);
    }
    handling_.check(module, FnBody{block}, {}, conditional_);
}

// A path that reaches the } of a function that returns a value returns none (NX0504).
void Walker::check_closing_brace(StmtId block) {
    if (kind_of(body_.result) == TypeKind::void_type || !endings_.completes(body_.module, block)) {
        return;
    }
    const Span braces = syntax().span(syntax().stmt(block).span);
    report(kBadReturn, Span{.file = braces.file, .begin = braces.end - 1, .end = braces.end},
           std::format("a path reaches this `}}` with no value of `{}`", spell(body_.result)));
}

void Walker::check_field_default(ModuleId module, MemberId member, ExprId value) {
    const Context& context = context_;
    const auto symbol = context.queries.declared(module, SymbolKind::field, member);
    if (!symbol) {
        return;
    }
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .owner = names::symbol(context.resolution, *symbol).parent,
                 .kind = BodyKind::field_default};
    const TypeRef expected = declared_type(context, *symbol).value_or(of(TypeKind::error));
    push(value, expected);
    run();
    require(type_of(value), expected, span_of(value), kTypeMismatch);
    handling_.check(module, FnBody{value});
}

void Walker::check_test(ModuleId module, StmtId body) {
    empty_logs();
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::test};
    push(body);
    run();
    handling_.check(module, FnBody{body});
}

// The logs are read by forget, in a component of needs, which empties them itself, and from the
// place where a use began, by the net of that use. A function, test or assertion starts from
// check_bodies alone, after the run of the one before has left no work: no use is under way, and
// every place that is held later is taken after this.
void Walker::empty_logs() noexcept {
    Context& context = context_;
    context.written.expressions.clear();
    context.written.types.clear();
}

void Walker::run() {
    while (!work_.empty()) {
        Work next = std::move(work_.back());
        work_.pop_back();
        std::visit([this](auto& work) { step(work); }, next);
    }
    // A net runs at the end of every use and keeps what was held, so nothing is left; if it were,
    // it would be reported.
    Context& context = context_;
    context.muted = 0;
    std::ranges::move(context.held, std::back_inserter(context.reports));
    context.held.clear();
    std::ranges::move(context.markers, std::back_inserter(context.reports));
    context.markers.clear();
}

void Walker::step(const ExprWork& work) {
    std::visit([this, &work](const auto& node) { expression(work, node); },
               syntax().expr(work.expr).data);
}

void Walker::step(const StmtWork& work) {
    std::visit([&](const auto& node) { statement(work, node); }, syntax().stmt(work.stmt).data);
}

void Walker::resume(const ExprWork& work) {
    work_.emplace_back(ExprWork{.expr = work.expr,
                                .step = work.step + 1,
                                .expected = work.expected,
                                .site = work.site,
                                .returned = work.returned});
}

void Walker::resume(const StmtWork& work) {
    work_.emplace_back(StmtWork{.stmt = work.stmt, .step = work.step + 1, .reports = work.reports});
}

void Walker::push(ExprId expr, std::optional<TypeRef> expected, ViewSite site, bool returned) {
    if (tables().expressions[expr.index]) {
        return;  // typed for a source already, with no expected type either way
    }
    work_.emplace_back(ExprWork{
        .expr = expr, .step = 0, .expected = expected, .site = site, .returned = returned});
}

void Walker::push(StmtId stmt) { work_.emplace_back(StmtWork{.stmt = stmt, .step = 0}); }

void Walker::require(TypeRef actual, TypeRef expected, Span at, DiagnosticCode code) {
    if (!goes_with(actual, expected)) {
        report_mismatch(code, at, expected, actual);
    }
}

void Walker::join_lengths(TypeRef& joined, TypeRef actual) {
    TypeTable& types = type_table();
    if (!types.has_open_length(joined)) {
        return;
    }
    if (const auto elements = view_elements(types, actual, joined)) {
        if (goes_with(elements->first, elements->second)) {
            TypeData view = types.get(joined);
            view.arguments =
                types.list(std::array{types.with_lengths(elements->second, elements->first)});
            joined = types.intern(view);
        }
    } else if (goes_with(actual, joined)) {
        joined = types.with_lengths(joined, actual);
    }
}

namespace {

[[nodiscard]] constexpr bool can_be_viewed(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == array || kind == vec || kind == view || kind == view_mut || kind == str;
}

// Whether a number with no type of its own can be of the type, or the type is not known.
[[nodiscard]] bool takes_number(TypeKind kind, Source numbers) noexcept {
    using enum TypeKind;
    if (is_unknown(kind)) {
        return true;
    }
    return numbers == Source::floats ? kind == f32 || kind == f64 || kind == untyped_float
                                     : is_integer(kind) || kind == untyped_integer;
}

// At a view site, a value that can be viewed and one that cannot are never of one type. Gives the
// type of the value of the other sort, and where there is none records this one.
[[nodiscard]] std::optional<TypeRef> other_sort(Agreement& agreed, TypeRef type, bool viewable) {
    const std::optional<TypeRef> other = viewable ? agreed.unviewable : agreed.viewable;
    std::optional<TypeRef>& first = viewable ? agreed.viewable : agreed.unviewable;
    if (!other && !first) {
        first = type;
    }
    return other;
}

}  // namespace

bool Walker::agree_case(Agreement& agreed, ExprId value, TypeRef given) {
    const auto has_none = [](TypeKind kind) { return !is_unknown(kind) && !has_cases(kind); };
    std::optional<TypeRef> other;
    if (is_dot_case(value)) {
        if (agreed.viewable) {
            other = agreed.viewable;
        } else if (agreed.numbers) {
            other = literal_default(*agreed.numbers, false);
        } else if (has_none(kind_of(agreed.type))) {
            other = agreed.type;
        } else {
            agreed.cased = true;
        }
    } else if (agreed.cased && has_none(kind_of(given))) {
        other = given;
    }
    if (other) {
        report(kTypeMismatch, span_of(value),
               std::format("a value of `{}` and a `.` case are not of one type", spell(*other)));
    }
    return !other;
}

void Walker::agree(Agreement& agreed, ExprId value, TypeRef said, bool views) {
    const TypeKind kind = kind_of(said);
    if (kind == TypeKind::error) {
        return;
    }
    const Source source = source_of(ExprRef{.module = body_.module, .expr = value});
    // A number that took the unsolved type is still a number. Any other value that took it says
    // nothing.
    const bool handed_number = kind == TypeKind::handed_off &&
                               (source == Source::integers || source == Source::floats) &&
                               is_number_form(value);
    const TypeRef given = handed_number ? literal_default(source, false) : said;
    if (!agree_case(agreed, value, given) || (kind == TypeKind::handed_off && !handed_number)) {
        return;
    }
    if (views && !agree_sort(agreed, value, given, can_be_viewed(kind))) {
        return;
    }
    // What the values before this one say, spelled for the report.
    const auto before = [this, &agreed] {
        return agreed.numbers && kind_of(agreed.type) == TypeKind::handed_off
                   ? literal_default(*agreed.numbers, false)
                   : agreed.type;
    };
    if (handed_number) {
        if ((agreed.numbers && *agreed.numbers != source) ||
            !takes_number(kind_of(agreed.type), source)) {
            report_mismatch(kTypeMismatch, span_of(value), before(), given);
        } else {
            agreed.numbers = source;
        }
        return;
    }
    // Where literals alone give the type, their i64, u64 and f64 are only what nothing gave them.
    if (source != Source::itself && type_table().has_literal_type(said)) {
        return;
    }
    if (!goes_with(said, agreed.type) || (agreed.numbers && !takes_number(kind, *agreed.numbers))) {
        report_mismatch(kTypeMismatch, span_of(value), before(), said);
        return;
    }
    agreed.type = type_table().filled(agreed.type, said);
}

bool Walker::agree_sort(Agreement& agreed, ExprId value, TypeRef given, bool viewable) {
    if (const std::optional<TypeRef> other = other_sort(agreed, given, viewable)) {
        report_mismatch(kTypeMismatch, span_of(value), *other, given);
        return false;
    }
    return !viewable;
}

bool Walker::is_dot_case(ExprId value) const noexcept {
    ExprId at = without_parentheses(value);
    if (const auto* call = std::get_if<Call>(&syntax().expr(at).data)) {
        at = without_parentheses(call->callee);
    }
    return std::holds_alternative<ContextCase>(syntax().expr(at).data);
}

bool Walker::is_number_form(ExprId value) const {
    const ExprData& data = syntax().expr(without_parentheses(value)).data;
    // Of what literals give a type, a negation and a binary operator are arithmetic.
    if (std::holds_alternative<Literal>(data) || std::holds_alternative<Unary>(data) ||
        std::holds_alternative<Binary>(data)) {
        return true;
    }
    const auto* path = std::get_if<PathExpr>(&data);
    if (path == nullptr) {
        return false;
    }
    const Context& context = context_;
    const std::optional<names::SymbolId> named =
        resolved(syntax().list(path->path.segments).back());
    const std::optional<TypeRef> type = named ? declared_type(context, *named) : std::nullopt;
    if (!type) {
        return false;
    }
    const TypeKind kind = kind_of(*type);
    return kind == TypeKind::untyped_integer || kind == TypeKind::untyped_float ||
           is_integer(kind) || kind == TypeKind::f32 || kind == TypeKind::f64;
}

std::optional<Wrapping> Walker::wrapping(ExprId value) {
    const auto* call = std::get_if<Call>(&syntax().expr(value).data);
    if (call == nullptr || syntax().list(call->args).size() != 1) {
        return std::nullopt;
    }
    const Context& context = context_;
    const TypeRef type = type_of(value);
    if (!type_table().has_handed_off(type)) {
        return std::nullopt;
    }
    const ExprData& callee = syntax().expr(without_parentheses(call->callee)).data;
    std::string_view name;
    if (const auto* dotted = std::get_if<ContextCase>(&callee)) {
        // Only a type that is an Option or a Result makes the case one of theirs.
        if (kind_of(type) != TypeKind::option && kind_of(type) != TypeKind::result) {
            return std::nullopt;
        }
        name = spelling(context, syntax().span(dotted->name));
    } else if (const auto* path = std::get_if<PathExpr>(&callee)) {
        const std::optional<names::SymbolId> named =
            resolved(syntax().list(path->path.segments).back());
        if (!named) {
            return std::nullopt;
        }
        const names::Symbol& symbol = names::symbol(context.resolution, *named);
        if (symbol.kind != names::SymbolKind::enum_case || symbol.module) {
            return std::nullopt;
        }
        name = symbol.name;
    }
    // A wrapper is only what is known to be one: a method call, as of any other callee, has no name
    // here and keeps the type that it has.
    if (name != "some" && name != "ok" && name != "err") {
        return std::nullopt;
    }
    return Wrapping{.kind = name == "some" ? TypeKind::option : TypeKind::result,
                    .failure = name == "err",
                    .payload = syntax().list(call->args).front().value()};
}

TypeRef Walker::wrapped(const Wrapping& wrap, TypeRef said) {
    if (kind_of(said) == TypeKind::error) {
        return said;
    }
    if (wrap.kind == TypeKind::option) {
        return type_table().intern(TypeData{.kind = TypeKind::option,
                                            .arguments = type_table().list(std::array{said}),
                                            .length = {},
                                            .symbol = {}});
    }
    // The other side of a Result is left to what it is joined with.
    const TypeRef unknown = of(TypeKind::handed_off);
    return result_type(wrap.failure ? unknown : said, wrap.failure ? said : unknown);
}

// Through the cases that wrap the value to what they hold, and back out.
TypeRef Walker::said_of(ExprId value) {
    std::vector<Wrapping> wraps;  // the outermost first
    ExprId at = without_parentheses(value);
    while (const std::optional<Wrapping> wrap = wrapping(at)) {
        wraps.push_back(*wrap);
        at = without_parentheses(wrap->payload);
    }
    const auto found = said_.find({body_.module.index, at.index});
    TypeRef said = found == said_.end() ? type_of(at) : found->second;
    for (const Wrapping& wrap : wraps | std::views::reverse) {
        said = wrapped(wrap, said);
    }
    return said;
}

void Walker::record_said(ExprId expr, TypeRef said, TypeRef typed) {
    if (said != typed) {
        said_.insert_or_assign({body_.module.index, expr.index}, said);
    }
}

std::optional<Agreement> Walker::agreement_of(TypeRef type) const {
    if (!type_table().has_handed_off(type)) {
        return std::nullopt;
    }
    return Agreement{.type = type};
}

void Walker::join_value(TypeRef& joined, std::optional<Agreement>& agreed, ExprId value,
                        TypeRef actual, bool spread, bool views) {
    join_lengths(joined, actual);
    if (!agreed || !goes_with(actual, joined)) {
        return;
    }
    TypeRef said = said_of(value);
    if (spread) {
        said = kind_of(said) == TypeKind::array ? type_table().argument(said, 0) : actual;
    }
    agree(*agreed, value, said, views);
}

// error and handed_off go with every type. A view is formed only at its sites, through require_at.
bool Walker::goes_with(TypeRef actual, TypeRef expected) {
    if (actual == expected || is_unknown(kind_of(actual)) || is_unknown(kind_of(expected))) {
        return true;
    }
    const auto [found, added] = accepted_.try_emplace({actual, expected});
    if (added) {
        found->second = type_table().compatible(actual, expected);
    }
    return found->second;
}

void Walker::report_mismatch(DiagnosticCode code, Span at, TypeRef expected, TypeRef actual) {
    Context& context = context_;
    const auto [message, added] = context.mismatches.try_emplace({expected, actual});
    if (added) {
        message->second = std::format("expected `{}`, found `{}`", spell(expected), spell(actual));
    }
    report_shared(context, body_.module, code, at, message->second);
}

void Walker::report(DiagnosticCode code, Span at, std::string message) {
    detail::report(context_, body_.module, code, at, std::move(message));
}

const SyntaxTree& Walker::syntax() const noexcept { return tree(context_, body_.module); }

ModuleTypes& Walker::tables() noexcept {
    Context& context = context_;
    return context.result.modules[body_.module.index];
}

Span Walker::span_of(ExprId expr) const noexcept { return syntax().span(syntax().expr(expr).span); }

ExprId Walker::without_parentheses(ExprId expr) const noexcept {
    while (const auto* paren = std::get_if<Paren>(&syntax().expr(expr).data)) {
        expr = paren->inner;
    }
    return expr;
}

TypeRef Walker::of(TypeKind kind) {
    Context& context = context_;
    return context.result.types.of(kind);
}

const TypeData& Walker::data_of(TypeRef type) const noexcept {
    const Context& context = context_;
    return context.result.types.get(type);
}

TypeTable& Walker::type_table() const noexcept {
    Context& context = context_;
    return context.result.types;
}

TypeRef Walker::result_type(TypeRef success, TypeRef failure) {
    return detail::result_type(type_table(), success, failure);
}

FoundName Walker::look_up(Span name) const noexcept {
    const Context& context = context_;
    const auto use =
        names::use_at(context.resolution.get().modules[body_.module.index], name.begin);
    if (!use) {
        return {};
    }
    if (const auto* found = std::get_if<names::Resolved>(&use->outcome)) {
        return FoundName{.symbol = found->symbol, .deferred = std::nullopt};
    }
    const auto* deferred = std::get_if<names::Deferred>(&use->outcome);
    return FoundName{.symbol = std::nullopt,
                     .deferred =
                         deferred != nullptr ? std::optional{deferred->reason} : std::nullopt};
}

std::optional<names::SymbolId> Walker::resolved(Span name) const noexcept {
    return look_up(name).symbol;
}

std::optional<names::DeferReason> Walker::deferred_reason(Span name) const noexcept {
    return look_up(name).deferred;
}

bool Walker::names_no_value(Span name) const noexcept {
    return deferred_reason(name) == names::DeferReason::wrong_kind;
}

TypeKind Walker::kind_of(TypeRef type) const noexcept {
    const Context& context = context_;
    return context.result.types.get(type).kind;
}

std::string Walker::spell(TypeRef type) const {
    const Context& context = context_;
    return context.result.types.spell(type, context.resolution);
}

TypeRef Walker::type_of(ExprId expr) {
    const std::optional<ExprInfo>& info = tables().expressions[expr.index];
    return info ? info->type : of(TypeKind::error);
}

void Walker::set_type(ExprId expr, TypeRef type) {
    tables().expressions[expr.index] = ExprInfo{.type = type, .converted = std::nullopt};
    Context& context = context_;
    context.written.expressions.emplace_back(body_.module, expr);
}

}  // namespace nex::analysis::detail
