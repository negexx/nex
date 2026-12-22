// Members, cases and struct literals (spec, Calls, literals and patterns, Built-in members and
// Deferred lookups of slice 4). Members and cases have the type arguments of their type, and a
// literal or a case of a generic type with none to take infers them (slice 6 spec, Generic types).
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conformance.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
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

[[nodiscard]] const BuiltinShape* shape_named(std::string_view name) noexcept {
    const auto found = std::ranges::find(kBuiltinShapes, name, &BuiltinShape::name);
    return found == kBuiltinShapes.end() ? nullptr : &*found;
}

}  // namespace

std::optional<SymbolId> Walker::owner_of(TypeRef type) const { return type_owner(context_, type); }

bool Walker::substitutes(TypeRef type) const {
    const Context& context = context_;
    const TypeData& data = data_of(type);
    return data.symbol && data.arguments != ListRef{} &&
           declared_type(context, *data.symbol) != type;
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
        if (name == "T") {
            return type_table().arity(receiver) == 0 ? of(TypeKind::error)
                                                     : type_table().argument(receiver, 0);
        }
        const BuiltinShape* shape = shape_named(name);
        return of(shape == nullptr ? TypeKind::error : shape->kind);
    };
    Context& context = context_;
    const BuiltinShape* made = shape_named(member.result);
    TypeRef result{};
    if (made != nullptr && !member.element.empty()) {
        const ListRef element = context.result.types.list(std::array{named(member.element)});
        result = context.result.types.intern(
            TypeData{.kind = made->kind, .arguments = element, .length = {}, .symbol = {}});
    } else {
        result = named(member.result);
    }
    if (!member.error.empty()) {
        result = result_type(result, named(member.error));
    }
    at->second.result = result;
    for (const std::string_view param : member.params) {
        at->second.params.push_back(named(param));
    }
    return at->second;
}

namespace {

// Adds a method of the name to what the constraints before it gave: the first stays, and another
// with a signature that differs from it makes a conflict.
void note_method(Context& context, ConstraintLookup& lookup, SymbolId method) {
    if (!lookup.found) {
        lookup.found = method;
    } else if (*lookup.found != method && !same_signature(context, *lookup.found, method)) {
        lookup.conflict = true;
    }
}

// The method of the name, static or not, that the interfaces give, in the order written: each is
// asked for the one member of that name.
ConstraintLookup search_constraints(Context& context, std::span<const SymbolId> interfaces,
                                    std::string_view name, bool is_static) {
    ConstraintLookup lookup;
    for (const SymbolId interface : interfaces) {
        // A signature that repeats a name is no member.
        const std::optional<SymbolId> method = context.queries.member_of(interface, name);
        if (!method) {
            continue;
        }
        const names::Symbol& named = names::symbol(context.resolution, *method);
        if (named.kind == SymbolKind::method && named.is_static == is_static) {
            note_method(context, lookup, *method);
        }
    }
    return lookup;
}

// The same answers as search_constraints gives, for every name, from one reading of the methods.
ConstraintMethods constraint_methods(Context& context, std::span<const SymbolId> interfaces) {
    ConstraintMethods methods;
    for (const SymbolId interface : interfaces) {
        for (const SymbolId method : context.queries.interface_methods(interface)) {
            const names::Symbol& named = names::symbol(context.resolution, method);
            const std::pair key{std::string_view{named.name}, named.is_static};
            note_method(context, methods[key], method);
        }
    }
    return methods;
}

}  // namespace

