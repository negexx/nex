// The names of a body: the paths of expressions, members, self, struct literals and case patterns
// (spec, Name lookup, Dot lookup and Deferred lookups).
#include "frontend/syntax.hpp"
#include "names/body_walker.hpp"
#include "names/builtins.hpp"
#include "names/context.hpp"
#include "names/declared_types.hpp"
#include "names/lookup.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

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

// The symbol itself, or the end of its chain for a type alias; nullopt for a chain with no end.
[[nodiscard]] std::optional<SymbolId> unaliased(const Context& context, SymbolId type) {
    if (symbol(context.result, type).kind != SymbolKind::type_alias) {
        return type;
    }
    return follow_aliases(context, type).transform([](const AliasEnd& end) { return end.type; });
}

// Whether a call of the symbol converts to a number.
[[nodiscard]] bool is_numeric_type(const Context& context, SymbolId type) {
    const std::optional<SymbolId> end = unaliased(context, type);
    if (!end || symbol(context.result, *end).kind != SymbolKind::builtin_type) {
        return false;
    }
    const auto found =
        std::ranges::find(builtin_types(), symbol(context.result, *end).name, &BuiltinType::name);
    return found != builtin_types().end() && found->numeric;
}

[[nodiscard]] std::optional<SymbolId> resolved_symbol(const Outcome& outcome) noexcept {
    const auto* found = std::get_if<Resolved>(&outcome);
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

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

bool BodyWalker::is_generic(std::string_view name) {
    if (!generics_) {
        const Context& context = context_;
        std::set<std::string_view>& names = generics_.emplace();
        for (const SymbolId generic : body_.types.get().generics) {
            names.insert(symbol(context.result, generic).name);
        }
    }
    return generics_->contains(name);
}

Outcome BodyWalker::visible_member(SymbolId member, Span name) {
    const Context& context = context_;
    if (is_visible(context, member, body_.module)) {
        return Resolved{member};
    }
    const Symbol& hidden = symbol(context.result, member);
    std::vector<RelatedLocation> related;
    if (hidden.name_span) {
        related.push_back(
            RelatedLocation{.span = *hidden.name_span, .message = "declared here without pub"});
    }
    report_here(error(kPrivateItem, std::format("`{}` is private to its module", hidden.name), name,
                      std::move(related)));
    return Failed{};
}

// Locals, then the fields of the self type, the module namespace and the prelude. A generic
// parameter is no value, but it is a name that exists.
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
    if (is_generic(text)) {
        return Deferred{DeferReason::generic_type};
    }
    // The fields of an unknown self type are unknown, and the name may be one of them.
    if (body_.self_value && !body_.self_type) {
        return Deferred{DeferReason::unknown_receiver};
    }
    Diagnostic diagnostic = error(kUnresolvedName, std::format("`{}` is not declared", text), name);
    if (member && symbol(context.result, *member).kind == SymbolKind::method &&
        !symbol(context.result, *member).is_static) {
        diagnostic.help = std::format("write self.{}() to call the method", text);
    }
    report_here(std::move(diagnostic));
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
    report_here(error(kUnresolvedName,
                      member ? std::format("`{}` needs a value of type `{}`", text, owner.name)
                             : std::format("`{}` has no static fn or case `{}`", owner.name, text),
                      name));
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
        if (step.error()) {
            report_here(*step.error());
        }
        return Failed{};
    }
    if (const std::optional<SymbolId> type = unaliased(context, *before)) {
        const SymbolKind kind = symbol(context.result, *type).kind;
        if (kind == SymbolKind::struct_type || kind == SymbolKind::enum_type ||
            kind == SymbolKind::builtin_type) {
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
            !(role.callee && is_numeric_type(context, *before))) {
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
        report_here(
            error(kUnresolvedName, "`self` is declared only in a method with a receiver", name));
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
                     body_.types, UseKind::path, body_.placement);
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
                     UseKind::path, body_.placement);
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
    report_here(error(kUnresolvedName,
                      std::format("`{}` has no case `{}`", symbol(context.result, *type).name,
                                  spelling(context, name)),
                      name));
    record(UseKind::path, id, name, Failed{});
}

}  // namespace nex::names::detail
