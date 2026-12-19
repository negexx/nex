#include "names/messages.hpp"

#include "frontend/syntax_codes.hpp"
#include "names/context.hpp"
#include "names/name_codes.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::names::detail {

namespace {

[[nodiscard]] Diagnostic with_declared_here(Diagnostic diagnostic, const Context& context,
                                            SymbolId declared) {
    if (const std::optional<Span> span = symbol(context.result, declared).name_span) {
        diagnostic.related.push_back(
            RelatedLocation{.span = *span, .message = "declared here without pub"});
    }
    return diagnostic;
}

[[nodiscard]] Diagnostic format_duplicate(const Context& context, const Pending& pending) {
    const Symbol& repeated = symbol(context.result, pending.owner);
    // A member belongs to its type and not to a scope.
    const bool is_member = repeated.kind == SymbolKind::field ||
                           repeated.kind == SymbolKind::method ||
                           repeated.kind == SymbolKind::enum_case;
    // The first declaration of a member is the one that holds the name once every stage is done:
    // an impl method in an earlier place replaces the member that held it when the repeat was
    // found, and the repeat must not name one that is itself a duplicate by then.
    SymbolId first = pending.subject;
    if (is_member && repeated.parent) {
        if (const std::optional<SymbolId> holder =
                member_of(context, *repeated.parent, repeated.name)) {
            first = *holder;
        }
    }
    const Symbol& kept = symbol(context.result, first);
    std::vector<RelatedLocation> related;
    if (kept.name_span) {
        related.push_back(
            RelatedLocation{.span = *kept.name_span, .message = "first declared here"});
    }
    std::string message =
        is_member && repeated.parent
            ? std::format("`{}` is already a member of `{}`", repeated.name,
                          symbol(context.result, *repeated.parent).name)
            : std::format("`{}` is already declared in this scope", repeated.name);
    return error(kDuplicateDeclaration, std::move(message), pending.primary, std::move(related));
}

}  // namespace

Diagnostic format_pending(const Context& context, const Pending& pending) {
    using enum PendingKind;
    const std::string_view text = pending.text;
    const Span at = pending.primary;
    const auto owner = [&context, &pending] -> const std::string& {
        return symbol(context.result, pending.owner).name;
    };
    switch (pending.kind) {
        case needs_value_of_type:
            return error(kUnresolvedName,
                         std::format("`{}` needs a value of type `{}`", text, owner()), at);
        case no_static_or_case:
            return error(kUnresolvedName,
                         std::format("`{}` has no static fn or case `{}`", owner(), text), at);
        case not_a_module:
            return error(kUnresolvedName,
                         std::format("`{}` is not a module, so it has no `{}`", owner(), text), at);
        case no_module_item:
            return error(kUnresolvedName,
                         std::format("module `{}` has no item `{}`", owner(), text), at);
        case no_case:
            return error(kUnresolvedName, std::format("`{}` has no case `{}`", owner(), text), at);
        case no_member:
            return error(kUnresolvedName, std::format("`{}` has no member `{}`", owner(), text),
                         at);
        case is_a_case:
            return error(kUnresolvedName, std::format("`{}` is a case and needs its type", text),
                         at);
        case is_static_fn:
            return error(kUnresolvedName,
                         std::format("`{}` is a static fn and takes no receiver", text), at);
        case not_declared:
            return error(kUnresolvedName, std::format("`{}` is not declared", text), at);
        case not_declared_method:
            return error(kUnresolvedName, std::format("`{}` is not declared", text), at, {},
                         std::format("write self.{}() to call the method", text));
        case self_outside_method:
            return error(kUnresolvedName, "`self` is declared only in a method with a receiver",
                         at);
        case no_module_path:
            return error(kUnresolvedName, std::format("module `{}` does not exist", text), at);
        case unknown_attribute:
            return error(kUnresolvedName, std::format("unknown attribute `@{}`", text), at);
        case not_a_type:
            return error(kUnresolvedName, std::format("`{}` is not a type", text), at);
        case private_member:
            return with_declared_here(
                error(kPrivateItem, std::format("`{}` is private to its module", owner()), at),
                context, pending.owner);
        case private_module_item:
            return with_declared_here(
                error(kPrivateItem, std::format("`{}` is private to module `{}`", text, owner()),
                      at),
                context, pending.subject);
        case duplicate:
            return format_duplicate(context, pending);
    }
    std::unreachable();  // every kind returns above
}

Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out) {
    return Diagnostic{
        .code = kErrorsNotReported,
        .severity = Severity::note,
        .message = left_out == 1 ? std::string{"1 further error was not reported"}
                                 : std::format("{} further errors were not reported", left_out),
        .primary = first_left_out,
        .related = {},
        .help = std::nullopt,
    };
}

}  // namespace nex::names::detail
