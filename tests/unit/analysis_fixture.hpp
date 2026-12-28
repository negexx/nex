// Shared by the checker tests: a package built from texts, resolved and then type checked, and the
// lookups that the tests make in it.
#pragma once

#include "analysis/analysis.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace analysis_fixture {

// What the statements of codes_in_body may use.
inline constexpr std::string_view kDecls{"struct Point { x: u8, y: u8 }\n"
                                         "enum E { bad, worse(u8) }\n"
                                         "fn byte() -> u8 { return 0 }\n"
                                         "fn fallible() -> u8 throws(E) { return 0 }\n"};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Typed {
    names_fixture::Checked checked;
    nex::analysis::Analysis analysis;
};

// The types of a list, in its order.
[[nodiscard]] inline std::vector<nex::analysis::TypeRef>
elements(const nex::analysis::TypeTable& types, nex::analysis::ListRef list) {
    std::vector<nex::analysis::TypeRef> found;
    std::vector<nex::analysis::ListRef> left{list};  // the nodes to read, the next one last
    while (!left.empty()) {
        const nex::analysis::ListNode node = types.list_node(left.back());
        left.pop_back();
        if (node.height == 0) {
            for (std::size_t at = 0; at < node.count; ++at) {
                found.push_back(nex::analysis::value_at(node, at));
            }
            continue;
        }
        for (std::size_t at = node.count; at-- > 0;) {
            left.push_back(nex::analysis::child_at(node, at));
        }
    }
    return found;
}

// What open_records has found: each record whose type holds handed_off or has an open length, as
// the table and the place in it.
struct OpenScan {
    std::reference_wrapper<const nex::analysis::TypeTable> types;
    std::vector<std::string> open;
};

inline void note_type(OpenScan& scan, nex::analysis::TypeRef found, std::string_view table,
                      std::uint32_t at) {
    if (scan.types.get().has_handed_off(found)) {
        scan.open.push_back(std::format("{} {}", table, at));
    }
    if (scan.types.get().has_open_length(found)) {
        scan.open.push_back(std::format("{} {} (open length)", table, at));
    }
}

// A list is asked once, by the flag that it has when it is made, and not read type by type: a use
// may have thousands of arguments, and a package thousands of uses.
inline void note_list(OpenScan& scan, nex::analysis::ListRef found, std::string_view table,
                      std::uint32_t at) {
    if (scan.types.get().has_handed_off(found)) {
        scan.open.push_back(std::format("{} {}", table, at));
    }
}

// The segments of each path that has any, in ExprId order.
[[nodiscard]] inline std::vector<
    std::pair<std::uint32_t, std::span<const nex::analysis::SegmentInfo>>>
paths_of(const nex::analysis::ModuleTypes& module) {
    std::vector<std::pair<std::uint32_t, std::span<const nex::analysis::SegmentInfo>>> paths;
    for (std::uint32_t at = 0; at < module.paths.keys(); ++at) {
        if (const auto segments = module.paths.find(at); !segments.empty()) {
            paths.emplace_back(at, segments);
        }
    }
    return paths;
}

// The targets that the module has, in ExprId order.
[[nodiscard]] inline std::vector<nex::analysis::Target>
targets_of(const nex::analysis::ModuleTypes& module) {
    std::vector<nex::analysis::Target> targets;
    for (std::uint32_t at = 0; at < module.targets.size(); ++at) {
        if (const auto& target = module.targets[at]) {
            targets.push_back(*target);
        }
    }
    return targets;
}

// The expressions (as typed and as converted), the segments of the paths, the bindings and the
// type arguments of the generic uses of one module.
inline void scan_module(OpenScan& scan, const nex::analysis::ModuleTypes& module) {
    for (std::uint32_t at = 0; at < module.expressions.size(); ++at) {
        if (const auto& info = module.expressions[at]) {
            note_type(scan, info->type, "expression", at);
            note_type(scan, info->converted.value_or(info->type), "converted", at);
        }
    }
    for (const auto& [at, segments] : paths_of(module)) {
        for (const nex::analysis::SegmentInfo& segment : segments) {
            note_type(scan, segment.type, "path", at);
        }
    }
    for (const auto& [site, bound] : module.bindings.entries()) {
        note_type(scan, bound, "binding", 0);
    }
    for (const auto* table : {&module.generic_uses, &module.generic_types}) {
        for (const auto& [at, use] : *table) {
            note_list(scan, use.type_arguments, "use", at);
            note_list(scan, use.arguments, "use", at);
        }
    }
}

