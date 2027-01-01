// match, its patterns and its arms (spec, Calls, literals and patterns; R6 and R7). The scrutinee
// is typed first, then the patterns, which give the bindings their types, and then the arms, which
// have one type. Exhaustiveness is in exhaustiveness.cpp.
#include "analysis/analysis.hpp"
#include "analysis/block_endings.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/exhaustiveness.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// The cases of Option and of Result, each pair in the order of its declaration.
constexpr std::array<std::string_view, 4> kBuiltinCases{"some", "none", "ok", "err"};

// The most of a missing pattern that a diagnostic shows.
constexpr std::size_t kMaxPattern = 120;

// The bodies of the arms, as the elements of an array literal are: both take one type.
[[nodiscard]] std::vector<ArrayElement> bodies_of(const SyntaxTree& syntax, const Match& match) {
    std::vector<ArrayElement> bodies;
    for (const Arm arm : syntax.list(match.arms)) {
        bodies.push_back(ArrayElement{.value = arm.body, .spread = false});
    }
    return bodies;
}

}  // namespace

// ----- Arms -----

// A block arm has type void, and what is left of a block is its statements.
void Walker::expression(const ExprWork& work, const BlockExpr& block) {
    set_type(work.expr, of(TypeKind::void_type));
    push(block.block);
}

bool Walker::leaves(ExprId body) { return !endings_.completes(body_.module, body); }

std::vector<ArrayElement> Walker::staying_arms(std::span<const ArrayElement> bodies) {
    const auto left = [this](ArrayElement body) { return leaves(body.value); };
    std::vector<ArrayElement> staying;
    if (std::ranges::any_of(bodies, left)) {
        std::ranges::remove_copy_if(bodies, std::back_inserter(staying), left);
    }
    return staying;
}

// A block arm, or a match of them, leads, since its type is known to be void. Else the arms lead as
// the elements of an array literal do; nullopt where literals and untyped constants alone give the
// type.
std::optional<ExprId> Walker::lead_arm(std::span<const ArrayElement> bodies) {
    for (const ArrayElement body : bodies) {
        if (is_blocks_alone(syntax(), body.value)) {
            return body.value;
        }
    }
    const std::optional<ArrayElement> lead = lead_element(bodies);
    return lead ? std::optional{lead->value} : std::nullopt;
}

// The one type of the arms where nothing is expected, once the one that leads is typed. Where the
// match is the argument of a view parameter of a generic function, and that type holds elements, it
// is the view of them: each arm forms it there, or is the one reported.
TypeRef Walker::arm_type(const ExprWork& work, std::span<const ArrayElement> bodies) {
    const std::optional<ExprId> lead = lead_arm(bodies);
    const TypeRef type = lead ? type_of(*lead) : literal_element(bodies);
    const bool read = work.site == ViewSite::read_parameter;
    const TypeData& data = data_of(type);
    const bool holds = data.kind == TypeKind::array || data.kind == TypeKind::vec ||
                       data.kind == TypeKind::view || data.kind == TypeKind::view_mut ||
                       data.kind == TypeKind::str;
    if (!holds || (!read && work.site != ViewSite::edit_parameter)) {
        return type;
    }
    const TypeRef element =
        data.kind == TypeKind::str ? of(TypeKind::u8) : type_table().argument(type, 0);
    Context& context = context_;
    const ListRef list = context.result.types.list(std::array{element});
    return context.result.types.intern(TypeData{.kind = read ? TypeKind::view : TypeKind::view_mut,
                                                .arguments = list,
                                                .length = {},
                                                .symbol = {}});
}

// The last one pushed runs first.
void Walker::push_arms(std::span<const ArrayElement> bodies, TypeRef type, ViewSite site,
                       bool returned) {
    for (const ArrayElement body : bodies | std::views::reverse) {
        push(body.value, type, site, returned);
    }
}

// What a use has not solved at all may be a view, which the arms at a site of one then form.
bool Walker::may_view_later(TypeRef type, ViewSite site) const noexcept {
    return kind_of(type) == TypeKind::handed_off && site != ViewSite::none;
}

// The value of a returned match is wrong where its arms have one type that the result does not
// take: the return reports that, once (reference, throw and return forms). Where an arm fits, or
// two differ, each arm that does not fit is its own mistake.
std::optional<TypeRef> Walker::wrong_arm_type(std::span<const ArrayElement> bodies,
                                              TypeRef expected, ViewSite site) {
    std::optional<TypeRef> common;
    for (const ArrayElement body : bodies) {
        const TypeRef actual = type_of(body.value);
        if (is_unknown(kind_of(actual))) {
            continue;
        }
        if (goes_with(actual, expected) || form_view(body.value, expected, site) ||
            (common && *common != actual)) {
            return std::nullopt;
        }
        common = actual;
    }
    return common;
}

