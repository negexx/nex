// The calls of plain functions, print and assert: the count and types of the arguments. And the
// conversion to bool.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

constexpr std::string_view kBool{"bool"};
constexpr std::string_view kPrint{"print"};

}  // namespace

void Walker::expression(const ExprWork& work, const Call& call) {
    if (work.step == 0) {
        begin_call(work, call);
    } else {
        finish_call(work, call);
    }
}

// Methods, cases and the conversions to a numeric type are not typed yet.
void Walker::begin_call(const ExprWork& work, const Call& call) {
    const Context& context = context_;
    const ExprData& callee = syntax().expr(without_parentheses(call.callee)).data;
    if (std::holds_alternative<Member>(callee) || std::holds_alternative<ContextCase>(callee)) {
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    const auto* path = std::get_if<PathExpr>(&callee);
    if (path == nullptr) {
        not_a_function(work, call);
        return;
    }
    const SegmentList segments = syntax().list(path->path.segments);
    if (names_no_value(segments.back())) {
        not_a_function(work, call);
        return;
    }
    const std::optional<names::SymbolId> symbol = resolved(segments.back());
    if (!symbol || !through_modules(segments)) {
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    switch (names::symbol(context.resolution, *symbol).kind) {
        case SymbolKind::function:
            if (const std::optional<Callee> function = callee_of(*symbol)) {
                begin_function_call(work, call, *function);
                return;
            }
            break;
        case SymbolKind::local:
        case SymbolKind::param:
        case SymbolKind::self_value:
        case SymbolKind::field:
        case SymbolKind::constant:
            not_a_function(work, call);
            return;
        case SymbolKind::builtin_type:
        case SymbolKind::type_alias:
            if (const std::optional<TypeRef> target = conversion_target(*symbol)) {
                begin_conversion(work, call, *target);
                return;
            }
            break;
        default:
            break;
    }
    set_type(work.expr, of(TypeKind::error));
}

void Walker::name_callee(const ExprWork& work, const Call& call, const Target& target) {
    const ExprId named = without_parentheses(call.callee);
    tables().targets[work.expr.index] = target;
    tables().targets[named.index] = target;
    if (const auto* path = std::get_if<PathExpr>(&syntax().expr(named).data)) {
        std::vector<SegmentInfo> infos(
            syntax().list(path->path.segments).size(),
            SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
        infos.back().target = target;
        tables().paths.insert_or_assign(named.index, std::move(infos));
    }
}

// A wrong number of arguments is one mistake, so then no argument is checked against a parameter.
void Walker::begin_function_call(const ExprWork& work, const Call& call, const Callee& callee) {
    const Context& context = context_;
    name_callee(
        work, call,
        Target{.kind = callee.kind, .symbol = callee.symbol, .builtin_member = {}, .type = {}});
    set_type(work.expr, callee.result);

    const auto arguments = syntax().list(call.args);
    const bool counted = arguments.size() == callee.arity();
    if (!counted) {
        report(kTypeMismatch, span_of(work.expr),
               std::format("`{}` takes {} argument{}, not {}",
                           names::symbol(context.resolution, callee.symbol).name, callee.arity(),
                           callee.arity() == 1 ? "" : "s", arguments.size()));
    }
    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        std::optional<TypeRef> expected;
        if (!counted) {
            expected = of(TypeKind::error);
        } else if (callee.params) {
            expected = (*callee.params)[at];
        }
        push(arguments[at], expected);
    }
}

void Walker::finish_call(const ExprWork& work, const Call& call) {
    const std::optional<Target>& target = tables().targets[work.expr.index];
    if (target && target->kind == TargetKind::conversion) {
        finish_conversion(work, call, target->type);
        return;
    }
    if (!target || !target->symbol) {
        return;
    }
    const std::optional<Callee> callee = callee_of(*target->symbol);
    const auto arguments = syntax().list(call.args);
    if (!callee || arguments.size() != callee->arity()) {
        return;
    }
    if (callee->params) {
        for (const auto& [argument, param] : std::views::zip(arguments, *callee->params)) {
            require(type_of(argument), param, span_of(argument), kTypeMismatch);
        }
    } else if (!printable(type_of(arguments.front()))) {
        report(kTypeMismatch, span_of(arguments.front()),
               std::format("`print` takes an integer, `bool`, `str` or payload-free enum, not `{}`",
                           spell(type_of(arguments.front()))));
    }
}

// The identity: x has the type T, and a literal is asked to take it. The conversion table of the
// numeric types comes with their operators.
void Walker::begin_conversion(const ExprWork& work, const Call& call, TypeRef target) {
    name_callee(work, call,
                Target{.kind = TargetKind::conversion,
                       .symbol = std::nullopt,
                       .builtin_member = {},
                       .type = target});
    set_type(work.expr, target);

    const auto arguments = syntax().list(call.args);
    const bool counted = arguments.size() == 1;
    if (!counted) {
        report(kBadConversion, span_of(work.expr),
               std::format("a conversion takes 1 argument, not {}", arguments.size()));
    }
    resume(work);
    for (const ExprId argument : arguments | std::views::reverse) {
        push(argument, counted ? target : of(TypeKind::error));
    }
}

void Walker::finish_conversion(const ExprWork& work, const Call& call, TypeRef target) {
    const auto arguments = syntax().list(call.args);
    if (arguments.size() != 1) {
        return;
    }
    const TypeRef source = type_of(arguments.front());
    const TypeKind kind = kind_of(source);
    if (source != target && kind != TypeKind::error && kind != TypeKind::handed_off) {
        report(kBadConversion, span_of(work.expr),
               std::format("`{}` does not convert to `{}`", spell(source), spell(target)));
    }
}

std::optional<TypeRef> Walker::conversion_target(names::SymbolId type) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, type);
    std::optional<TypeRef> target;
    if (named.kind == SymbolKind::type_alias) {
        target = declared_type(context, type);
    } else if (named.name == kBool) {
        target = of(TypeKind::boolean);
    }
    return target && kind_of(*target) == TypeKind::boolean ? target : std::nullopt;
}

