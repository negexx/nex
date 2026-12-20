// Shared by the checker tests: a package built from texts, resolved and then type checked, and the
// lookups that the tests make in it.
#pragma once

#include "analysis/analysis.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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

// Resolves the modules (ADD_FAILURE on any name diagnostic) and then type checks them. The checker
// takes no package with a name error, so such a package gets an empty analysis.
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
    return Typed{.checked = std::move(checked), .analysis = std::move(analysis)};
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