// A name is looked for in each constraint, which costs the number of constraints, and the answer is
// kept. Once that has cost a parameter more than its constraints have methods, those are listed
// and every later name is found in the list. So a parameter costs at most about twice the cheaper
// of the two, whether it has many constraints and asks for many names, or has one large interface
// and asks for one.
ConstraintLookup Walker::constraint_lookup(SymbolId parameter, std::string_view name,
                                           bool is_static) {
    Context& context = context_;
    const std::vector<SymbolId>& interfaces = constraints_of(context, parameter).interfaces;
    const auto [state, first] = constraint_scans_.try_emplace(parameter);
    ConstraintScans& scans = state->second;
    if (first) {
        for (const SymbolId interface : interfaces) {
            const auto [size, uncounted] = interface_sizes_.try_emplace(interface);
            if (uncounted) {
                size->second = context.queries.interface_methods(interface).size();
            }
            scans.methods += size->second;
        }
    }
    if (!scans.listed && scans.scanned > scans.methods) {
        scans.listed = constraint_methods(context, interfaces);
    }
    if (scans.listed) {
        const auto found = scans.listed->find(std::pair{name, is_static});
        return found == scans.listed->end() ? ConstraintLookup{} : found->second;
    }
    const auto [kept, added] = constrained_.try_emplace(std::tuple{parameter, name, is_static});
    if (added) {
        kept->second = search_constraints(context, interfaces, name, is_static);
        scans.scanned += interfaces.size();
    }
    return kept->second;
}

// The methods of the interfaces that the parameter declares.
std::optional<FoundMember> Walker::constraint_member(TypeRef parameter, std::string_view name,
                                                     bool is_static, std::optional<Span> at) {
    Context& context = context_;
    const TypeData& data = data_of(parameter);
    if (data.kind != TypeKind::generic_param || !data.symbol) {
        return std::nullopt;
    }
    const ConstraintLookup lookup = constraint_lookup(*data.symbol, name, is_static);
    if (!lookup.found || lookup.conflict) {
        if (at && lookup.conflict) {
            report(kTypeMismatch, *at,
                   std::format("the constraints of `{}` give `{}` with different signatures",
                               spell(parameter), name));
        } else if (at) {
            missing_member(parameter, *at);
        }
        return std::nullopt;
    }
    const auto held = context.declared.interface_methods.find(*lookup.found);
    TypeRef type = of(TypeKind::error);
    if (held != context.declared.interface_methods.end()) {
        const FnTypes& types = held->second;
        type = types.throws ? result_type(types.result, *types.throws) : types.result;
    }
    return FoundMember{.target = Target{.kind = TargetKind::method,
                                        .symbol = lookup.found,
                                        .builtin_member = {},
                                        .type = {}},
                       .type = type,
                       .method = true};
}

std::optional<TypeRef> Walker::generic_named(Span name) {
    const Context& context = context_;
    const std::optional<SymbolId> scope = body_.function ? body_.function : body_.owner;
    if (!scope) {
        return std::nullopt;
    }
    if (scope_function_ != scope) {
        scope_function_ = scope;
        scope_names_.clear();
        // The parameters of the struct first, so that those of the function hide them.
        if (const auto signature = generic_signature(*scope)) {
            const auto add = [this, &context](TypeRef parameter) {
                if (const std::optional<SymbolId> symbol = data_of(parameter).symbol) {
                    scope_names_.insert_or_assign(names::symbol(context.resolution, *symbol).name,
                                                  parameter);
                }
            };
            if (signature->get().owner) {
                std::ranges::for_each(signature->get().owner->get().own, add);
            }
            std::ranges::for_each(signature->get().own, add);
        }
    }
    const auto found = scope_names_.find(spelling(context, name));
    return found == scope_names_.end() ? std::nullopt : std::optional{found->second};
}

void Walker::record_constraint_use(ExprId at, SymbolId method, TypeRef parameter,
                                   ListRef arguments) {
    tables().generic_uses.insert_or_assign(
        at.index, GenericUse{.declaration = method,
                             .type_arguments = type_table().list(std::array{parameter}),
                             .arguments = arguments});
}