void Walker::not_a_function(const ExprWork& work, const Call& call) {
    report(kTypeMismatch, span_of(work.expr), "only a function can be called");
    set_type(work.expr, of(TypeKind::error));
    // What the callee and the arguments are is checked anyway. A path callee is already reported.
    for (const ExprId argument : syntax().list(call.args) | std::views::reverse) {
        push(argument, of(TypeKind::error));
    }
    const ExprId callee = without_parentheses(call.callee);
    if (!std::holds_alternative<PathExpr>(syntax().expr(callee).data)) {
        push(callee, of(TypeKind::error));
    }
}

// A generic function needs inference, which is not typed yet.
std::optional<Callee> Walker::callee_of(names::SymbolId function) {
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, function);
    if (!named.module) {
        // print, whose argument has a rule of its own, and assert.
        std::optional<std::span<const TypeRef>> params;
        if (named.name != kPrint) {
            params = std::span{&boolean_, 1};
        }
        return Callee{.symbol = function,
                      .kind = TargetKind::builtin_function,
                      .params = params,
                      .result = of(TypeKind::void_type)};
    }
    const auto* fn = std::get_if<FnId>(&named.site);
    if (fn == nullptr) {
        return std::nullopt;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    if (!declaring.list(declaring.fn(*fn).signature.generics).empty()) {
        return std::nullopt;
    }
    const auto types = fn_types(context, function);
    if (!types) {
        return std::nullopt;
    }
    const FnTypes& signature = types->get();
    Callee callee{.symbol = function,
                  .kind = TargetKind::function,
                  .params = std::span<const TypeRef>{signature.params},
                  .result = signature.result};
    if (signature.throws) {
        // A type with an error part is error as a whole.
        const bool has_error = kind_of(signature.result) == TypeKind::error ||
                               kind_of(*signature.throws) == TypeKind::error;
        callee.result = has_error ? of(TypeKind::error)
                                  : context.result.types.intern(
                                        TypeData{.kind = TypeKind::result,
                                                 .arguments = {signature.result, *signature.throws},
                                                 .length = {},
                                                 .symbol = {}});
    }
    return callee;
}

// What print takes. A generic parameter is left to slice 6, as every operation on one.
bool Walker::printable(TypeRef type) {
    const Context& context = context_;
    const TypeData& data = context.result.types.get(type);
    using enum TypeKind;
    constexpr std::array kPrintable{boolean, str,        alloc_error,  io_error,
                                    error,   handed_off, generic_param};
    if (is_integer(data.kind) || std::ranges::contains(kPrintable, data.kind)) {
        return true;
    }
    return data.kind == enumeration && data.symbol && payload_free(*data.symbol);
}

bool Walker::payload_free(names::SymbolId enumeration) {
    std::optional<bool>& known = payload_free_[enumeration.index];
    if (!known) {
        const Context& context = context_;
        const names::Symbol& named = names::symbol(context.resolution, enumeration);
        const auto* id = std::get_if<EnumId>(&named.site);
        if (!named.module || id == nullptr) {
            return false;
        }
        const SyntaxTree& declaring = tree(context, *named.module);
        known = std::ranges::all_of(declaring.list(declaring.enum_decl(*id).cases),
                                    [&declaring](const EnumCase enum_case) {
                                        return declaring.list(enum_case.payload).empty();
                                    });
    }
    return *known;
}

}  // namespace nex::analysis::detail
