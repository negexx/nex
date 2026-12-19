// Members, cases and struct literals (spec, Calls, literals and patterns, Built-in members and
// Deferred lookups of slice 4). What depends on the generic parameters of a struct or enum is
// handed off to slice 6, since nothing is substituted here.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;
using names::SymbolKind;

// The built-in array type, which no type position names.
constexpr std::string_view kArray{"[T; n]"};

[[nodiscard]] const BuiltinShape* shape_named(std::string_view name) noexcept {
    const auto found = std::ranges::find(kBuiltinShapes, name, &BuiltinShape::name);
    return found == kBuiltinShapes.end() ? nullptr : &*found;
}

}  // namespace

std::optional<SymbolId> Walker::owner_of(TypeRef type) const {
    const Context& context = context_;
    const TypeData& data = data_of(type);
    if (data.kind == TypeKind::structure || data.kind == TypeKind::enumeration) {
        return data.symbol;
    }
    if (data.kind == TypeKind::array) {
        return context.queries.builtin(kArray);
    }
    const auto found = std::ranges::find(kBuiltinShapes, data.kind, &BuiltinShape::kind);
    if (found == kBuiltinShapes.end()) {
        return std::nullopt;
    }
    return context.queries.builtin(found->name);
}

bool Walker::substitutes(TypeRef type) const {
    const Context& context = context_;
    const TypeData& data = data_of(type);
    return data.symbol && !data.arguments.empty() && declared_type(context, *data.symbol) != type;
}

// A type shares its parts, so each is looked at once.
bool Walker::mentions_generic(TypeRef type) {
    const auto known = [this](TypeRef at) -> std::optional<bool>& {
        if (at.index >= generic_mentions_.size()) {
            generic_mentions_.resize(at.index + std::size_t{1});
        }
        return generic_mentions_[at.index];
    };
    if (const std::optional<bool> mentions = known(type)) {
        return *mentions;  // before the stack, which allocates
    }
    std::vector<TypeRef> stack{type};
    while (!stack.empty()) {
        const TypeRef at = stack.back();
        if (known(at)) {
            stack.pop_back();
            continue;
        }
        const TypeData& data = data_of(at);
        bool found = data.kind == TypeKind::generic_param;
        bool waits = false;
        for (const TypeRef part : data.arguments) {
            if (const std::optional<bool> mentions = known(part)) {
                found = found || *mentions;
            } else {
                stack.push_back(part);
                waits = true;
            }
        }
        if (!waits) {
            known(at) = found;
            stack.pop_back();
        }
    }
    return known(type).value_or(false);
}

bool Walker::depends(SymbolId declared, std::span<const TypeRef> types,
                     std::optional<TypeRef> result) {
    const auto [at, added] = dependent_.try_emplace(declared);
    if (added) {
        // What the method declares itself is inferred, and a case declares nothing.
        const auto generic = generic_signature(declared);
        const auto foreign = [this, &generic](TypeRef type) {
            return mentions_generic(type) &&
                   (!generic || std::ranges::any_of(mentioned(type), [&generic](TypeRef part) {
                       return !std::ranges::binary_search(generic->get().own, part);
                   }));
        };
        at->second = (result && foreign(*result)) || std::ranges::any_of(types, foreign);
    }
    return at->second;
}

TypeRef Walker::seen(TypeRef declared, bool substituted) {
    return substituted && mentions_generic(declared) ? of(TypeKind::handed_off) : declared;
}

// In the built-in table, T is the element of the receiver and a result with an element is made of
// it.
const BuiltinSignature& Walker::builtin_signature(TypeRef receiver,
                                                  const names::BuiltinMember& member) {
    const auto [at, added] = signatures_.try_emplace({receiver, member.name});
    if (!added) {
        return at->second;
    }
    const auto named = [this, receiver](std::string_view name) {
        const std::vector<TypeRef>& arguments = data_of(receiver).arguments;
        if (name == "T") {
            return arguments.empty() ? of(TypeKind::error) : arguments.front();
        }
        const BuiltinShape* shape = shape_named(name);
        return of(shape == nullptr ? TypeKind::error : shape->kind);
    };
    Context& context = context_;
    const BuiltinShape* made = shape_named(member.result);
    TypeRef result =
        made != nullptr && !member.element.empty()
            ? context.result.types.intern(TypeData{.kind = made->kind,
                                                   .arguments = {named(member.element)},
                                                   .length = {},
                                                   .symbol = {}})
            : named(member.result);
    if (!member.error.empty()) {
        result = result_type(result, named(member.error));
    }
    at->second.result = result;
    for (const std::string_view param : member.params) {
        at->second.params.push_back(named(param));
    }
    return at->second;
}