namespace {

[[nodiscard]] ExprWork at_step(const ExprWork& work, std::uint32_t step) {
    return ExprWork{.expr = work.expr,
                    .step = step,
                    .expected = work.expected,
                    .site = work.site,
                    .returned = work.returned};
}

}  // namespace

// The steps: 1 types the patterns, 4 follows the block arms where nothing is expected, since only
// a typed block says whether it leaves, 2 follows the arm that leads, and 3 checks every arm. An
// array of any length is not the type of a match: the arms give it, and it is asked of the one that
// leads.
void Walker::expression(const ExprWork& work, const Match& match) {
    if (work.step == 0) {
        resume(work);
        push(match.scrutinee);
        return;
    }
    const bool given = work.expected && !is_open(*work.expected);
    const std::vector<ArrayElement> bodies = bodies_of(syntax(), match);
    if (work.step == 1 && starts_arms(work, bodies)) {
        return;
    }
    // Every block arm is typed by now. Where each one leaves, nothing asks for the expected type.
    if (given && std::ranges::all_of(bodies, [this](ArrayElement b) { return leaves(b.value); })) {
        set_type(work.expr, *work.expected);
        return;
    }
    const std::vector<ArrayElement> staying = staying_arms(bodies);
    const std::span<const ArrayElement> arms = staying.empty() ? bodies : staying;
    if (work.step == 1 || work.step == 4) {
        if (const std::optional<ExprId> lead = lead_arm(arms)) {
            work_.emplace_back(at_step(work, 2));
            push(*lead, work.expected, work.site, work.returned);
            return;
        }
        work_.emplace_back(at_step(work, 3));
        push_arms(bodies, literal_element(arms), work.site, work.returned);
        return;
    }
    const TypeRef type = given ? *work.expected : arm_type(work, arms);
    if (work.step == 2) {
        work_.emplace_back(at_step(work, 3));
        push_arms(bodies, type, work.site, work.returned);  // the one that leads is typed already
        return;
    }
    if (work.returned && given) {
        if (const std::optional<TypeRef> wrong = wrong_arm_type(arms, type, work.site)) {
            set_type(work.expr, *wrong);
            return;
        }
    }
    join_arms(work, arms, type);
}

// Step 1. True where there is nothing more to do now: no arm, or the arms or their blocks are
// waited for. False where the arm that leads can be chosen at once.
bool Walker::starts_arms(const ExprWork& work, std::span<const ArrayElement> bodies) {
    const bool given = work.expected && !is_open(*work.expected);
    bind_patterns(work.expr);
    if (bodies.empty()) {
        set_type(work.expr, given ? *work.expected : of(TypeKind::void_type));
        return true;
    }
    if (given) {
        work_.emplace_back(at_step(work, 3));
        push_arms(bodies, *work.expected, work.site, work.returned);
        return true;
    }
    std::vector<ExprId> values;
    values.reserve(bodies.size());
    for (const ArrayElement body : bodies) {
        values.push_back(body.value);
    }
    if (awaits_sources(Work{work}, values)) {
        return true;
    }
    const auto is_block = [this](ArrayElement body) {
        return is_blocks_alone(syntax(), body.value);
    };
    if (std::ranges::none_of(bodies, is_block)) {
        return false;
    }
    work_.emplace_back(at_step(work, 4));
    for (const ArrayElement body : bodies | std::views::reverse) {
        if (is_block(body)) {
            push(body.value, std::nullopt, ViewSite::none);
        }
    }
    return true;
}

void Walker::join_arms(const ExprWork& work, std::span<const ArrayElement> arms, TypeRef type) {
    TypeRef joined = type;
    std::optional<Agreement> agreed = agreement_of(type);
    const bool later = may_view_later(type, work.site);
    for (const ArrayElement body : arms) {
        require_at(body.value, joined, work.site, span_of(body.value), kTypeMismatch);
        join_value(joined, agreed, body.value, type_of(body.value), false, later);
    }
    set_type(work.expr, joined);
    if (agreed) {
        record_said(work.expr, agreed->type, joined);
    }
}

// ----- Patterns -----