std::optional<FoundMember> Walker::member(TypeRef receiver, std::string_view name) {
    const Context& context = context_;
    if (kind_of(receiver) == TypeKind::generic_param) {
        return constraint_member(receiver, name, false);
    }
    const std::optional<SymbolId> owner = owner_of(receiver);
    const std::optional<SymbolId> found =
        owner ? context.queries.member_of(*owner, name) : std::nullopt;
    if (!found) {
        return exact_member(receiver, name);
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
    if (!method) {
        type = member_type(receiver, *found);
    } else if (const std::optional<Callee> callee = callee_of(*found)) {
        type = callee->result;
        if (callee->generic && callee->generic->get().owner &&
            type_table().mentions_generic(type)) {
            const GenericSignature& signature = callee->generic->get();
            const Inference of_receiver{.signature = signature,
                                        .state = receiver_state(signature, receiver)};
            // The method's own parameters stay as they are: no call has inferred them.
            type = substitute(of_receiver, type, Unbound::kept);
        }
    }
    return FoundMember{.target = Target{.kind = method ? TargetKind::method : TargetKind::field,
                                        .symbol = found,
                                        .builtin_member = {},
                                        .type = {}},
                       .type = type,
                       .method = method};
}

std::optional<FoundMember> Walker::exact_member(TypeRef receiver, std::string_view name) {
    const Context& context = context_;
    const auto found = context.declared.exact_methods.find({receiver, name});
    if (found == context.declared.exact_methods.end() ||
        names::symbol(context.resolution, found->second).is_static) {
        return std::nullopt;
    }
    const std::optional<Callee> callee = callee_of(found->second);
    return FoundMember{.target = Target{.kind = TargetKind::method,
                                        .symbol = found->second,
                                        .builtin_member = {},
                                        .type = {}},
                       .type = callee ? callee->result : of(TypeKind::error),
                       .method = true};
}

bool Walker::exact_may_supply(TypeRef receiver, std::string_view name) {
    const Context& context = context_;
    return std::ranges::any_of(context.declared.exact_methods, [&](const auto& entry) {
        return entry.first.second == name && type_table().compatible(receiver, entry.first.first);
    });
}

std::optional<SymbolId> Walker::exact_static(SymbolId type, std::string_view name) const {
    const Context& context = context_;
    if (names::symbol(context.resolution, type).kind != SymbolKind::type_alias) {
        return std::nullopt;
    }
    const std::optional<TypeRef> aliased = declared_type(context, type);
    if (!aliased) {
        return std::nullopt;
    }
    const auto found = context.declared.exact_methods.find({*aliased, name});
    if (found == context.declared.exact_methods.end() ||
        !names::symbol(context.resolution, found->second).is_static) {
        return std::nullopt;
    }
    return found->second;
}

std::expected<FoundMember, TypeRef> Walker::value_member(TypeRef receiver, Span name) {
    const Context& context = context_;
    const TypeKind kind = kind_of(receiver);
    // A member of a result is reported by the check of result handling (handling.cpp).
    if (kind == TypeKind::error || kind == TypeKind::result) {
        return std::unexpected{of(TypeKind::error)};
    }
    // The type of what a use has not solved yet is not known, so nothing of it is looked up: the
    // member is not solved either, and the end of the use reports what nothing solves (NX0405).
    if (kind == TypeKind::handed_off) {
        return std::unexpected{unsolved()};
    }
    const std::string_view text = spelling(context, name);
    if (kind == TypeKind::generic_param) {
        // What the constraints of a type parameter give, and nothing else: they report the rest.
        if (const std::optional<FoundMember> given =
                constraint_member(receiver, text, false, name)) {
            return *given;
        }
        return std::unexpected{of(TypeKind::error)};
    }
    const std::optional<FoundMember> found = member(receiver, text);
    if (!found) {
        // What an unsolved part of the receiver is decides which impl it has.
        if (type_table().has_handed_off(receiver) && exact_may_supply(receiver, text)) {
            return std::unexpected{unsolved()};
        }
        missing_member(receiver, name);
        return std::unexpected{of(TypeKind::error)};
    }
    if (found->target.symbol && !context.queries.is_visible(*found->target.symbol, body_.module)) {
        report(kPrivateName, name, std::format("`{}` is private", text));
        return std::unexpected{of(TypeKind::error)};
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
    if (context.muted != 0) {
        return true;  // the report is held, and its index is not that of a report
    }
    const auto [at, added] =
        missing_.try_emplace(std::tuple{body_.module.index, kind, symbol, spelling(context, name)},
                             context.reports.size());
    if (added) {
        return true;  // the report is made next, at this index
    }
    // The walk is not in source order everywhere: the first use in the source keeps the report.
    Span& first = context.reports[at->second].at;
    if (name.begin < first.begin) {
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

CaseUse Walker::case_of(TypeRef type, SymbolId name, std::size_t given) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    CaseUse use{.symbol = name, .type = type, .payload = {}, .wraps = false};
    if (named.module) {
        use.payload = case_payload(type, name, given);
        return use;
    }
    // some and ok hold the first argument of the type and err the last; none holds nothing, and
    // neither does a case of void.
    const std::size_t arity = type_table().arity(type);
    if (arity != 0 && named.name != "none") {
        const bool last = named.name == "err";
        const auto [at, added] = case_arguments_.try_emplace({type, last});
        if (added) {
            at->second = type_table().argument(type, last ? arity - 1 : 0);
        }
        if (kind_of(at->second) != TypeKind::void_type) {
            use.payload = std::span{&at->second, 1};
        }
    }
    return use;
}

std::span<const TypeRef> Walker::case_payload(TypeRef type, SymbolId name, std::size_t given) {
    const std::span<const TypeRef> declared = payload_types(context_, name);
    const bool unknown = kind_of(type) == TypeKind::handed_off;
    if (given != declared.size() || !(unknown || substitutes(type))) {
        return declared;
    }
    const auto [at, added] = case_payloads_.try_emplace({name, type});
    if (!added) {
        return at->second;
    }
    // Only a handed-off type is no instance of an enum.
    const std::optional<Inference> from = unknown ? std::nullopt : of_instance(type);
    at->second.reserve(declared.size());
    for (const TypeRef part : declared) {
        TypeRef made = part;
        if (from) {
            made = instantiated(*from, part);
        } else if (type_table().mentions_generic(part)) {
            made = of(TypeKind::handed_off);
        }
        at->second.push_back(made);
    }
    return at->second;
}

void Walker::record_instance(ExprId at, TypeRef type) {
    const TypeData& data = data_of(type);
    const bool nominal = data.kind == TypeKind::structure || data.kind == TypeKind::enumeration;
    if (!nominal || !data.symbol || data.arguments == ListRef{}) {
        return;
    }
    tables().generic_uses.insert_or_assign(
        at.index,
        GenericUse{.declaration = *data.symbol, .type_arguments = data.arguments, .arguments = {}});
}

bool Walker::declares_no_payload(SymbolId name) const {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    return named.module ? payload_types(context_, name).empty() : named.name == "none";
}

std::expected<CaseUse, TypeRef> Walker::context_case(std::optional<TypeRef> expected, Span name,
                                                     std::size_t given) {
    const Context& context = context_;
    const std::string_view text = spelling(context, name);
    if (expected && kind_of(*expected) == TypeKind::error) {
        return std::unexpected{of(TypeKind::error)};
    }
    // Inside a use, the case waits for the type that the use solves, and is typed again then
    // (note_unnamed). With no use around there is nothing to wait for: it is as with no type.
    if (expected && kind_of(*expected) == TypeKind::handed_off && !inferences_.empty()) {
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
    if (awaits_inference(*expected, *found)) {
        return generic_case(*found);
    }
    return case_of(*expected, *found, given);
}

TypeRef Walker::unsolved() {
    return of(inferences_.empty() ? TypeKind::error : TypeKind::handed_off);
}

// Inside a generic use, a case that is handed off is one that the use has not solved: the fill
// types it again with what it solves.
void Walker::note_unnamed(ExprId expr, TypeRef type) {
    if (!inferences_.empty() && kind_of(type) == TypeKind::handed_off) {
        unnamed_.insert(expr.index);
    }
}

// A case of a generic enum inside a generic use, where the expected type does not have all its
// arguments solved: its own are inferred, so that its values fix what they can.
bool Walker::awaits_inference(TypeRef expected, SymbolId name) const {
    const Context& context = context_;
    return !inferences_.empty() && type_table().has_handed_off(expected) &&
           names::symbol(context.resolution, name).module.has_value();
}

CaseUse Walker::generic_case(SymbolId name) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, name);
    const std::optional<TypeRef> own =
        named.parent ? declared_type(context, *named.parent) : std::nullopt;
    return CaseUse{.symbol = name,
                   .type = own.value_or(of(TypeKind::error)),
                   .payload = payload_types(context_, name),
                   .wraps = false,
                   .generic = generic_signature(name)};
}

// The type arguments come from an alias before the case, else from the expected type, else, for
// Option.some alone, from the payload.
std::expected<CaseUse, TypeRef> Walker::path_case(std::optional<TypeRef> expected,
                                                  const SegmentList& segments, SymbolId name,
                                                  std::size_t given) {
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
    } else if (expected && owner_of(*expected) == named.parent &&
               !awaits_inference(*expected, name)) {
        known = expected;
    } else if (own && type_table().arity(*own) == 0) {
        known = own;
    }
    if (known) {
        if (kind_of(*known) == TypeKind::error) {
            return std::unexpected{*known};
        }
        return case_of(*known, name, given);
    }

    const std::optional<TypeKind> wanted =
        expected.transform([this](TypeRef type) { return kind_of(type); });
    if (wanted == TypeKind::error) {
        return std::unexpected{of(TypeKind::error)};
    }
    if (named.module) {
        return generic_case(name);  // a generic enum with no type arguments to take
    }
    if (wanted == TypeKind::handed_off && !inferences_.empty()) {
        return std::unexpected{of(TypeKind::handed_off)};  // as in context_case
    }
    if (named.name == "some") {
        return CaseUse{.symbol = name, .type = of(TypeKind::error), .payload = {}, .wraps = true};
    }
    // none, ok or err in a constant made of literals, which gives them no type arguments.
    if (wanted == TypeKind::untyped_integer || wanted == TypeKind::untyped_float) {
        report(kCannotInfer, at,
               std::format("nothing here gives the type arguments of `{}`", named.name));
        return std::unexpected{of(TypeKind::error)};
    }
    if (!expected || wanted == TypeKind::handed_off) {
        report(kCannotInfer, at,
               std::format("nothing here gives the type arguments of `{}`", named.name));
        return std::unexpected{of(TypeKind::error)};
    }
    // Another type is expected: whoever expects it reports this type, with no argument known.
    const bool is_option = named.name == "none";
    const std::vector<TypeRef> arguments(is_option ? 1 : 2, of(TypeKind::error));
    return case_of(context.result.types.intern(
                       TypeData{.kind = is_option ? TypeKind::option : TypeKind::result,
                                .arguments = context.result.types.list(arguments),
                                .length = {},
                                .symbol = {}}),
                   name, given);
}

void Walker::case_value(const ExprWork& work, const std::expected<CaseUse, TypeRef>& use) {
    const ExprId expr = work.expr;
    if (!use) {
        set_type(expr, use.error());
        note_unnamed(expr, use.error());
        return;
    }
    tables().targets[expr.index] = Target{
        .kind = TargetKind::enum_case, .symbol = use->symbol, .builtin_member = {}, .type = {}};
    if (use->generic && declares_no_payload(use->symbol)) {
        infer_case(work, *use);
        return;
    }
    set_type(expr, use->generic ? of(TypeKind::error) : use->type);
    if (!use->generic) {
        record_instance(expr, use->type);
    }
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
    case_value(work, context_case(work.expected, syntax().span(name.name), 0));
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
    } else if (inferred_struct(body_.module, literal)) {
        continue_generic_call(work, inferences_.back().values);
    } else {
        finish_literal(work, literal);
    }
}