std::optional<FoundMember> Walker::member(TypeRef receiver, std::string_view name) {
    const Context& context = context_;
    const std::optional<SymbolId> owner = owner_of(receiver);
    const std::optional<SymbolId> found =
        owner ? context.queries.member_of(*owner, name) : std::nullopt;
    if (!found) {
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, *found);
    if (named.kind == SymbolKind::enum_case || named.is_static) {
        return std::nullopt;
    }
    const bool method = named.kind == SymbolKind::method;
    if (!named.module) {
        const auto built_in =
            names::find_builtin_member(names::symbol(context.resolution, *owner).name, name);
        if (!built_in) {
            return std::nullopt;
        }
        return FoundMember{.target = Target{.kind = TargetKind::builtin_member,
                                            .symbol = std::nullopt,
                                            .builtin_member = built_in->name,
                                            .type = {}},
                           .type = builtin_signature(receiver, *built_in).result,
                           .method = method};
    }
    TypeRef type = of(TypeKind::error);
    bool dependent = false;
    if (!method) {
        type = declared_type(context, *found).value_or(type);
        dependent = substitutes(receiver) && mentions_generic(type);
    } else if (const std::optional<Callee> callee = callee_of(*found)) {
        type = callee->result;
        dependent = substitutes(receiver) && depends(*found, callee->params, callee->result);
    }
    return FoundMember{.target = Target{.kind = method ? TargetKind::method : TargetKind::field,
                                        .symbol = found,
                                        .builtin_member = {},
                                        .type = {}},
                       .type = dependent ? of(TypeKind::handed_off) : type,
                       .method = method};
}

std::expected<FoundMember, TypeRef> Walker::value_member(TypeRef receiver, Span name) {
    const Context& context = context_;
    const TypeKind kind = kind_of(receiver);
    // A member of a result is reported by the check of result handling (handling.cpp).
    if (kind == TypeKind::error || kind == TypeKind::result) {
        return std::unexpected{of(TypeKind::error)};
    }
    if (kind == TypeKind::handed_off || kind == TypeKind::generic_param) {
        hand_off(name, HandoffReason::generic_member);
        return std::unexpected{of(TypeKind::handed_off)};
    }
    const std::string_view text = spelling(context, name);
    const std::optional<FoundMember> found = member(receiver, text);
    if (!found) {
        const std::optional<SymbolId> owner = owner_of(receiver);
        if (owner && context.queries.generic_impl_supplies(*owner, text)) {
            hand_off(name, HandoffReason::generic_impl_member);
            return std::unexpected{of(TypeKind::handed_off)};
        }
        missing_member(receiver, name);
        return std::unexpected{of(TypeKind::error)};
    }
    if (found->target.symbol && !context.queries.is_visible(*found->target.symbol, body_.module)) {
        report(kPrivateName, name, std::format("`{}` is private", text));
        return std::unexpected{of(TypeKind::error)};
    }
    if (kind_of(found->type) == TypeKind::handed_off) {
        hand_off(name, HandoffReason::generic_member);
    }
    return *found;
}

void Walker::missing_member(TypeRef type, Span name) {
    const TypeData& data = data_of(type);
    if (first_missing(data.kind, data.symbol, name)) {
        report(kUnresolvedName, name,
               std::format("`{}` has no member `{}`", spell(type), spelling(context_, name)));
    }
}

void Walker::missing_library_member(names::SymbolId type, Span name) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, type);
    if (named.kind == names::SymbolKind::type_alias) {
        const std::optional<TypeRef> written = declared_type(context, type);
        if (written && kind_of(*written) != TypeKind::error) {
            missing_member(*written, name);
        }
        return;
    }
    const auto shape = std::ranges::find(kBuiltinShapes, named.name, &BuiltinShape::name);
    if (shape != kBuiltinShapes.end() && first_missing(shape->kind, std::nullopt, name)) {
        report(kUnresolvedName, name,
               std::format("`{}` has no member `{}`", named.name, spelling(context, name)));
    }
}

bool Walker::first_missing(TypeKind kind, std::optional<names::SymbolId> symbol, Span name) {
    Context& context = context_;
    const auto [at, added] =
        missing_.try_emplace(std::tuple{body_.module.index, kind, symbol, spelling(context, name)},
                             context.reports.size());
    if (added) {
        return true;  // the report is made next, at this index
    }
    // The walk is not in source order everywhere: the first use in the source keeps the report.
    Location& first = context.reports[at->second].diagnostic.primary;
    if (const Span* span = std::get_if<Span>(&first); span != nullptr && name.begin < span->begin) {
        first = name;
    }
    return false;
}