// R6. The type that the patterns are matched against; an error for a scrutinee that has no cases,
// a type parameter included: no constraint gives one.
TypeRef Walker::scrutinee_type(ExprId scrutinee, PatternTyping& typing) {
    const TypeRef type = type_of(scrutinee);
    const TypeKind kind = kind_of(type);
    if (has_cases(kind)) {
        return type;
    }
    typing.checkable = false;
    if (is_unknown(kind)) {
        return type;
    }
    report(kTypeMismatch, span_of(scrutinee),
           std::format("`match` takes an enum, `Option` or `Result`, not `{}`", spell(type)));
    return of(TypeKind::error);
}

// Once for each match, when its scrutinee is typed and before anything in its arms is looked at.
void Walker::bind_patterns(ExprId expr) {
    SourceMark& mark = sources_[body_.module.index][expr.index];
    const auto* match = std::get_if<Match>(&syntax().expr(expr).data);
    if (mark.patterns_bound || match == nullptr) {
        return;
    }
    mark.patterns_bound = true;

    PatternTyping typing;
    const TypeRef type = scrutinee_type(match->scrutinee, typing);
    std::vector<std::uint32_t> arms;
    for (const Arm arm : syntax().list(match->arms)) {
        arms.push_back(type_pattern(arm.pattern, type, typing));
        // A bare name would take the whole value, which `match take` names before the arms.
        const PatternNode& pattern = syntax().pattern(arm.pattern);
        if (match->take && std::holds_alternative<BindingPattern>(pattern.data)) {
            report(kBareNameArm, syntax().span(pattern.span), "a bare name cannot be a whole arm");
        }
    }
    // An enum with no case has no value, so no arm is missing.
    const TypeData& data = data_of(type);
    if (!typing.checkable ||
        (data.kind == TypeKind::enumeration && data.symbol && case_count(*data.symbol) == 0)) {
        return;
    }
    Context& context = context_;
    Covered covered = coverage(typing.shapes, arms, context.options.match_work_limit);
    switch (covered.coverage) {
        case Coverage::complete:
            break;
        case Coverage::missing:
            report(kNonExhaustive, span_of(expr),
                   std::format("the `match` on `{}` does not cover `{}`", spell(type),
                               missing_pattern(std::move(covered.missing), type)));
            break;
        case Coverage::over_limit:
            report(kMatchTooLarge, span_of(expr),
                   "the `match` is too large to check for missing cases, a limit of this compiler");
            return;  // and every arm is taken to be reached
    }
    const std::optional<std::vector<bool>> reached =
        reached_arms(std::move(typing.shapes), arms, context.options.match_work_limit);
    if (!reached) {
        return;
    }
    const auto all = syntax().list(match->arms);
    for (std::size_t at = 0; at < all.size(); ++at) {
        if (!(*reached)[at]) {
            context.unreached_arms.emplace(body_.module.index, all[at].body.index);
        }
    }
}

NamedCase Walker::case_at(TypeRef type, std::uint32_t position) {
    const Context& context = context_;
    const TypeKind kind = kind_of(type);
    if (kind == TypeKind::option || kind == TypeKind::result) {
        const std::string_view name =
            kBuiltinCases.at((kind == TypeKind::result ? 2U : 0U) + position);
        const std::size_t arity = type_table().arity(type);
        if (arity == 0 || name == "none") {
            return {.name = name, .payload = {}};
        }
        const auto [at, added] = case_arguments_.try_emplace({type, name == "err"});
        if (added) {
            at->second = type_table().argument(type, name == "err" ? arity - 1 : 0);
        }
        const bool none = kind_of(at->second) == TypeKind::void_type;
        return {.name = name,
                .payload = none ? std::span<const TypeRef>{} : std::span{&at->second, 1}};
    }
    const std::optional<names::SymbolId> owner = owner_of(type);
    if (!owner) {
        return {.name = "_", .payload = {}};
    }
    const names::Symbol& enumeration = names::symbol(context.resolution, *owner);
    const SyntaxTree& declaring = tree(context, enumeration.module.value_or(body_.module));
    const auto cases =
        declaring.list(declaring.enum_decl(std::get<EnumId>(enumeration.site)).cases);
    const std::string_view name =
        spelling(context, cases[static_cast<std::ptrdiff_t>(position)].name);
    const std::optional<names::SymbolId> symbol = context.queries.member_of(*owner, name);
    if (!symbol) {
        return {.name = name, .payload = {}};
    }
    return {.name = name,
            .payload = case_of(type, *symbol, payload_types(context, *symbol).size()).payload};
}

