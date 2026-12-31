// The corpus in the IR (slice 9 spec, IR-CORPUS). The cases that say "runs: slice 9" run in the
// interpreter with each push failing in turn. Their results and events are worked out by hand from
// docs/reference.md, Cleanup order and Take arguments of failing calls. Every accepted
// program is lowered: a body without IR is reported, and the text is the same every time and in
// every order of the modules.
#include "accepted_programs.hpp"
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "lower/codes.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "names/package.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/text_render.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using accepted_programs::checked_written;
using accepted_programs::corpus;
using accepted_programs::Program;
using analysis_fixture::type_check;
using analysis_fixture::Typed;
using lower_fixture::Made;
using lower_fixture::reports;
using names_fixture::Checked;
using names_fixture::Module;
using nex::ir::kResultErr;
using nex::ir::kResultOk;
using nex::ir::eval::chosen;
using nex::ir::eval::file;
using nex::ir::eval::number;
using nex::ir::eval::Outcome;
using nex::ir::eval::reference_to;
using nex::ir::eval::Script;
using nex::ir::eval::Storage;
using nex::ir::eval::store;
using nex::ir::eval::Value;
using nex::ir::eval::vec;
using Strings = std::vector<std::string>;

[[nodiscard]] std::vector<Module> modules_of(const Checked& checked) {
    std::vector<Module> parts;
    parts.reserve(checked.package.modules.size());
    for (const nex::names::ParsedModule& parsed : checked.package.modules) {
        parts.push_back(Module{
            .path = parsed.path,
            .text =
                std::string{checked.map.text(parsed.tree.file()).value_or(std::string_view{})}});
    }
    return parts;
}

// ----- The cases that run -----

constexpr std::string_view kEncodeCase{"pass/row5_push_fails_midway.nex"};
constexpr std::string_view kStoreCase{"pass/push_takes_file.nex"};

// A case that runs, lowered with nothing left out.
[[nodiscard]] Made made_case(std::string_view name) {
    const auto found = std::ranges::find(corpus(), name, &Program::name);
    if (found == corpus().end()) {
        ADD_FAILURE() << name << " is not in the corpus";
        return {};
    }
    Made made = lower_fixture::made(modules_of(found->typed.checked));
    EXPECT_EQ(reports(made), Strings{});
    return made;
}

[[nodiscard]] Strings events_of(const Outcome& outcome) {
    Strings events;
    for (const nex::ir::eval::Event& event : outcome.events) {
        events.push_back(nex::ir::eval::to_string(event));
    }
    return events;
}

// One run: which push fails, what the function gives, the events after its entry, and what the
// Vec of the caller holds then. An empty Vec has no room, so each push is an allocation.
struct Row {
    Script script;
    Value result;
    Strings events;
    std::vector<Value> kept;
    std::uint64_t spare = 0;
};

[[nodiscard]] Script failing_push(std::uint32_t push) { return {.failing_allocations = {push}}; }

[[nodiscard]] Value done() { return chosen(kResultOk); }

[[nodiscard]] Value out_of_memory() { return chosen(kResultErr, {chosen(0)}); }

// Runs the function on a Vec that the caller lends and on what it takes.
void expect_run(const Made& made, std::string_view function, const std::vector<Value>& taken,
                const Row& row) {
    const std::shared_ptr<Storage> lent = store(vec(0));
    std::vector<Value> arguments{reference_to(lent)};
    arguments.insert(arguments.end(), taken.begin(), taken.end());
    const Outcome outcome = lower_fixture::run(made, function, std::move(arguments), row.script);
    const auto* result = std::get_if<Value>(&outcome.end);
    ASSERT_NE(result, nullptr) << lower_fixture::end_of(made, outcome);
    EXPECT_EQ(*result, row.result);
    Strings events{std::format("called {}", function)};
    events.insert(events.end(), row.events.begin(), row.events.end());
    EXPECT_EQ(events_of(outcome), events);
    EXPECT_EQ(lent->value, vec(0, row.kept, row.spare));
}