// ----- Members -----

void Walker::expression(const ExprWork& work, const Member& access) {
    if (work.step == 0) {
        resume(work);
        push(access.base);
        return;
    }
    const std::expected<FoundMember, TypeRef> found =
        value_member(type_of(access.base), syntax().span(access.name));
    if (!found) {
        set_type(work.expr, found.error());
        return;
    }
    tables().targets[work.expr.index] = found->target;
    if (found->method) {
        report(kTypeMismatch, span_of(work.expr), "a method can only be called");
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    set_type(work.expr, found->type);
}

// ----- Cases -----

CaseUse Walker::case_of(TypeRef type, SymbolId name) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    CaseUse use{.symbol = name,
                .type = type,
                .payload = {},
                .substituted = substitutes(type),
                .wraps = false};
    if (named.module) {
        use.payload = payload_types(context, name);
        return use;
    }
    // some and ok hold the first argument of the type and err the last; none holds nothing, and
    // neither does a case of void.
    const std::span<const TypeRef> arguments{data_of(type).arguments};
    if (!arguments.empty() && named.name != "none") {
        use.payload = named.name == "err" ? arguments.last(1) : arguments.first(1);
        if (kind_of(use.payload.front()) == TypeKind::void_type) {
            use.payload = {};
        }
    }
    return use;
}

bool Walker::declares_no_payload(SymbolId name) const {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    return named.module ? payload_types(context_, name).empty() : named.name == "none";
}

void Walker::note_generic_case(const CaseUse& use, Span at) {
    if (use.substituted && depends(use.symbol, use.payload)) {
        hand_off(at, HandoffReason::generic_literal);
    }
}

std::expected<CaseUse, TypeRef> Walker::context_case(std::optional<TypeRef> expected, Span name) {
    const Context& context = context_;
    const std::string_view text = spelling(context, name);
    if (expected && kind_of(*expected) == TypeKind::error) {
        return std::unexpected{of(TypeKind::error)};
    }
    if (expected && kind_of(*expected) == TypeKind::handed_off) {
        hand_off(name, HandoffReason::generic_literal);
        return std::unexpected{of(TypeKind::handed_off)};
    }
    if (!expected || !has_cases(kind_of(*expected))) {
        report(kCannotInfer, name, std::format("`.{}` needs an expected enum type", text));
        return std::unexpected{of(TypeKind::error)};
    }
    const std::optional<SymbolId> owner = owner_of(*expected);
    const std::optional<SymbolId> found =
        owner ? context.queries.member_of(*owner, text) : std::nullopt;
    if (!found || names::symbol(context.resolution, *found).kind != SymbolKind::enum_case) {
        missing_member(*expected, name);
        return std::unexpected{of(TypeKind::error)};
    }
    if (!context.queries.is_visible(*found, body_.module)) {
        report(kPrivateName, name, std::format("`{}` is private", text));
        return std::unexpected{of(TypeKind::error)};
    }
    const CaseUse use = case_of(*expected, *found);
    note_generic_case(use, name);
    return use;
}

