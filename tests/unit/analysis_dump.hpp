// A test-only text form of the tables of an analysis, for the determinism tests. Modules are named
// by path, symbols by their declarations and types by their structure, so that no number that
// depends on the order in which the files were added appears in it. The interned types are listed
// by their numbers, which must not depend on that order either.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace analysis_fixture {

[[nodiscard]] constexpr std::string_view kind_name(nex::analysis::TypeKind kind) noexcept {
    using enum nex::analysis::TypeKind;
    switch (kind) {
        case error:
            return "error";
        case handed_off:
            return "handed_off";
        case untyped_integer:
            return "untyped_integer";
        case untyped_float:
            return "untyped_float";
        case void_type:
            return "void";
        case boolean:
            return "bool";
        case i8:
            return "i8";
        case i16:
            return "i16";
        case i32:
            return "i32";
        case i64:
            return "i64";
        case u8:
            return "u8";
        case u16:
            return "u16";
        case u32:
            return "u32";
        case u64:
            return "u64";
        case isize:
            return "isize";
        case usize:
            return "usize";
        case f32:
            return "f32";
        case f64:
            return "f64";
        case str:
            return "str";
        case string:
            return "String";
        case view:
            return "View";
        case view_mut:
            return "ViewMut";
        case buffer:
            return "Buffer";
        case array:
            return "array";
        case option:
            return "Option";
        case result:
            return "Result";
        case alloc_error:
            return "AllocError";
        case file:
            return "File";
        case io_error:
            return "IoError";
        case structure:
            return "struct";
        case enumeration:
            return "enum";
        case generic_param:
            return "param";
    }
    return "?";
}

[[nodiscard]] constexpr std::string_view target_name(nex::analysis::TargetKind kind) noexcept {
    using enum nex::analysis::TargetKind;
    switch (kind) {
        case function:
            return "function";
        case method:
            return "method";
        case builtin_function:
            return "builtin_function";
        case builtin_member:
            return "builtin_member";
        case conversion:
            return "conversion";
        case enum_case:
            return "case";
        case field:
            return "field";
        case constant:
            return "constant";
        case binding:
            return "binding";
    }
    return "?";
}

// The declaring module, the names of the parents and the name, and where the name stands.
[[nodiscard]] inline std::string dump_symbol(const nex::names::Resolution& resolution,
                                             nex::names::SymbolId id) {
    const nex::names::Symbol& named = nex::names::symbol(resolution, id);
    std::string text = named.name;
    for (std::optional<nex::names::SymbolId> parent = named.parent; parent;
         parent = nex::names::symbol(resolution, *parent).parent) {
        text = std::format("{}.{}", nex::names::symbol(resolution, *parent).name, text);
    }
    if (named.module) {
        text = resolution.modules[named.module->index].path + ":" + text;
    }
    if (named.name_span) {
        text += std::format("@{}", named.name_span->begin);
    }
    return text;
}

// The whole type, where TypeTable::spell cuts it and names two types of one name alike. Not for
// scaling inputs: it writes every argument of every instance, and a shared part each time.
[[nodiscard]] inline std::string dump_type(const nex::analysis::TypeTable& types,
                                           const nex::names::Resolution& resolution,
                                           nex::analysis::TypeRef type) {
    std::string out;
    std::vector<std::variant<nex::analysis::TypeRef, std::string>> left{type};
    while (!left.empty()) {
        const std::variant<nex::analysis::TypeRef, std::string> next = std::move(left.back());
        left.pop_back();
        if (const auto* text = std::get_if<std::string>(&next)) {
            out += *text;
            continue;
        }
        const nex::analysis::TypeRef at = std::get<nex::analysis::TypeRef>(next);
        const nex::analysis::TypeData& data = types.get(at);
        out += kind_name(data.kind);
        if (data.symbol) {
            out += " " + dump_symbol(resolution, *data.symbol);
        }
        const std::vector<nex::analysis::TypeRef> arguments = types.arguments(at);
        if (arguments.empty() && !data.length) {
            continue;
        }
        // What is pushed last is written first.
        out += '[';
        left.emplace_back(std::string{"]"});
        if (data.length) {
            left.emplace_back(std::format("; {}", *data.length));
        }
        for (std::size_t index = arguments.size(); index > 0; --index) {
            left.emplace_back(arguments[index - 1]);
            if (index > 1) {
                left.emplace_back(std::string{", "});
            }
        }
    }
    return out;
}

[[nodiscard]] inline std::string dump_target(const nex::analysis::Analysis& analysis,
                                             const nex::names::Resolution& resolution,
                                             const std::optional<nex::analysis::Target>& target) {
    if (!target) {
        return "-";
    }
    std::string text{target_name(target->kind)};
    if (target->symbol) {
        text += " " + dump_symbol(resolution, *target->symbol);
    }
    if (!target->builtin_member.empty()) {
        text += std::format(" .{}", target->builtin_member);
    }
    if (target->kind == nex::analysis::TargetKind::conversion) {
        text += " " + dump_type(analysis.types, resolution, target->type);
    }
    return text;
}