void Walker::literal_of_no_struct(const ExprWork& work, const StructLiteral& literal) {
    const Context& context = context_;
    const Span last = syntax().list(literal.path.segments).back();
    const FieldInitList fields = syntax().list(literal.fields);
    TypeRef type = of(TypeKind::error);
    // A type parameter is no struct: no constraint gives a literal.
    if (names_no_value(last) || deferred_reason(last) == names::DeferReason::generic_type) {
        report(kBadLiteral, span_of(work.expr),
               std::format("`{}` is not a struct", spelling(context, last)));
    }
    set_type(work.expr, type);
    for (std::size_t index = fields.size(); index-- > 0;) {
        push(fields[static_cast<std::ptrdiff_t>(index)].value, type);
    }
}

// NX0407 for a literal of no struct, and for a missing, unknown or repeated field. The type
// arguments of a generic struct come from an alias, and else the literal infers them.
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
        complete = false;
    }

    if (inferred_struct(body_.module, literal)) {
        infer_literal(work, *structure, fields, initialized, complete);
        return;
    }
    TypeRef type = *own;
    const std::optional<SymbolId> named = resolved(last);
    if (named && names::symbol(context.resolution, *named).kind == SymbolKind::type_alias) {
        type = declared_type(context, *named).value_or(of(TypeKind::error));
    }
    set_type(work.expr, type);
    record_instance(work.expr, type);
    resume(work);
    for (std::size_t index = fields.size(); index-- > 0;) {
        TypeRef expected = of(TypeKind::error);
        if (const std::optional<SymbolId> target = initialized[index]) {
            expected = field_of(type, *target);
        }
        push(fields[static_cast<std::ptrdiff_t>(index)].value, expected);
    }
}