// The type arguments come from an alias before the case, else from the expected type, else, for
// Option.some alone, from the payload.
std::expected<CaseUse, TypeRef> Walker::path_case(std::optional<TypeRef> expected,
                                                  const SegmentList& segments, SymbolId name) {
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    const Span at = segments.back();
    const std::optional<SymbolId> before =
        segments.size() > 1 ? resolved(segment_at(segments, segments.size() - 2)) : std::nullopt;
    const std::optional<TypeRef> own =
        named.parent && named.module ? declared_type(context, *named.parent) : std::nullopt;

    std::optional<TypeRef> known;
    if (before && names::symbol(context.resolution, *before).kind == SymbolKind::type_alias) {
        known = declared_type(context, *before);
    } else if (expected && owner_of(*expected) == named.parent) {
        known = expected;
    } else if (own && data_of(*own).arguments.empty()) {
        known = own;
    }
    if (known) {
        if (kind_of(*known) == TypeKind::error) {
            return std::unexpected{*known};
        }
        const CaseUse use = case_of(*known, name);
        note_generic_case(use, at);
        return use;
    }

    const std::optional<TypeKind> wanted =
        expected.transform([this](TypeRef type) { return kind_of(type); });
    if (wanted == TypeKind::error) {
        return std::unexpected{of(TypeKind::error)};
    }
    if (wanted == TypeKind::handed_off || named.module) {
        // A generic enum with no type arguments to take.
        hand_off(at, HandoffReason::generic_literal);
        if (!named.module) {
            return std::unexpected{of(TypeKind::handed_off)};
        }
        return CaseUse{.symbol = name,
                       .type = of(TypeKind::handed_off),
                       .payload = payload_types(context, name),
                       .substituted = true,
                       .wraps = false};
    }
    if (named.name == "some") {
        return CaseUse{.symbol = name,
                       .type = of(TypeKind::error),
                       .payload = {},
                       .substituted = false,
                       .wraps = true};
    }
    // none, ok or err in a constant made of literals, which gives them no type arguments.
    if (wanted == TypeKind::untyped_integer || wanted == TypeKind::untyped_float) {
        report(kCannotInfer, at,
               std::format("nothing here gives the type arguments of `{}`", named.name));
        return std::unexpected{of(TypeKind::error)};
    }
    if (!expected) {
        report(kCannotInfer, at,
               std::format("nothing here gives the type arguments of `{}`", named.name));
        return std::unexpected{of(TypeKind::error)};
    }
    // Another type is expected: whoever expects it reports this type, with no argument known.
    const bool is_option = named.name == "none";
    std::vector<TypeRef> arguments(is_option ? 1 : 2, of(TypeKind::error));
    return case_of(context.result.types.intern(
                       TypeData{.kind = is_option ? TypeKind::option : TypeKind::result,
                                .arguments = std::move(arguments),
                                .length = {},
                                .symbol = {}}),
                   name);
}

void Walker::case_value(ExprId expr, const std::expected<CaseUse, TypeRef>& use) {
    if (!use) {
        set_type(expr, use.error());
        return;
    }
    tables().targets[expr.index] = Target{
        .kind = TargetKind::enum_case, .symbol = use->symbol, .builtin_member = {}, .type = {}};
    set_type(expr, use->type);
    const std::size_t arity = use->wraps ? 1 : use->payload.size();
    if (arity != 0) {
        const Context& context = context_;
        report(kTypeMismatch, span_of(expr),
               std::format("`{}` takes {} argument{}",
                           names::symbol(context.resolution, use->symbol).name, arity,
                           arity == 1 ? "" : "s"));
    }
}

void Walker::expression(const ExprWork& work, const ContextCase& name) {
    case_value(work.expr, context_case(work.expected, syntax().span(name.name)));
}

// ----- Struct literals -----

std::optional<SymbolId> Walker::literal_struct(const StructLiteral& literal) const {
    const Context& context = context_;
    const std::optional<SymbolId> named = resolved(syntax().list(literal.path.segments).back());
    const std::optional<SymbolId> type = named ? context.queries.unaliased(*named) : std::nullopt;
    if (!type || names::symbol(context.resolution, *type).kind != SymbolKind::struct_type) {
        return std::nullopt;
    }
    return type;
}

std::vector<std::optional<SymbolId>> Walker::initialized_fields(SymbolId structure,
                                                                const FieldInitList& fields) const {
    const Context& context = context_;
    std::vector<std::optional<SymbolId>> initialized;
    initialized.reserve(fields.size());
    std::set<SymbolId> given;
    for (const FieldInit field : fields) {
        std::optional<SymbolId> found =
            context.queries.member_of(structure, spelling(context, field.name));
        if (found && (names::symbol(context.resolution, *found).kind != SymbolKind::field ||
                      !given.insert(*found).second)) {
            found.reset();
        }
        initialized.push_back(found);
    }
    return initialized;
}

bool Walker::has_default(SymbolId field) const {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, field);
    const auto* id = std::get_if<MemberId>(&named.site);
    if (!named.module || id == nullptr) {
        return false;
    }
    const auto* declared = std::get_if<Field>(&tree(context, *named.module).member(*id).data);
    return declared != nullptr && declared->default_value.has_value();
}

const std::vector<SymbolId>& Walker::required_fields(SymbolId structure) {
    const auto [at, added] = required_.try_emplace(structure);
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, structure);
    const auto* id = std::get_if<StructId>(&named.site);
    if (!added || !named.module || id == nullptr) {
        return at->second;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    for (const MemberId member : declaring.list(declaring.struct_decl(*id).members)) {
        const auto* field = std::get_if<Field>(&declaring.member(member).data);
        if (field == nullptr || field->default_value) {
            continue;
        }
        if (const auto symbol =
                context.queries.declared(*named.module, SymbolKind::field, member)) {
            at->second.push_back(*symbol);
        }
    }
    return at->second;
}

void Walker::expression(const ExprWork& work, const StructLiteral& literal) {
    if (work.step == 0) {
        begin_literal(work, literal);
    } else {
        finish_literal(work, literal);
    }
}

