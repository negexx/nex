// Shared by the lowering tests: a package that is checked, lowered and run in the interpreter of
// the IR, and the end of a run as a text that a test can state.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "ir/eval.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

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

namespace lower_fixture {

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Made {
    analysis_fixture::Typed typed;
    nex::lower::Lowered lowered;
};

// Lowers the modules, which must pass every check (ADD_FAILURE otherwise, and where the lowering
// finds a fault of the compiler).
[[nodiscard]] inline Made made(std::vector<names_fixture::Module> modules,
                               const nex::lower::Options& options = {}) {
    Made result{.typed = analysis_fixture::type_check(std::move(modules), {.keep_constants = true}),
                .lowered = {}};
    const auto& [checked, analysis] = result.typed;
    if (!checked.resolution.diagnostics.empty() || !analysis.diagnostics.empty()) {
        EXPECT_EQ(names_fixture::reported_of(checked, analysis.diagnostics),
                  std::vector<names_fixture::Reported>{});
        return result;
    }
    const auto owned = nex::analysis::ownership::check(
        checked.map, checked.package, checked.resolution, analysis, nex::kNoDiagnosticLimit);
    if (!owned || !owned->empty()) {
        ADD_FAILURE() << (owned ? owned->front().message : owned.error());
        return result;
    }
    auto lowered =
        nex::lower::lower(checked.map, checked.package, checked.resolution, analysis, options);
    if (!lowered) {
        ADD_FAILURE() << "a fault of the compiler: " << lowered.error();
        return result;
    }
    result.lowered = std::move(*lowered);
    return result;
}

// One module "main".
[[nodiscard]] inline Made made_one(std::string text, const nex::lower::Options& options = {}) {
    return made({{.path = "main", .text = std::move(text)}}, options);
}

[[nodiscard]] inline std::string_view source_of(const Made& made, nex::Span span) {
    return made.typed.checked.map.text(span.file)
        .value_or(std::string_view{})
        .substr(span.begin, span.end - span.begin);
}

// Each diagnostic as "NX1001 'source': message", in order.
[[nodiscard]] inline std::vector<std::string> reports(const Made& made) {
    std::vector<std::string> all;
    for (const nex::Diagnostic& one : made.lowered.diagnostics) {
        const auto* span = std::get_if<nex::Span>(&one.primary);
        all.push_back(std::format("{} '{}': {}", one.code.text(),
                                  span != nullptr ? source_of(made, *span) : "", one.message));
    }
    return all;
}

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Ran {
    Made made;
    nex::ir::eval::Outcome outcome;
};

// The functions of the name, or the tests of the string token, in source order. Two tests may have
// one description.
[[nodiscard]] inline std::vector<nex::ir::FunctionId> functions_named(const Made& made,
                                                                      std::string_view name) {
    std::vector<nex::ir::FunctionId> found;
    const std::vector<nex::ir::Function>& functions = made.lowered.module.functions;
    for (std::uint32_t at = 0; at < functions.size(); ++at) {
        if (functions[at].name == name) {
            found.push_back({.index = at});
        }
    }
    return found;
}

// Runs a function of a package that is lowered already.
[[nodiscard]] inline nex::ir::eval::Outcome run(const Made& made, nex::ir::FunctionId function,
                                                std::vector<nex::ir::eval::Value> arguments,
                                                const nex::ir::eval::Script& script = {}) {
    return nex::ir::eval::run(made.lowered.module, function, std::move(arguments), script);
}

// The same, by its name, such as "main.f", or by the string token of a test. A name that is not
// lowered, or that two have, is a failure: functions_named tells those apart.
[[nodiscard]] inline nex::ir::eval::Outcome run(const Made& made, std::string_view function,
                                                std::vector<nex::ir::eval::Value> arguments,
                                                const nex::ir::eval::Script& script = {}) {
    const std::vector<nex::ir::FunctionId> found = functions_named(made, function);
    if (found.size() > 1) {
        ADD_FAILURE() << found.size() << " functions are named " << function;
        return {.end = nex::ir::eval::Fault{.message = "ambiguous"}, .events = {}};
    }
    if (found.empty() || made.lowered.module.functions[found.front().index].blocks.empty()) {
        ADD_FAILURE() << function << " is not lowered";
        return {.end = nex::ir::eval::Fault{.message = "not lowered"}, .events = {}};
    }
    return run(made, found.front(), std::move(arguments), script);
}

// Lowers the modules, of which nothing is left out, and runs one function.
[[nodiscard]] inline Ran run(std::vector<names_fixture::Module> modules, std::string_view function,
                             std::vector<nex::ir::eval::Value> arguments,
                             const nex::ir::eval::Script& script = {}) {
    Ran ran{.made = made(std::move(modules)), .outcome = {}};
    EXPECT_EQ(reports(ran.made), std::vector<std::string>{});
    ran.outcome = run(ran.made, function, std::move(arguments), script);
    return ran;
}

[[nodiscard]] constexpr std::string_view to_string(nex::ir::TrapKind kind) noexcept {
    using enum nex::ir::TrapKind;
    switch (kind) {
        case overflow:
            return "overflow";
        case zero_divisor:
            return "zero divisor";
        case index:
            return "index";
        case range:
            return "range";
        case assertion:
            return "assertion";
        case no_capacity:
            return "no capacity";
    }
    std::unreachable();
}

// A scalar or str as the source writes it, "nothing" for void and "a value" for any other.
[[nodiscard]] inline std::string text_of(const nex::ir::eval::Value& value) {
    if (const auto* number = std::get_if<nex::ir::eval::Number>(&value.data)) {
        return std::format("{}{}", number->negative ? "-" : "", number->magnitude);
    }
    if (const auto* flag = std::get_if<bool>(&value.data)) {
        return std::format("{}", *flag);
    }
    if (const auto* text = std::get_if<nex::ir::eval::Text>(&value.data)) {
        return std::format("\"{}\"", bytes_of(*text));
    }
    return std::holds_alternative<std::monostate>(value.data) ? "nothing" : "a value";
}

// The value that the run gives, "trap index at 'v[i]'" with the source of the trap, "fault: ..."
// or "limit".
[[nodiscard]] inline std::string end_of(const Made& made, const nex::ir::eval::Outcome& outcome) {
    if (const auto* value = std::get_if<nex::ir::eval::Value>(&outcome.end)) {
        return text_of(*value);
    }
    if (const auto* trap = std::get_if<nex::ir::eval::Trap>(&outcome.end)) {
        return std::format("trap {} at '{}'", to_string(trap->kind), source_of(made, trap->span));
    }
    if (const auto* fault = std::get_if<nex::ir::eval::Fault>(&outcome.end)) {
        return std::format("fault: {}", fault->message);
    }
    return "limit";
}

// The end of a run of a function of one module "main".
[[nodiscard]] inline std::string result_of(std::string text, std::string_view function,
                                           std::vector<nex::ir::eval::Value> arguments = {}) {
    const Ran ran =
        run({{.path = "main", .text = std::move(text)}}, function, std::move(arguments));
    return end_of(ran.made, ran.outcome);
}

// The source of each failure, such as "expect.equal(x, 1)", in the order of the record.
[[nodiscard]] inline std::vector<std::string> failures_of(const Made& made,
                                                          const nex::ir::eval::Outcome& outcome) {
    std::vector<std::string> sites;
    sites.reserve(outcome.failures.size());
    for (const nex::ir::eval::Failure& failure : outcome.failures) {
        sites.emplace_back(source_of(made, failure.site));
    }
    return sites;
}

// The names of the functions that the run entered, in order.
[[nodiscard]] inline std::vector<std::string> calls_of(const nex::ir::eval::Outcome& outcome) {
    std::vector<std::string> calls;
    for (const nex::ir::eval::Event& event : outcome.events) {
        if (event.kind == nex::ir::eval::EventKind::called) {
            calls.push_back(event.name);
        }
    }
    return calls;
}

}  // namespace lower_fixture
