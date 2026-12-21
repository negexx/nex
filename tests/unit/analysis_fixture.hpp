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

// The records of the analysis whose type holds handed_off or has an open length, each as the table
// and the place in it: the expressions (as typed and as converted), the segments of the paths, the
// bindings, the type arguments of the generic uses, the instances, and the declared and returned
// types.
[[nodiscard]] inline std::vector<std::string> open_records(const Typed& typed) {
    const nex::analysis::TypeTable& types = typed.analysis.types;
    std::vector<std::string> open;
    const auto type = [&](nex::analysis::TypeRef found, std::string_view table, std::uint32_t at) {
        if (types.has_handed_off(found)) {
            open.push_back(std::format("{} {}", table, at));
        }
        if (types.has_open_length(found)) {
            open.push_back(std::format("{} {} (open length)", table, at));
        }
    };
    // A list is asked once, by the flag that it has when it is made, and not read type by type: a
    // use may have thousands of arguments, and a package thousands of uses.
    const auto list = [&](nex::analysis::ListRef found, std::string_view table, std::uint32_t at) {
        if (types.has_handed_off(found)) {
            open.push_back(std::format("{} {}", table, at));
        }
    };
    for (const nex::analysis::ModuleTypes& module : typed.analysis.modules) {
        for (std::uint32_t at = 0; at < module.expressions.size(); ++at) {
            if (const auto& info = module.expressions[at]) {
                type(info->type, "expression", at);
                type(info->converted.value_or(info->type), "converted", at);
            }
        }
        for (const auto& [at, segments] : module.paths) {
            for (const nex::analysis::SegmentInfo& segment : segments) {
                type(segment.type, "path", at);
            }
        }
        for (const auto& [site, bound] : module.bindings) {
            type(bound, "binding", 0);
        }
        for (const auto* table : {&module.generic_uses, &module.generic_types}) {
            for (const auto& [at, use] : *table) {
                list(use.type_arguments, "use", at);
                list(use.arguments, "use", at);
            }
        }
    }
    for (std::uint32_t at = 0; at < typed.analysis.instances.size(); ++at) {
        list(typed.analysis.instances[at].type_arguments, "instance", at);
        list(typed.analysis.instances[at].arguments, "instance", at);
    }
    for (std::uint32_t at = 0; at < typed.analysis.declared.size(); ++at) {
        if (typed.analysis.declared[at]) {
            type(*typed.analysis.declared[at], "declared", at);
        }
    }
    for (const auto& [symbol, returned] : typed.analysis.returned) {
        type(returned, "returned", symbol.index);
    }
    return open;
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
