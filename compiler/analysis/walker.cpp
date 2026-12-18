// The stack of the walk, the bodies that it walks and what every rule shares.
#include "analysis/walker.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/handling.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolKind;

}  // namespace

Walker::Walker(Context& context)
    : context_{context}, open_constants_(context.resolution.get().symbols.size()),
      payload_free_(context.resolution.get().symbols.size()),
      boolean_{context.result.types.of(TypeKind::boolean)} {
    for (const names::ParsedModule& parsed : context.package.get().modules) {
        sources_.emplace_back(parsed.tree.expr_count());
        completes_.emplace_back(parsed.tree.stmt_count());
    }
}

void Walker::check_package() {
    const Context& context = context_;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax_tree = tree(context, module);
        for (const DeclId item : syntax_tree.items()) {
            check_item(module, syntax_tree.declaration_of(item));
        }
    }
    // Name resolution leaves a constraint that names no interface to the checker, which has no
    // rule for it yet. That of a conformance or an impl is recorded with it.
    for (const names::DeferredLookup& lookup : context.resolution.get().deferred) {
        if (std::holds_alternative<std::monostate>(lookup.node) &&
            lookup.reason == names::DeferReason::wrong_kind &&
            !unchecked_.contains({lookup.module.index, lookup.name.begin})) {
            Context& writable = context_;
            writable.result.handoffs.push_back(
                Handoff{.module = lookup.module,
                        .at = lookup.name,
                        .reason = HandoffReason::unchecked_interface});
        }
    }
}

void Walker::check_item(ModuleId module, DeclId id) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    const DeclData& data = syntax_tree.decl(id).data;
    const auto check_methods = [&](const auto& members) {
        for (const MemberId member : members) {
            if (const auto* method = std::get_if<MethodDecl>(&syntax_tree.member(member).data)) {
                check_function(module, method->fn);
            }
        }
    };
    if (std::holds_alternative<ConstDecl>(data)) {
        check_constant(module, id);
    } else if (const auto* fn = std::get_if<FnId>(&data)) {
        check_function(module, *fn);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        if (const auto& conformance = syntax_tree.struct_decl(*structure).conformance) {
            unchecked(module, *conformance);
        }
        const auto members = syntax_tree.list(syntax_tree.struct_decl(*structure).members);
        check_methods(members);
        for (const MemberId member : members) {
            const auto* field = std::get_if<Field>(&syntax_tree.member(member).data);
            if (field != nullptr && field->default_value) {
                check_field_default(module, member, *field->default_value);
            }
        }
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        if (const auto& conformance = syntax_tree.enum_decl(*enumeration).conformance) {
            unchecked(module, *conformance);
        }
    } else if (const auto* impl = std::get_if<ImplId>(&data)) {
        unchecked(module, syntax_tree.impl_decl(*impl).path);
        check_methods(syntax_tree.list(syntax_tree.impl_decl(*impl).methods));
    } else if (const auto* test = std::get_if<TestDecl>(&data)) {
        check_test(module, test->body);
    }
}

void Walker::unchecked(ModuleId module, const Path& interface) {
    Context& context = context_;
    const Span name = tree(context, module).list(interface.segments).back();
    unchecked_.emplace(module.index, name.begin);
    context.result.handoffs.push_back(
        Handoff{.module = module, .at = name, .reason = HandoffReason::unchecked_interface});
}

// An unannotated constant may be typed already, where a use of it came first.
void Walker::check_constant(ModuleId module, DeclId id) {
    const Context& context = context_;
    const auto symbol = context.queries.declared(module, SymbolKind::constant, id);
    const auto* constant = std::get_if<ConstDecl>(&tree(context, module).decl(id).data);
    if (!symbol || constant == nullptr) {
        return;
    }
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    const std::optional<TypeRef> declared = declared_type(context, *symbol);
    if (constant->type) {
        const TypeRef expected = declared.value_or(of(TypeKind::error));
        push(constant->init, expected);
        run();
        require(type_of(constant->init), expected, span_of(constant->init), kTypeMismatch);
    } else if (!declared) {
        enter_constant(*symbol);
        run();
    }
    check_handling(context_, module, FnBody{constant->init});
}