// Another case that says it runs needs a test here.
TEST(LowerCorpus, TheCasesThatRunAreThoseTestedHere) {
    Strings found;
    for (const Program& program : corpus()) {
        if (std::ranges::any_of(modules_of(program.typed.checked), [](const Module& module) {
                return module.text.contains("//! runs: slice 9");
            })) {
            found.push_back(program.name);
        }
    }
    EXPECT_EQ(found, (Strings{std::string{kStoreCase}, std::string{kEncodeCase}}));
}

// What was pushed before the failure stays, and spare is cleaned once on every path.
TEST(LowerCorpus, EncodeWithEachPushFailingInTurn) {
    const Made made = made_case(kEncodeCase);
    const std::string one{"allocated 0 provider 0 size 1 align 1"};
    const std::string two{"allocated 1 provider 0 size 2 align 1"};
    const std::string four{"allocated 2 provider 0 size 4 align 1"};
    const std::string first_gone{"released 0 provider 0 size 1 align 1"};
    const std::string second_gone{"released 1 provider 0 size 2 align 1"};
    const std::string spare{"cleaned 1 Vec"};
    const std::vector<Row> rows{
        {.script = {},
         .result = done(),
         .events = {one, two, first_gone, four, second_gone, spare},
         .kept = {number(1), number(2), number(3)},
         .spare = 1},
        {.script = failing_push(0), .result = out_of_memory(), .events = {spare}, .kept = {}},
        {.script = failing_push(1),
         .result = out_of_memory(),
         .events = {one, spare},
         .kept = {number(1)}},
        {.script = failing_push(2),
         .result = out_of_memory(),
         .events = {one, two, first_gone, spare},
         .kept = {number(1), number(2)}},
    };
    for (const Row& row : rows) {
        expect_run(made, "row5_push_fails_midway.encode", {vec(1)}, row);
    }
}

// A File is in the Vec or is cleaned once: by the push that took it and failed, or as a
// parameter that no push has taken.
TEST(LowerCorpus, StoreWithEachPushFailingInTurn) {
    const Made made = made_case(kStoreCase);
    const std::string grown{"allocated 0 provider 0 size 8 align 8"};
    const std::string more{"allocated 1 provider 0 size 16 align 8"};
    const std::string gone{"released 0 provider 0 size 8 align 8"};
    const std::vector<Row> one{
        {.script = {}, .result = done(), .events = {grown}, .kept = {file(1, "a")}},
        {.script = failing_push(0),
         .result = out_of_memory(),
         .events = {"cleaned 1 a"},
         .kept = {}},
    };
    for (const Row& row : one) {
        expect_run(made, "push_takes_file.store", {file(1, "a")}, row);
    }
    const std::vector<Row> two{
        {.script = {},
         .result = done(),
         .events = {grown, more, gone},
         .kept = {file(1, "a"), file(2, "b")}},
        {.script = failing_push(0),
         .result = out_of_memory(),
         .events = {"cleaned 1 a", "cleaned 2 b"},
         .kept = {}},
        {.script = failing_push(1),
         .result = out_of_memory(),
         .events = {grown, "cleaned 2 b"},
         .kept = {file(1, "a")}},
    };
    for (const Row& row : two) {
        expect_run(made, "push_takes_file.store_two", {file(1, "a"), file(2, "b")}, row);
    }
}

// ----- Every accepted program -----

[[nodiscard]] nex::analysis::Analysis analysed(const Checked& checked) {
    return nex::analysis::analyze(checked.map, checked.package, checked.resolution,
                                  {.keep_constants = true});
}

// Lowers a package, with no limit on what is reported. A fault of the compiler, which IR that does
// not verify is too, fails the test.
[[nodiscard]] nex::lower::Lowered lowered(const Checked& checked,
                                          const nex::analysis::Analysis& analysis) {
    auto made = nex::lower::lower(checked.map, checked.package, checked.resolution, analysis,
                                  {.max_diagnostics = nex::kNoDiagnosticLimit});
    if (!made) {
        ADD_FAILURE() << "a fault of the compiler: " << made.error();
        return {};
    }
    return std::move(*made);
}