void Walker::infer_literal(const ExprWork& work, SymbolId structure, const FieldInitList& fields,
                           std::span<const std::optional<SymbolId>> initialized, bool complete) {
    std::vector<SymbolId> given;
    std::vector<ExprId> values;
    std::vector<ExprId> unknown;
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const ExprId value = fields[static_cast<std::ptrdiff_t>(index)].value;
        if (const std::optional<SymbolId> target = initialized[index]) {
            given.push_back(*target);
            values.push_back(value);
        } else {
            unknown.push_back(value);
        }
    }
    const Constructor& made = constructor(structure, given);
    begin_generic_call(work, values,
                       Callee{.form = CallForm::parameters,
                              .params = made.params,
                              .modes = {},
                              .result = made.result,
                              .generic = made.signature},
                       made.signature);
    inferences_.back().values = std::move(values);
    inferences_.back().incomplete = !complete;
    for (const ExprId value : unknown | std::views::reverse) {
        push(value, of(TypeKind::error));
    }
}

// What is error or handed off for the whole literal is so for each field that needs an argument.
TypeRef Walker::field_of(TypeRef structure, SymbolId field) {
    const TypeRef declared = declared_type(context_, field).value_or(of(TypeKind::error));
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    if (is_unknown(kind_of(structure))) {
        return structure;
    }
    return substitutes(structure) ? member_type(structure, field) : declared;
}

void Walker::finish_literal(const ExprWork& work, const StructLiteral& literal) {
    const Context& context = context_;
    const std::optional<SymbolId> structure = literal_struct(literal);
    const std::optional<TypeRef> own =
        structure ? declared_type(context, *structure) : std::nullopt;
    if (!structure || !own) {
        return;
    }
    const TypeRef type = type_of(work.expr);
    const FieldInitList fields = syntax().list(literal.fields);
    const std::vector<std::optional<SymbolId>> initialized = initialized_fields(*structure, fields);
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const std::optional<SymbolId> target = initialized[index];
        if (!target) {
            continue;
        }
        const ExprId value = fields[static_cast<std::ptrdiff_t>(index)].value;
        require(type_of(value), field_of(type, *target), span_of(value), kTypeMismatch);
    }
}

}  // namespace nex::analysis::detail