void Walker::check_function(ModuleId module, FnId fn) {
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
        propagated = data_of(result).arguments.back();
    }
    body_ = Body{.module = module,
                 .result = result,
                 .self_type = signature->self_value.and_then(
                     [&context](names::SymbolId self) { return declared_type(context, self); }),
                 .thrown = thrown,
                 .propagated = propagated};
    const FnBody& body = tree(context, module).fn(fn).body;
    if (const auto* block = std::get_if<StmtId>(&body)) {
        push(*block);
        run();
        check_closing_brace(*block);
    } else if (const auto* value = std::get_if<ExprId>(&body)) {
        // An expression body is the value of a return.
        push(*value, result, ViewSite::value, true);
        run();
        require_at(*value, result, ViewSite::value, span_of(*value), kBadReturn);
    }
    std::vector<names::SymbolId> owned;  // the take parameters that hold a Result
    for (std::size_t at = 0; at < signature->params.size(); ++at) {
        if (types->get().modes[at] == AccessMode::take &&
            kind_of(types->get().params[at]) == TypeKind::result) {
            owned.push_back(signature->params[at]);
        }
    }
    check_handling(context_, module, body, owned);
}

// A path that reaches the } of a function that returns a value returns none (NX0504).
void Walker::check_closing_brace(StmtId block) {
    if (kind_of(body_.result) == TypeKind::void_type || !completes_normally(body_.module, block)) {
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
                 .kind = BodyKind::field_default};
    const TypeRef expected = declared_type(context, *symbol).value_or(of(TypeKind::error));
    push(value, expected);
    run();
    require(type_of(value), expected, span_of(value), kTypeMismatch);
    check_handling(context_, module, FnBody{value});
}

void Walker::check_test(ModuleId module, StmtId body) {
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::test};
    push(body);
    run();
    check_handling(context_, module, FnBody{body});
}

void Walker::run() {
    while (!work_.empty()) {
        Work next = std::move(work_.back());
        work_.pop_back();
        std::visit([this](auto& work) { step(work); }, next);
    }
}

void Walker::step(const ExprWork& work) {
    std::visit([this, &work](const auto& node) { expression(work, node); },
               syntax().expr(work.expr).data);
}

void Walker::step(const StmtWork& work) {
    std::visit([this, &work](const auto& node) { statement(work, node); },
               syntax().stmt(work.stmt).data);
}

void Walker::step(const ConstantWork& work) {
    if (!work.pushed) {
        ConstantWork after = work;
        after.pushed = true;
        work_.emplace_back(after);
        push(work.init, untyped_expected(work.init));
        return;
    }
    const TypeRef type = type_of(work.init);
    Context& context = context_;
    context.declared.symbols[work.constant.index] = type;
    body_ = work.resume;
}

void Walker::resume(const ExprWork& work) {
    work_.emplace_back(ExprWork{.expr = work.expr,
                                .step = work.step + 1,
                                .expected = work.expected,
                                .site = work.site,
                                .returned = work.returned});
}

void Walker::resume(const StmtWork& work) {
    work_.emplace_back(StmtWork{.stmt = work.stmt, .step = work.step + 1});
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

// error and handed_off go with every type. A view is formed only at its sites, through require_at.
bool Walker::goes_with(TypeRef actual, TypeRef expected) {
    if (actual == expected || is_unknown(kind_of(actual)) || is_unknown(kind_of(expected))) {
        return true;
    }
    const auto [found, added] = accepted_.try_emplace({actual, expected});
    if (added) {
        const Context& context = context_;
        found->second = compatible(context.result.types, actual, expected);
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

void Walker::hand_off(Span at, HandoffReason reason) {
    Context& context = context_;
    context.result.handoffs.push_back(Handoff{.module = body_.module, .at = at, .reason = reason});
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

TypeRef Walker::result_type(TypeRef success, TypeRef failure) {
    if (kind_of(success) == TypeKind::error || kind_of(failure) == TypeKind::error) {
        return of(TypeKind::error);
    }
    Context& context = context_;
    return context.result.types.intern(TypeData{
        .kind = TypeKind::result, .arguments = {success, failure}, .length = {}, .symbol = {}});
}

std::optional<names::DeferReason> Walker::deferred_reason(Span name) const noexcept {
    const Context& context = context_;
    const auto use =
        names::use_at(context.resolution.get().modules[body_.module.index], name.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* deferred = std::get_if<names::Deferred>(&use->outcome);
    return deferred != nullptr ? std::optional{deferred->reason} : std::nullopt;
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
}

std::optional<names::SymbolId> Walker::resolved(Span name) const noexcept {
    const Context& context = context_;
    const auto use =
        names::use_at(context.resolution.get().modules[body_.module.index], name.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* found = std::get_if<names::Resolved>(&use->outcome);
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

bool Walker::names_no_value(Span name) const noexcept {
    return deferred_reason(name) == names::DeferReason::wrong_kind;
}

}  // namespace nex::analysis::detail