// What nex check --emit=ir writes to its two streams, checked and lowered anew.
[[nodiscard]] std::string emitted(const Checked& checked) {
    const nex::lower::Lowered made = lowered(checked, analysed(checked));
    return nex::ir::print(made.module) + nex::render_text(checked.map, made.diagnostics);
}

// The programs that nex check accepts. The fail/ cases of ownership are in corpus() too.
template <class Visit> void for_each_accepted(Visit visit) {
    const auto visit_owned = [&visit](const Program& program) {
        SCOPED_TRACE(program.name);
        const Typed& typed = program.typed;
        const auto found = nex::analysis::ownership::check(typed.checked.map, typed.checked.package,
                                                           typed.checked.resolution, typed.analysis,
                                                           nex::kNoDiagnosticLimit);
        ASSERT_TRUE(found) << found.error();
        if (found->empty()) {
            visit(typed.checked);
        }
    };
    std::ranges::for_each(corpus(), visit_owned);
    std::ranges::for_each(checked_written(), visit_owned);
}

// The bodies of a package that have IR. The others must be reported, each once.
[[nodiscard]] std::size_t lowered_bodies(const Checked& checked) {
    const nex::analysis::Analysis analysis = analysed(checked);
    const nex::lower::Lowered made = lowered(checked, analysis);
    EXPECT_TRUE(nex::ir::verify(made.module).empty());
    EXPECT_TRUE(std::ranges::all_of(made.diagnostics, [](const nex::Diagnostic& diagnostic) {
        return diagnostic.code == nex::lower::kNotLowered;
    })) << nex::render_text(checked.map, made.diagnostics);
    std::size_t graphs = 0;
    nex::analysis::flow::visit_graphs(checked.map, checked.package, checked.resolution, analysis,
                                      [&graphs](const nex::analysis::flow::Graph&) { ++graphs; });
    const auto with_body = static_cast<std::size_t>(
        std::ranges::count_if(made.module.functions, [](const nex::ir::Function& function) {
            return !function.blocks.empty();
        }));
    EXPECT_EQ(with_body + made.diagnostics.size(), graphs);
    return with_body;
}

TEST(LowerCorpus, EveryBodyIsLoweredOrReported) {
    std::size_t programs = 0;
    std::size_t bodies = 0;
    for_each_accepted([&](const Checked& checked) {
        bodies += lowered_bodies(checked);
        ++programs;
    });
    EXPECT_GE(programs, accepted_programs::pass_packages());
    EXPECT_GT(bodies, programs);
}

TEST(LowerCorpus, TheTextIsTheSameEveryTime) {
    std::size_t programs = 0;
    for_each_accepted([&programs](const Checked& checked) {
        EXPECT_EQ(emitted(checked), emitted(checked));
        ++programs;
    });
    EXPECT_GE(programs, accepted_programs::pass_packages());
}

// The text of the modules in the order given, which are checked without a report.
[[nodiscard]] std::string text_of(const std::vector<Module>& ordered) {
    const Typed typed = type_check(ordered);
    EXPECT_TRUE(typed.analysis.diagnostics.empty());
    return emitted(typed.checked);
}

void expect_one_text_in_every_order(std::vector<Module> parts) {
    ASSERT_LE(parts.size(), 5U) << "too many orders to try them all";
    std::ranges::sort(parts, {}, &Module::path);
    const std::string first = text_of(parts);
    EXPECT_FALSE(first.empty());
    while (std::ranges::next_permutation(parts, {}, &Module::path).found) {
        EXPECT_EQ(text_of(parts), first);
    }
}

// The files are numbered by the order in which the modules are given.
TEST(LowerCorpus, ModuleOrderDoesNotChangeTheText) {
    std::size_t packages = 0;
    for_each_accepted([&packages](const Checked& checked) {
        std::vector<Module> parts = modules_of(checked);
        if (parts.size() < 2) {
            return;
        }
        expect_one_text_in_every_order(std::move(parts));
        ++packages;
    });
    EXPECT_GT(packages, 0U);
}

}  // namespace
