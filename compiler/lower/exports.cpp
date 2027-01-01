// The @export(C) functions of a package (ADR 0035): what breaks a rule of the
// attribute, which every check reports, and for a build what has no C form yet and the record.
#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "ir/c_signature.hpp"
#include "ir/ir.hpp"
#include "lower/codes.hpp"
#include "lower/lowerer.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

using analysis::TypeKind;
using analysis::TypeRef;

// Whether the signature of an export can have a type.
enum class Fit : std::uint8_t {
    yes,
    later,  // C has a form for it, which is not built yet
    never,  // but for a struct or an enum with @repr(C), which is later
};

[[nodiscard]] constexpr bool is_integer(TypeKind kind) noexcept {
    return kind >= TypeKind::i8 && kind <= TypeKind::usize;
}

// A type that a parameter and a result treat alike.
[[nodiscard]] constexpr Fit fit_of(TypeKind kind) noexcept {
    if (is_integer(kind)) {
        return Fit::yes;
    }
    using enum TypeKind;
    return kind == boolean || kind == f32 || kind == f64 || kind == view || kind == view_mut
               ? Fit::later
               : Fit::never;
}

[[nodiscard]] Fit fit_of_parameter(const analysis::TypeTable& types, TypeRef type) {
    const TypeKind kind = types.get(type).kind;
    if (kind == TypeKind::view && types.get(types.argument(type, 0)).kind == TypeKind::u8) {
        return Fit::yes;
    }
    return fit_of(kind);
}

[[nodiscard]] constexpr Fit fit_of_result(TypeKind kind) noexcept {
    if (kind == TypeKind::void_type) {
        return Fit::yes;
    }
    return kind == TypeKind::result ? Fit::later : fit_of(kind);
}

}  // namespace

std::vector<Attribute> Lowerer::export_marks(AttributeList attributes) const {
    return attributes | std::views::filter([this](const Attribute& attribute) {
               return spelled(attribute.name) == "export";
           }) |
           std::ranges::to<std::vector>();
}

void Lowerer::find_exports() {
    const bool program = !mains().empty();
    std::map<std::string, Span> names;
    const auto misplaced = [this](const std::vector<Attribute>& marks) {
        for (const Attribute& mark : marks) {
            invalid_export(mark.span, "only a top-level function can be exported");
        }
    };
    for (std::uint32_t at = 0; at < package_.get().modules.size(); ++at) {
        const names::ModuleId module{.index = at};
        const SyntaxTree& syntax = tree(module);
        for (const DeclId item : syntax.items()) {
            const std::vector<Attribute> marks = export_marks(syntax.attributes_of(item));
            const DeclData& data = syntax.decl(syntax.declaration_of(item)).data;
            if (const auto* fn = std::get_if<FnId>(&data)) {
                if (!marks.empty()) {
                    export_function(module, *fn, marks, program, names);
                }
                continue;
            }
            misplaced(marks);
            std::span<const MemberId> members;
            if (const auto* structure = std::get_if<StructId>(&data)) {
                members = syntax.list(syntax.struct_decl(*structure).members);
            } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
                members = syntax.list(syntax.enum_decl(*enumeration).methods);
            }
            for (const MemberId member : members) {
                misplaced(export_marks(syntax.list(syntax.member(member).attributes)));
            }
        }
    }
}

void Lowerer::export_function(names::ModuleId module, FnId fn, const std::vector<Attribute>& marks,
                              bool program, std::map<std::string, Span>& names) {
    const SyntaxTree& syntax = tree(module);
    const FnDecl& declared = syntax.fn(fn);
    const Span name = syntax.span(declared.signature.name);
    const std::size_t earlier = build_reports_.size();
    check_marks(module, marks);
    if (!declared.pub) {
        invalid_export(name, "an exported function must be `pub`");
    }
    const std::string c_name{spelled(name)};
    if (ir::is_reserved_c_name(c_name)) {
        invalid_export(name, std::format("`{}` is a reserved name in C, so no function can be "
                                         "exported by it",
                                         c_name));
    } else if (const auto [first, added] = names.try_emplace(c_name, name); !added) {
        invalid_export(
            name,
            std::format("a package exports one function as `{}`, and this is another", c_name),
            {{.span = first->second, .message = std::format("the first `{}` is here", c_name)}});
    }
    if (syntax.list(declared.signature.generics).empty()) {
        check_export_types(module, fn);
    } else {
        invalid_export(name, "a generic function cannot be exported");
    }
    if (program && build_reports_.size() == earlier) {
        limit_export(marks.front().span, "an export in a package with `main`");
    }
    if (!for_build_ || build_reports_.size() != earlier) {
        return;
    }
    const auto found = declared_.find({module, fn});
    const std::optional<ir::FunctionId> function =
        found == declared_.end() ? std::nullopt : found->second.function;
    if (!function) {
        fault(std::format("the exported function {} has no IR signature", c_name));
        return;
    }
    module_.exports.push_back({.function = *function, .name = c_name});
}

bool Lowerer::takes_c(names::ModuleId module, const Attribute& attribute) const {
    const AttrArgList arguments = tree(module).list(attribute.args);
    return arguments.size() == 1 && spelled(arguments.front().span) == "C";
}