std::string Walker::missing_pattern(std::vector<Witness> missing, TypeRef type) {
    // With no arm at all the whole value is missing: the first case stands for it.
    const TypeKind kind = kind_of(type);
    if (!missing.back().constructor && kind != TypeKind::alloc_error &&
        kind != TypeKind::io_error) {
        missing.back().constructor = 0;
    }

    struct Open {
        std::uint32_t node{};
        std::span<const TypeRef> payload;
        std::size_t next{};
    };

    std::string text;
    std::vector<Open> open;
    const auto write = [&](std::optional<std::uint32_t> node, TypeRef of_node) {
        if (!node || !missing[*node].constructor) {
            text += '_';
            return;
        }
        const NamedCase named = case_at(of_node, *missing[*node].constructor);
        text += '.';
        text += named.name;
        if (!named.payload.empty()) {
            text += '(';
            open.push_back(Open{.node = *node, .payload = named.payload, .next = 0});
        }
    };
    write(static_cast<std::uint32_t>(missing.size() - 1), type);
    while (!open.empty() && text.size() <= kMaxPattern) {
        const Open at = open.back();
        if (at.next == at.payload.size()) {
            text += ')';
            open.pop_back();
            continue;
        }
        ++open.back().next;
        if (at.next != 0) {
            text += ", ";
        }
        const std::vector<std::uint32_t>& parts = missing[at.node].payload;
        write(at.next < parts.size() ? std::optional{parts[at.next]} : std::nullopt,
              at.payload[at.next]);
    }
    if (text.size() > kMaxPattern) {
        text.resize(kMaxPattern);
        text += "...";
    }
    return text;
}

// The patterns of one arm, outermost first and in source order. It gives the shape of the whole.
std::uint32_t Walker::type_pattern(PatternId pattern, TypeRef type, PatternTyping& typing) {
    const auto root = static_cast<std::uint32_t>(typing.shapes.size());
    typing.shapes.emplace_back();
    std::vector<PatternItem> stack{{.pattern = pattern, .type = type, .shape = root}};
    while (!stack.empty()) {
        const PatternItem item = stack.back();
        stack.pop_back();
        const PatternData& data = syntax().pattern(item.pattern).data;
        if (std::holds_alternative<BindingPattern>(data)) {
            bind_pattern(item.pattern, item.type);
        } else if (const auto* named = std::get_if<CasePattern>(&data)) {
            case_pattern(item, *named, stack, typing);
        } else if (std::holds_alternative<ErrorPattern>(data)) {
            typing.checkable = false;
        }
    }
    return root;
}

void Walker::bind_pattern(PatternId pattern, TypeRef type) {
    Context& context = context_;
    tables().bindings.set(pattern, type);
    if (const auto local = context.queries.declared(body_.module, SymbolKind::local, pattern)) {
        context.declared.symbols[local->index] = type;
    }
}

// What a case pattern names, and its payload patterns, which are left on the stack. One that names
// no case, or has a wrong number of them, is the mistake of the match: its payload patterns take
// what is silent, and no case is then missing.
void Walker::case_pattern(const PatternItem& item, const CasePattern& node,
                          std::vector<PatternItem>& stack, PatternTyping& typing) {
    const std::expected<CaseUse, TypeRef> use = pattern_case(node, item.type);
    const auto payload = syntax().list(node.payload);
    const TypeRef unknown = use ? of(TypeKind::error) : use.error();
    bool matched = false;
    if (use) {
        const Context& context = context_;
        const names::Symbol& named = names::symbol(context.resolution, use->symbol);
        // A built-in case is named by its name alone, as a built-in member is.
        const auto at = static_cast<std::size_t>(std::ranges::find(kBuiltinCases, named.name) -
                                                 kBuiltinCases.begin());
        const bool built_in = !named.module && at < kBuiltinCases.size();
        tables().patterns[item.pattern.index] =
            Target{.kind = TargetKind::enum_case,
                   .symbol = built_in ? std::nullopt : std::optional{use->symbol},
                   .builtin_member = built_in ? kBuiltinCases.at(at) : std::string_view{},
                   .type = {}};
        matched = payload.size() == use->payload.size();
        if (!matched) {
            report(kTypeMismatch, syntax().span(syntax().pattern(item.pattern).span),
                   std::format("`{}` has {} value{}, and the pattern names {}", named.name,
                               use->payload.size(), use->payload.size() == 1 ? "" : "s",
                               payload.size()));
        } else {
            PatternShape& shape = typing.shapes[item.shape];
            shape.constructor = built_in ? static_cast<std::uint32_t>(at % 2) : named.index;
            shape.constructors = !built_in && named.parent ? case_count(*named.parent) : 2U;
        }
    }
    typing.checkable = typing.checkable && matched;

    const auto first = static_cast<std::uint32_t>(typing.shapes.size());
    typing.shapes.resize(typing.shapes.size() + payload.size());
    typing.shapes[item.shape].payload.reserve(payload.size());
    for (std::uint32_t at = 0; at < payload.size(); ++at) {
        typing.shapes[item.shape].payload.push_back(first + at);
    }
    for (std::size_t at = payload.size(); at-- > 0;) {
        const TypeRef type = matched ? use->payload[at] : unknown;
        stack.push_back(PatternItem{
            .pattern = payload[at], .type = type, .shape = first + static_cast<std::uint32_t>(at)});
    }
}

