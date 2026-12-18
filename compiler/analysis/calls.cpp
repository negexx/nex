// The calls of plain functions, print and assert: the count and types of the arguments.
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
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

constexpr std::string_view kPrint{"print"};

}  // namespace

void Walker::expression(const ExprWork& work, const Call& call) {
    if (work.step == 0) {
        begin_call(work, call);
    } else {
        finish_call(work, call);
    }
}

// Methods, cases and conversions are not typed yet.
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
        default:
            break;
    }
    set_type(work.expr, of(TypeKind::error));
}

// The callee has a target and no type. A wrong number of arguments is one mistake, so then no
// argument is checked against a parameter.
void Walker::begin_function_call(const ExprWork& work, const Call& call, const Callee& callee) {
    const Context& context = context_;
    const ExprId named = without_parentheses(call.callee);
    const Target target{
        .kind = callee.kind, .symbol = callee.symbol, .builtin_member = {}, .type = {}};
    tables().targets[work.expr.index] = target;
    tables().targets[named.index] = target;
    if (const auto* path = std::get_if<PathExpr>(&syntax().expr(named).data)) {
        std::vector<SegmentInfo> infos(
            syntax().list(path->path.segments).size(),
            SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
        infos.back().target = target;
        tables().paths.insert_or_assign(named.index, std::move(infos));
    }
    set_type(work.expr, callee.result);

    const auto arguments = syntax().list(call.args);
    const bool counted = arguments.size() == callee.params.size();
    if (!counted) {
        report(kTypeMismatch, span_of(work.expr),
               std::format("`{}` takes {} argument{}, not {}",
                           names::symbol(context.resolution, callee.symbol).name,
                           callee.params.size(), callee.params.size() == 1 ? "" : "s",
                           arguments.size()));
    }
    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        push(arguments[at],
             counted ? callee.params[at] : std::optional<TypeRef>{of(TypeKind::error)});
    }
}

void Walker::finish_call(const ExprWork& work, const Call& call) {
    const Context& context = context_;
    const std::optional<Target>& target = tables().targets[work.expr.index];
    if (!target || !target->symbol) {
        return;
    }
    const std::optional<Callee> callee = callee_of(*target->symbol);
    const auto arguments = syntax().list(call.args);
    if (!callee || arguments.size() != callee->params.size()) {
        return;
    }
    for (const auto& [argument, param] : std::views::zip(arguments, callee->params)) {
        if (param) {
            require(type_of(argument), *param, span_of(argument), kTypeMismatch);
        }
    }
    if (callee->kind == TargetKind::builtin_function &&
        names::symbol(context.resolution, callee->symbol).name == kPrint &&
        !printable(type_of(arguments.front()))) {
        report(kTypeMismatch, span_of(arguments.front()),
               std::format("`print` takes an integer, `bool`, `str` or payload-free enum, not `{}`",
                           spell(type_of(arguments.front()))));
    }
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
        const std::optional<TypeRef> param =
            named.name == kPrint ? std::nullopt : std::optional{of(TypeKind::boolean)};
        return Callee{.symbol = function,
                      .kind = TargetKind::builtin_function,
                      .params = {param},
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
                  .params = {signature.params.begin(), signature.params.end()},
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
bool Walker::printable(TypeRef type) const {
    const Context& context = context_;
    const TypeData& data = context.result.types.get(type);
    using enum TypeKind;
    constexpr std::array kPrintable{boolean, str,        alloc_error,  io_error,
                                    error,   handed_off, generic_param};
    if (is_integer(data.kind) || std::ranges::contains(kPrintable, data.kind)) {
        return true;
    }
    if (data.kind != enumeration || !data.symbol) {
        return false;
    }
    const names::Symbol& named = names::symbol(context.resolution, *data.symbol);
    const auto* id = std::get_if<EnumId>(&named.site);
    if (!named.module || id == nullptr) {
        return false;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    return std::ranges::all_of(declaring.list(declaring.enum_decl(*id).cases),
                               [&declaring](const EnumCase enum_case) {
                                   return declaring.list(enum_case.payload).empty();
                               });
}

}  // namespace nex::analysis::detail
