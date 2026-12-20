// The names of a body: the paths of expressions, members, self, struct literals and case patterns
// (spec, Name lookup, Dot lookup and Deferred lookups).
#include "frontend/syntax.hpp"
#include "names/body_walker.hpp"
#include "names/context.hpp"
#include "names/declared_types.hpp"
#include "names/lookup.hpp"
#include "names/name_codes.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

constexpr std::string_view kSelf{"self"};

// A symbol that a type position may hold.
[[nodiscard]] constexpr bool is_type(SymbolKind kind) noexcept {
    using enum SymbolKind;
    return kind == struct_type || kind == enum_type || kind == interface || kind == type_alias ||
           kind == builtin_type || kind == generic_param;
}

// A symbol that is no value by itself: a type, a module or a constraint.
[[nodiscard]] constexpr bool is_no_value(SymbolKind kind) noexcept {
    return is_type(kind) || kind == SymbolKind::module || kind == SymbolKind::constraint;
}

[[nodiscard]] constexpr std::optional<SymbolId> resolved_symbol(const Outcome& outcome) noexcept {
    const auto* found = std::get_if<Resolved>(&outcome);
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

constexpr Outcome kResolvedThree{Resolved{.symbol = {.index = 3}}};
constexpr Outcome kFailedOutcome{Failed{}};
static_assert(resolved_symbol(kResolvedThree) == SymbolId{.index = 3} &&
              !resolved_symbol(kFailedOutcome));

}  // namespace

void BodyWalker::record(UseKind kind, DeferredNode node, Span name, Outcome outcome) {
    Context& context = context_;
    if (const auto* deferred = std::get_if<Deferred>(&outcome)) {
        defer(context, body_.module, kind, node, name, deferred->reason);
    } else {
        record_use(context, body_.module, kind, name, outcome);
    }
}

void BodyWalker::report_here(Diagnostic diagnostic) {
    Context& context = context_;
    report(context, body_.module, std::move(diagnostic), body_.placement);
}

void BodyWalker::report_here(const Pending& pending) {
    Context& context = context_;
    report(context, body_.module, pending, body_.placement);
}

bool BodyWalker::is_generic(std::string_view name) const {
    const Context& context = context_;
    return context.tables->generic_scopes.find(body_.types, name).has_value();
}

ValueScope BodyWalker::value_scope() const {
    return ValueScope{.locals = scopes_,
                      .self_type = body_.self_value ? body_.self_type : std::nullopt};
}

Outcome BodyWalker::visible_member(SymbolId member, Span name) {
    Context& context = context_;
    return detail::visible_member(context, body_.module, member, name, body_.placement);
}

// Locals, then the fields of the self type, the generic parameters, the module namespace and the
// prelude. A generic parameter is no value, but it is a name that exists, and it is declared nearer
// than a module item, as in a type position.
Outcome BodyWalker::first_name(Span name) {
    const Context& context = context_;
    const std::string_view text = spelling(context, name);
    if (const std::optional<SymbolId> local = scopes_.find(text)) {
        return Resolved{*local};
    }
    std::optional<SymbolId> member;  // of the self type, where there is a receiver
    if (body_.self_value && body_.self_type) {
        member = member_of(context, *body_.self_type, text);
    }
    if (member && symbol(context.result, *member).kind == SymbolKind::field) {
        return visible_member(*member, name);
    }
    if (is_generic(text)) {
        return Deferred{DeferReason::generic_type};
    }
    if (const std::optional<SymbolId> binding = module_binding(context, body_.module, text)) {
        const Symbol& bound = symbol(context.result, *binding);
        if (bound.kind != SymbolKind::import_binding) {
            return Resolved{*binding};
        }
        if (!bound.target) {
            return Failed{};
        }
        return Resolved{*bound.target};
    }
    if (const std::optional<SymbolId> built_in = prelude(context, text, body_.in_test)) {
        return Resolved{*built_in};
    }
    // The fields of an unknown self type are unknown, and the name may be one of them.
    if (body_.self_value && !body_.self_type) {
        return Deferred{DeferReason::unknown_receiver};
    }
    const bool is_method = member && symbol(context.result, *member).kind == SymbolKind::method &&
                           !symbol(context.result, *member).is_static;
    report_here(
        Pending{.kind = is_method ? PendingKind::not_declared_method : PendingKind::not_declared,
                .primary = name,
                .owner = {},
                .subject = {},
                .text = text});
    return Failed{};
}