// The case that a pattern names where a value of that type is matched: .name, or a path whose last
// segment name resolution has found, a case of the enum of the type. The error is what the payload
// patterns then have.
std::expected<CaseUse, TypeRef> Walker::pattern_case(const CasePattern& node, TypeRef type) {
    const Context& context = context_;
    const SegmentList segments = syntax().list(node.path.segments);
    const Span name = segments.back();
    const TypeKind kind = kind_of(type);
    if (kind == TypeKind::error) {
        return std::unexpected{type};
    }
    // What a mistake of the case points at: the case, and the type parameter before it where the
    // path goes through one.
    const bool through_parameter =
        deferred_reason(segments.front()) == names::DeferReason::generic_type;
    const Span at = through_parameter
                        ? Span{.file = name.file, .begin = segments.front().begin, .end = name.end}
                        : name;
    // A value that a use has not solved yet is matched by no case: nothing is checked of it, and
    // the end of the use reports what nothing solves (NX0405).
    if (kind == TypeKind::handed_off) {
        return std::unexpected{unsolved()};
    }
    if (!has_cases(kind)) {
        report(kTypeMismatch, name, std::format("`{}` has no cases", spell(type)));
        return std::unexpected{of(TypeKind::error)};
    }
    const std::size_t given = syntax().list(node.payload).size();
    if (node.leading_dot) {
        return context_case(type, name, given);
    }

    const std::optional<names::SymbolId> before =
        segments.size() > 1 ? resolved(segment_at(segments, segments.size() - 2)) : std::nullopt;
    const std::optional<names::SymbolId> symbol = resolved(name);
    if (!symbol) {
        // A built-in type has the cases that the appendix describes (R13). Any other reason is a
        // path through a type parameter.
        if (before && deferred_reason(name) == names::DeferReason::library_member) {
            missing_library_member(*before, name);
            return std::unexpected{of(TypeKind::error)};
        }
        // The path goes through a type parameter, which has no cases.
        report(kTypeMismatch, at,
               std::format("`{}` is not a case of `{}`", spelling(context, name), spell(type)));
        return std::unexpected{of(TypeKind::error)};
    }
    const names::Symbol& named = names::symbol(context.resolution, *symbol);
    // An alias before the case gives the type arguments of the enum.
    if (before && names::symbol(context.resolution, *before).kind == SymbolKind::type_alias) {
        const TypeRef written = declared_type(context, *before).value_or(of(TypeKind::error));
        if (kind_of(written) == TypeKind::error) {
            return std::unexpected{written};
        }
        if (!goes_with(written, type)) {
            report_mismatch(kTypeMismatch, name, type, written);
            return std::unexpected{of(TypeKind::error)};
        }
    }
    if (named.kind != SymbolKind::enum_case || owner_of(type) != named.parent) {
        report(kTypeMismatch, name,
               std::format("`{}` is not a case of `{}`", spelling(context, name), spell(type)));
        return std::unexpected{of(TypeKind::error)};
    }
    return case_of(type, *symbol, given);
}

std::uint32_t Walker::case_count(names::SymbolId enumeration) const {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, enumeration);
    const auto* id = std::get_if<EnumId>(&named.site);
    if (!named.module || id == nullptr) {
        return 0;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    return static_cast<std::uint32_t>(declaring.list(declaring.enum_decl(*id).cases).size());
}

}  // namespace nex::analysis::detail