// The path of the module whose file that is.
[[nodiscard]] inline std::string module_of(const nex::names::Package& package, nex::FileId file) {
    const auto found =
        std::ranges::find(package.modules, file, [](const nex::names::ParsedModule& parsed) {
            return parsed.tree.file();
        });
    return found == package.modules.end() ? std::string{"?"} : found->path;
}

// The tables of one module, one line each.
[[nodiscard]] inline std::string dump_module(const nex::names::Package& package,
                                             const nex::names::Resolution& resolution,
                                             const nex::analysis::Analysis& analysis,
                                             std::size_t index) {
    std::string out;
    const auto type = [&](nex::analysis::TypeRef ref) {
        return dump_type(analysis.types, resolution, ref);
    };
    const auto target = [&](const std::optional<nex::analysis::Target>& named) {
        return dump_target(analysis, resolution, named);
    };
    const nex::SyntaxTree& tree = package.modules[index].tree;
    const nex::analysis::ModuleTypes& tables = analysis.modules[index];
    const auto expr_at = [&tree](nex::ExprId expr) {
        const nex::Span at = tree.span(tree.expr(expr).span);
        return std::format("#{} {}..{}", expr.index, at.begin, at.end);
    };
    out += std::format("module {}\n", package.modules[index].path);
    for (std::uint32_t id = 0; id < tables.expressions.size(); ++id) {
        const nex::ExprId expr{.index = id};
        if (const auto& info = tables.expressions[id]) {
            out += std::format("expr {} {}", expr_at(expr), type(info->type));
            if (info->converted) {
                out += std::format(" -> {}", type(*info->converted));
            }
            out += '\n';
        }
        if (tables.targets[id]) {
            out += std::format("target {} {}\n", expr_at(expr), target(tables.targets[id]));
        }
    }
    for (std::uint32_t id = 0; id < tables.patterns.size(); ++id) {
        if (tables.patterns[id]) {
            out += std::format("pattern #{} {}\n", id, target(tables.patterns[id]));
        }
    }
    for (const auto& [expr, segments] : tables.paths) {
        for (std::size_t at = 0; at < segments.size(); ++at) {
            out += std::format("segment {} {} {} {}\n", expr_at(nex::ExprId{.index = expr}), at,
                               type(segments[at].type), target(segments[at].target));
        }
    }
    for (const auto& [site, bound] : tables.bindings) {
        if (const auto* stmt = std::get_if<nex::StmtId>(&site)) {
            out += std::format("binding stmt #{}", stmt->index);
        } else if (const auto* pattern = std::get_if<nex::PatternId>(&site)) {
            out += std::format("binding pattern #{}", pattern->index);
        } else if (const auto* caught = std::get_if<nex::ExprId>(&site)) {
            out += std::format("binding catch {}", expr_at(*caught));
        } else {
            const auto& parameter = std::get<nex::analysis::ParameterSite>(site);
            out +=
                std::format("binding parameter {} of fn #{}", parameter.index, parameter.fn.index);
        }
        out += std::format(" {}\n", type(bound));
    }
    return out;
}

// Every table of every module, the handoffs and the diagnostics, one line each.
[[nodiscard]] inline std::string dump(const nex::names::Package& package,
                                      const nex::names::Resolution& resolution,
                                      const nex::analysis::Analysis& analysis) {
    std::string out;
    for (std::uint32_t id = 0; id < analysis.types.size(); ++id) {
        out +=
            std::format("type {} {}\n", id,
                        dump_type(analysis.types, resolution, nex::analysis::TypeRef{.index = id}));
    }
    for (std::size_t index = 0; index < analysis.modules.size(); ++index) {
        out += dump_module(package, resolution, analysis, index);
    }
    for (const nex::analysis::Handoff& handoff : analysis.handoffs) {
        out +=
            std::format("handoff {} {}..{} reason {}\n", package.modules[handoff.module.index].path,
                        handoff.at.begin, handoff.at.end, std::to_underlying(handoff.reason));
    }
    for (const nex::Diagnostic& diagnostic : analysis.diagnostics) {
        out += std::format("diagnostic {}", diagnostic.code.text());
        if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
            out +=
                std::format(" {} {}..{}", module_of(package, span->file), span->begin, span->end);
        }
        out += std::format(" {}\n", diagnostic.message);
    }
    out += std::format("signatures rejected {}\n", analysis.signatures_rejected);
    return out;
}

}  // namespace analysis_fixture