// A static method or a case of a type. Whatever else is named is NX0301, unless a later rule or
// slice has the answer.
Outcome BodyWalker::type_member(SymbolId type, Span name, Role role) {
    const Context& context = context_;
    const std::string_view text = spelling(context, name);
    const Symbol& owner = symbol(context.result, type);
    const std::optional<SymbolId> member = member_of(context, type, text);
    if (member) {
        const Symbol& found = symbol(context.result, *member);
        if (found.kind == SymbolKind::enum_case ||
            (found.kind == SymbolKind::method && found.is_static)) {
            return visible_member(*member, name);
        }
    } else if (generic_impl_supplies(context, type, text)) {
        return Deferred{DeferReason::generic_type};
    } else if (owner.kind == SymbolKind::builtin_type) {
        return Deferred{DeferReason::library_member};
    }
    // An unknown case under throw is NX0503.
    if (role.thrown && owner.kind == SymbolKind::enum_type) {
        return Deferred{DeferReason::later_rule};
    }
    report_here(
        Pending{.kind = member ? PendingKind::needs_value_of_type : PendingKind::no_static_or_case,
                .primary = name,
                .owner = type,
                .subject = {},
                .text = text});
    return Failed{};
}

Outcome BodyWalker::next_name(std::optional<SymbolId> before, Span name, Role role) {
    Context& context = context_;
    if (!before) {
        return Deferred{DeferReason::unknown_receiver};
    }
    if (symbol(context.result, *before).kind == SymbolKind::module) {
        const Step step = module_step(context, body_.module, *before, name);
        if (step) {
            return Resolved{*step};
        }
        if (const std::optional<Pending>& rejection = step.error()) {
            report_here(*rejection);
        }
        return Failed{};
    }
    if (const std::optional<SymbolId> type = unaliased(context, *before)) {
        const SymbolKind kind = symbol(context.result, *type).kind;
        // An interface named as a type has its signatures as members, like any other type. Only a
        // value of interface type defers its members (lookup_value_member).
        if (kind == SymbolKind::struct_type || kind == SymbolKind::enum_type ||
            kind == SymbolKind::interface || kind == SymbolKind::builtin_type) {
            return type_member(*type, name, role);
        }
    }
    // A value: only values have a known type, so anything else is an unknown receiver.
    const std::optional<KnownType> receiver = context.symbol_types[before->index];
    return lookup_value_member(context, body_.module, receiver, spelling(context, name), name,
                               body_.placement);
}

// Left to right. A failed segment ends the path, and every one after a deferred one is deferred.
void BodyWalker::path_expression(ExprId id, const PathExpr& node, Role role) {
    const Context& context = context_;
    const auto segments = tree(context, body_.module).list(node.path.segments);
    std::optional<SymbolId> before;
    std::size_t index = 0;
    for (const Span name : segments) {
        const bool last = index + 1 == segments.size();
        // Only the last segment of a thrown path names the case.
        Outcome outcome =
            index == 0 ? first_name(name)
                       : next_name(before, name, {.callee = false, .thrown = last && role.thrown});
        ++index;
        before = resolved_symbol(outcome);
        if (last && before && is_no_value(symbol(context.result, *before).kind) &&
            !(role.callee && names_scalar_type(context, *before))) {
            outcome = Deferred{DeferReason::wrong_kind};
            before.reset();
        }
        record(UseKind::path, id, name, outcome);
        if (std::holds_alternative<Failed>(outcome)) {
            return;
        }
    }
    BodyFacts& facts = facts_;
    facts.expr_symbols[id.index] = before;
}

void BodyWalker::member_expression(ExprId id, const Member& node) {
    Context& context = context_;
    BodyFacts& facts = facts_;
    const Span name = tree(context, body_.module).span(node.name);
    const Outcome outcome =
        lookup_value_member(context, body_.module, facts.expr_types[node.base.index],
                            spelling(context, name), name, body_.placement);
    facts.expr_symbols[id.index] = resolved_symbol(outcome);
    record(UseKind::member, id, name, outcome);
}

void BodyWalker::self_expression(ExprId id) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, body_.module);
    const Span name = syntax.span(syntax.expr(id).span);
    if (!body_.self_value) {
        report_here(Pending{.kind = PendingKind::self_outside_method,
                            .primary = name,
                            .owner = {},
                            .subject = {},
                            .text = kSelf});
        record(UseKind::self_value, id, name, Failed{});
        return;
    }
    BodyFacts& facts = facts_;
    facts.expr_symbols[id.index] = body_.self_value;
    record(UseKind::self_value, id, name, Resolved{*body_.self_value});
}