void Walker::literal_of_no_struct(const ExprWork& work, const StructLiteral& literal) {
    const Context& context = context_;
    const Span last = syntax().list(literal.path.segments).back();
    const FieldInitList fields = syntax().list(literal.fields);
    TypeRef type = of(TypeKind::error);
    if (names_no_value(last)) {
        report(kBadLiteral, span_of(work.expr),
               std::format("`{}` is not a struct", spelling(context, last)));
    } else if (deferred_reason(last) == names::DeferReason::generic_type) {
        hand_off(span_of(work.expr), HandoffReason::generic_literal);
        type = of(TypeKind::handed_off);
    }
    set_type(work.expr, type);
    for (std::size_t index = fields.size(); index-- > 0;) {
        push(fields[static_cast<std::ptrdiff_t>(index)].value, type);
    }
}

// NX0407 for a literal of no struct, and for a missing, unknown or repeated field. The type
// arguments of a generic struct come from an alias, else from the expected type.
void Walker::begin_literal(const ExprWork& work, const StructLiteral& literal) {
    const Context& context = context_;
    const Span last = syntax().list(literal.path.segments).back();
    const std::optional<SymbolId> structure = literal_struct(literal);
    const std::optional<TypeRef> own =
        structure ? declared_type(context, *structure) : std::nullopt;
    const FieldInitList fields = syntax().list(literal.fields);
    if (!structure || !own) {
        literal_of_no_struct(work, literal);
        return;
    }

    TypeRef type = *own;
    const bool generic = !data_of(*own).arguments.empty();
    const std::optional<SymbolId> named = resolved(last);
    if (named && names::symbol(context.resolution, *named).kind == SymbolKind::type_alias) {
        type = declared_type(context, *named).value_or(of(TypeKind::error));
    } else if (generic) {
        const bool given = work.expected && owner_of(*work.expected) == structure;
        type = given ? *work.expected : of(TypeKind::handed_off);
    }
    const bool substituted = generic && type != *own;
    if (substituted && kind_of(type) != TypeKind::error) {
        hand_off(span_of(work.expr), HandoffReason::generic_literal);
    }
    set_type(work.expr, type);

    const std::vector<std::optional<SymbolId>> initialized = initialized_fields(*structure, fields);
    bool complete = true;
    std::set<SymbolId> required_given;
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const FieldInit field = fields[static_cast<std::ptrdiff_t>(index)];
        const std::optional<SymbolId> target = initialized[index];
        if (!target) {
            complete = false;
            report(kBadLiteral, field.name,
                   std::format("`{}` is an unknown field or is given twice",
                               spelling(context, field.name)));
        } else if (!has_default(*target)) {
            required_given.insert(*target);
        }
    }
    // A field that is missing beside a wrong one is most likely the same mistake.
    const std::vector<SymbolId>& required = required_fields(*structure);
    if (complete && required_given.size() < required.size()) {
        const auto missing = std::ranges::find_if(
            required, [&](SymbolId field) { return !required_given.contains(field); });
        report(kBadLiteral, span_of(work.expr),
               std::format("the field `{}` is missing",
                           names::symbol(context.resolution, *missing).name));
    }

    resume(work);
    for (std::size_t index = fields.size(); index-- > 0;) {
        TypeRef expected = of(TypeKind::error);
        if (const std::optional<SymbolId> target = initialized[index]) {
            expected = seen(declared_type(context, *target).value_or(expected), substituted);
        }
        push(fields[static_cast<std::ptrdiff_t>(index)].value, expected);
    }
}

void Walker::finish_literal(const ExprWork& work, const StructLiteral& literal) {
    const Context& context = context_;
    const std::optional<SymbolId> structure = literal_struct(literal);
    const std::optional<TypeRef> own =
        structure ? declared_type(context, *structure) : std::nullopt;
    if (!structure || !own) {
        return;
    }
    const bool substituted = !data_of(*own).arguments.empty() && type_of(work.expr) != *own;
    const FieldInitList fields = syntax().list(literal.fields);
    const std::vector<std::optional<SymbolId>> initialized = initialized_fields(*structure, fields);
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const std::optional<SymbolId> target = initialized[index];
        if (!target) {
            continue;
        }
        const ExprId value = fields[static_cast<std::ptrdiff_t>(index)].value;
        const TypeRef declared = declared_type(context, *target).value_or(of(TypeKind::error));
        require(type_of(value), seen(declared, substituted), span_of(value), kTypeMismatch);
    }
}

}  // namespace nex::analysis::detail