// The records of the analysis whose type holds handed_off or has an open length, each as the table
// and the place in it: the expressions (as typed and as converted), the segments of the paths, the
// bindings, the type arguments of the generic uses, the instances, and the declared and returned
// types.
[[nodiscard]] inline std::vector<std::string> open_records(const Typed& typed) {
    OpenScan scan{.types = typed.analysis.types, .open = {}};
    for (const nex::analysis::ModuleTypes& module : typed.analysis.modules) {
        scan_module(scan, module);
    }
    for (std::uint32_t at = 0; at < typed.analysis.instances.size(); ++at) {
        note_list(scan, typed.analysis.instances[at].type_arguments, "instance", at);
        note_list(scan, typed.analysis.instances[at].arguments, "instance", at);
    }
    for (std::uint32_t at = 0; at < typed.analysis.declared.size(); ++at) {
        if (const std::optional<nex::analysis::TypeRef> declared = typed.analysis.declared[at]) {
            note_type(scan, *declared, "declared", at);
        }
    }
    for (const auto& [symbol, returned] : typed.analysis.returned) {
        note_type(scan, returned, "returned", symbol.index);
    }
    return std::move(scan.open);
}

// No recorded expression, binding or segment type, and no type argument of a use, holds handed_off
// or has an open length.
inline void expect_closed(const Typed& typed) {
    EXPECT_EQ(open_records(typed), std::vector<std::string>{});
}

// Resolves the modules (ADD_FAILURE on any name diagnostic) and then type checks them. The checker
// takes no package with a name error, so such a package gets an empty analysis. Whatever the
// package, no recorded type holds handed_off after (expect_closed): it is a placeholder of
// inference, and the checker closes it or reports it.
[[nodiscard]] inline Typed type_check(std::vector<names_fixture::Module> modules,
                                      const nex::analysis::Options& options = {}) {
    names_fixture::Checked checked = names_fixture::check(std::move(modules));
    nex::analysis::Analysis analysis;
    if (checked.resolution.diagnostics.empty()) {
        analysis =
            nex::analysis::analyze(checked.map, checked.package, checked.resolution, options);
    } else {
        EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    }
    Typed typed{.checked = std::move(checked), .analysis = std::move(analysis)};
    expect_closed(typed);
    return typed;
}

// The type diagnostics of one module "main", in order.
[[nodiscard]] inline std::vector<names_fixture::Reported> type_errors(std::string main_text) {
    const Typed typed = type_check({{.path = "main", .text = std::move(main_text)}});
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

// The codes of the type diagnostics of the statements, wrapped as the body of "fn f()" after the
// declarations. A diagnostic that is not in the statements is a failure.
[[nodiscard]] inline std::vector<std::string> codes_in_body(std::string_view declarations,
                                                            std::string_view statements) {
    const auto lines_in = [](std::string_view text) {
        return static_cast<std::uint64_t>(std::ranges::count(text, '\n'));
    };
    // The statements start on the line after "fn f() {".
    const std::uint64_t first = lines_in(declarations) + 2;
    const std::uint64_t last = first + lines_in(statements);
    std::vector<std::string> codes;
    for (const names_fixture::Reported& reported :
         type_errors(std::format("{}fn f() {{\n{}\n}}\n", declarations, statements))) {
        if (reported.module != "main" || reported.line < first || reported.line > last) {
            ADD_FAILURE() << "a diagnostic outside the statements: " << reported.code << " line "
                          << reported.line;
        }
        codes.push_back(reported.code);
    }
    return codes;
}

}  // namespace analysis_fixture