void Lowerer::check_marks(names::ModuleId module, const std::vector<Attribute>& marks) {
    const Attribute& first = marks.front();
    if (!takes_c(module, first)) {
        invalid_export(first.span, "`@export` takes the one argument `C`: `@export(C)`");
    }
    for (const Attribute& again : marks | std::views::drop(1)) {
        invalid_export(again.span, "a function has one `@export`, and this is another",
                       {{.span = first.span, .message = "the first `@export` is here"}});
    }
}

// This reads the types as declared, as the signature in the IR has no parameter of void and does
// not say which enum is a Result.
void Lowerer::check_export_types(names::ModuleId module, FnId fn) {
    const SyntaxTree& syntax = tree(module);
    const FnSignature& written = syntax.fn(fn).signature;
    const std::optional<names::Signature> resolved = queries_.function(module, fn);
    if (!resolved) {
        return;  // a fault that declare_function has found
    }
    const auto span_of = [&syntax](TypeId type) { return syntax.span(syntax.type(type).span); };
    std::optional<Span> view;
    for (const auto [symbol, parameter] :
         std::views::zip(resolved->params, syntax.list(written.params))) {
        const std::optional<TypeRef> type = analysis_.get().declared[symbol.index];
        if (!type) {
            continue;  // the same
        }
        const Span at = span_of(parameter.type);
        const Fit fit = fit_of_parameter(analysis_.get().types, *type);
        if (fit != Fit::yes) {
            unfit_export(at, "parameter", *type, fit == Fit::later || has_c_layout(*type));
        } else if (parameter.mode == AccessMode::edit) {
            limit_export(at, "an export with an edit parameter");
        } else if (kind_of(*type) == TypeKind::view && !view) {
            view = at;
        }
    }
    const auto returned = analysis_.get().returned.find(resolved->symbol);
    if (returned == analysis_.get().returned.end()) {
        return;  // the same
    }
    // With throws, what is returned is a Result of the two that are written.
    const analysis::TypeTable& types = analysis_.get().types;
    const TypeRef result = written.throws ? types.argument(returned->second, 0) : returned->second;
    if (const Fit fit = fit_of_result(kind_of(result)); written.result && fit != Fit::yes) {
        unfit_export(span_of(*written.result), "result", result,
                     fit == Fit::later || has_c_layout(result));
    }
    if (!written.throws) {
        if (view) {
            limit_export(*view, "an export with a view and no `throws`");
        }
        return;
    }
    if (const TypeRef error = types.argument(returned->second, 1); !is_plain_enum(error)) {
        limit_export(span_of(*written.throws), std::format("an export that throws {}",
                                                           types.spell(error, resolution_.get())));
    }
}

bool Lowerer::is_plain_enum(TypeRef type) const {
    const analysis::TypeData& data = analysis_.get().types.get(type);
    if (data.kind != TypeKind::enumeration || !data.symbol ||
        analysis_.get().types.arity(type) != 0) {
        return false;
    }
    const auto cases = members_.find(*data.symbol);
    return cases == members_.end() ||
           std::ranges::none_of(cases->second, [this](names::SymbolId one) {
               const auto payloads = analysis_.get().payloads.find(one);
               return payloads != analysis_.get().payloads.end() && !payloads->second.empty();
           });
}

bool Lowerer::has_c_layout(TypeRef type) const {
    const std::optional<names::SymbolId>& symbol = analysis_.get().types.get(type).symbol;
    if (!symbol) {
        return false;
    }
    const names::Symbol& named = names::symbol(resolution_.get(), *symbol);
    if (!named.module) {
        return false;
    }
    const names::ModuleId module = *named.module;
    const SyntaxTree& syntax = tree(module);
    const auto declares = [&](DeclId item) {
        const DeclData& data = syntax.decl(syntax.declaration_of(item)).data;
        const auto* structure = std::get_if<StructId>(&data);
        const auto* enumeration = std::get_if<EnumId>(&data);
        return (structure != nullptr && named.site == names::SymbolSite{*structure}) ||
               (enumeration != nullptr && named.site == names::SymbolSite{*enumeration});
    };
    const auto item = std::ranges::find_if(syntax.items(), declares);
    return item != syntax.items().end() &&
           std::ranges::any_of(syntax.attributes_of(*item), [&](const Attribute& attribute) {
               return spelled(attribute.name) == "repr" && takes_c(module, attribute);
           });
}

void Lowerer::unfit_export(Span at, std::string_view role, TypeRef type, bool later) {
    const std::string name = analysis_.get().types.spell(type, resolution_.get());
    if (later) {
        limit_export(at, std::format("an export with a {} of type {}", role, name));
    } else {
        invalid_export(at, std::format("a {} of type {} has no C type, so the function cannot be "
                                       "exported",
                                       role, name));
    }
}

void Lowerer::limit_export(Span at, std::string what) {
    if (for_build_) {
        build_reports_.push_back(not_lowered({.at = at, .what = std::move(what)}));
    }
}

void Lowerer::invalid_export(Span at, std::string message, std::vector<RelatedLocation> related) {
    build_reports_.push_back({.code = kInvalidExport,
                              .severity = Severity::error,
                              .message = std::move(message),
                              .primary = at,
                              .related = std::move(related),
                              .help = std::nullopt});
}

}  // namespace nex::lower::detail