// The path is read as a type, so a local does not hide it. The values are walked whatever it names.
void BodyWalker::struct_literal(ExprId id, const StructLiteral& node) {
    Context& context = context_;
    const SyntaxTree& syntax = tree(context, body_.module);
    for (const FieldInit field : syntax.list(node.fields) | std::views::reverse) {
        work_.emplace_back(EnterExpr{.expr = field.value, .role = {}});
    }
    const std::optional<PathEnd> end =
        look_up_path(context, body_.module, node.path, syntax.list(node.path.segments).size(),
                     body_.types, UseKind::path, body_.placement, value_scope());
    if (!end) {
        return;
    }
    const std::optional<SymbolId> type = unaliased(context, end->symbol);
    std::optional<SymbolId> structure;
    Outcome outcome = Resolved{end->symbol};
    if (!type) {
        outcome = Deferred{DeferReason::later_rule};  // a cycle of aliases
    } else if (symbol(context.result, *type).kind == SymbolKind::generic_param) {
        outcome = Deferred{DeferReason::generic_type};
    } else if (symbol(context.result, *type).kind != SymbolKind::struct_type) {
        outcome = Deferred{DeferReason::wrong_kind};
    } else {
        structure = type;
    }
    record(UseKind::path, id, end->name, outcome);
    BodyFacts& facts = facts_;
    facts.expr_symbols[id.index] = structure;
    for (const FieldInit field : syntax.list(node.fields)) {
        if (!structure) {
            record(UseKind::literal_field, id, field.name, Deferred{DeferReason::unknown_receiver});
            continue;
        }
        const std::optional<SymbolId> member =
            member_of(context, *structure, spelling(context, field.name));
        // An unknown field is NX0407, as a repeated one is.
        record(UseKind::literal_field, id, field.name,
               member && symbol(context.result, *member).kind == SymbolKind::field
                   ? visible_member(*member, field.name)
                   : Outcome{Deferred{DeferReason::later_rule}});
    }
}

// The path before the case is read as a type, and the last segment must be one of its cases.
void BodyWalker::case_pattern(PatternId id, const CasePattern& node) {
    Context& context = context_;
    const auto segments = tree(context, body_.module).list(node.path.segments);
    const Span name = segments.back();
    if (node.leading_dot) {
        record(UseKind::context_case, id, name, Deferred{DeferReason::leading_dot_case});
        return;
    }
    const std::optional<PathEnd> end =
        look_up_path(context, body_.module, node.path, segments.size() - 1, body_.types,
                     UseKind::path, body_.placement, value_scope());
    if (!end) {
        return;
    }
    if (!is_type(symbol(context.result, end->symbol).kind)) {
        report_here(error(kUnresolvedName,
                          std::format("`{}` is not a type", spelling(context, end->name)),
                          end->name));
        record(UseKind::path, id, end->name, Failed{});
        return;
    }
    const std::optional<SymbolId> type = unaliased(context, end->symbol);
    if (type && symbol(context.result, *type).kind == SymbolKind::generic_param) {
        record(UseKind::path, id, end->name, Deferred{DeferReason::generic_type});
        record(UseKind::path, id, name, Deferred{DeferReason::unknown_receiver});
        return;
    }
    record(UseKind::path, id, end->name, Resolved{end->symbol});
    if (!type) {
        record(UseKind::path, id, name, Deferred{DeferReason::unknown_receiver});
        return;
    }
    const std::optional<SymbolId> member = member_of(context, *type, spelling(context, name));
    if (member && symbol(context.result, *member).kind == SymbolKind::enum_case) {
        record(UseKind::path, id, name, visible_member(*member, name));
        return;
    }
    // The library slices define the other members of a built-in type.
    if (!member && symbol(context.result, *type).kind == SymbolKind::builtin_type) {
        record(UseKind::path, id, name, Deferred{DeferReason::library_member});
        return;
    }
    report_here(Pending{.kind = PendingKind::no_case,
                        .primary = name,
                        .owner = *type,
                        .subject = {},
                        .text = spelling(context, name)});
    record(UseKind::path, id, name, Failed{});
}

}  // namespace nex::names::detail
