// What holds of the graphs of every accepted program: each body has one, each verifies, the same
// input prints the same bytes whatever the order of the modules, and a block ends in unreachable
// only after the last failed test of a match. The accepted programs are those of
// accepted_programs.hpp. Also the work counts and dependencies of a package, and what emit_cfg says
// of a graph that does not verify.
#include "accepted_programs.hpp"
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
using accepted_programs::checked_written;
using accepted_programs::corpus;
using accepted_programs::Program;
using analysis_fixture::type_check;
using analysis_fixture::Typed;
using flow_fixture::Draft;
using names_fixture::Module;
using nex::ExprId;
using nex::Span;
using nex::SyntaxTree;

[[nodiscard]] flow::GraphSet built(const Typed& typed) {
    return flow::build_graphs(typed.checked.map, typed.checked.package, typed.checked.resolution,
                              typed.analysis);
}

// What nex check --emit=cfg prints of the package; a graph that does not verify fails the test.
[[nodiscard]] std::string emitted(const Typed& typed) {
    const auto text = flow::emit_cfg(built(typed), typed.checked.map, typed.checked.resolution,
                                     typed.analysis.types);
    if (!text) {
        ADD_FAILURE() << text.error();
        return {};
    }
    return *text;
}

// The functions, methods, tests, field defaults and drop blocks of a package, counted by the nodes
// of its trees and not by the walk that builds the graphs. Every FnDecl has a body.
[[nodiscard]] std::size_t bodies(const nex::names::Package& package) {
    std::size_t found = 0;
    for (const nex::names::ParsedModule& module : package.modules) {
        const SyntaxTree& tree = module.tree;
        found += tree.fn_count();
        for (std::uint32_t id = 0; id < tree.decl_count(); ++id) {
            found += std::holds_alternative<nex::TestDecl>(tree.decl({.index = id}).data) ? 1U : 0U;
        }
        for (std::uint32_t id = 0; id < tree.member_count(); ++id) {
            const nex::MemberData& member = tree.member({.index = id}).data;
            const auto* field = std::get_if<nex::Field>(&member);
            const bool body = (field != nullptr && field->default_value) ||
                              std::holds_alternative<nex::DropBlock>(member);
            found += body ? 1U : 0U;
        }
    }
    return found;
}

// The arms of each match of a tree, by where the match begins and ends.
using Matches = std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t>;

[[nodiscard]] Matches matches_of(const SyntaxTree& tree) {
    Matches found;
    for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
        const nex::ExprNode& node = tree.expr(ExprId{.index = id});
        if (const auto* match = std::get_if<nex::Match>(&node.data)) {
            const Span at = tree.span(node.span);
            found.emplace(std::pair{at.begin, at.end}, tree.list(match->arms).size());
        }
    }
    return found;
}

// The ways into a block from reached blocks: how many there are, and how many of them are the edge
// of a case test that the value failed.
struct Ways {
    std::size_t all{};
    std::size_t failed_tests{};
};

[[nodiscard]] std::vector<Ways> ways_into(const flow::Graph& graph) {
    std::vector<Ways> ways(graph.blocks.size());
    const std::vector<bool> reached = flow::reachable(graph);
    for (std::size_t at = 0; at < graph.blocks.size(); ++at) {
        if (!reached[at]) {
            continue;
        }
        const flow::Terminator& end = graph.blocks[at].terminator;
        if (const auto* jump = std::get_if<flow::Jump>(&end)) {
            ++ways[jump->target.index].all;
        } else if (const auto* branch = std::get_if<flow::Branch>(&end)) {
            ++ways[branch->on_true.index].all;
            ++ways[branch->on_false.index].all;
        } else if (const auto* test = std::get_if<flow::CaseTest>(&end)) {
            ++ways[test->on_match.index].all;
            ++ways[test->on_other.index].all;
            ++ways[test->on_other.index].failed_tests;
        }
    }
    return ways;
}

// What is checked of each reached block that ends in unreachable, and how many there were.
struct Unreachables {
    std::size_t seen{};
    std::vector<std::string> stray;  // one line for each that is not where the spec puts one
};

// The one such block that the spec has is that after the last failed test of a match: its
// terminator spans a match, every way into it is a failed case test, and it holds nothing. A match
// with no arm has no test, and ends where its scrutinee is.
void check_unreachables(const flow::Graph& graph, const Matches& matches, Unreachables& found) {
    const std::vector<bool> reached = flow::reachable(graph);
    const std::vector<Ways> ways = ways_into(graph);
    for (std::size_t at = 0; at < graph.blocks.size(); ++at) {
        const flow::Block& block = graph.blocks[at];
        if (!reached[at] || !std::holds_alternative<flow::Unreachable>(block.terminator)) {
            continue;
        }
        ++found.seen;
        const auto match = matches.find({block.terminator_span.begin, block.terminator_span.end});
        const bool after_tests =
            block.instructions.empty() && ways[at].all > 0 && ways[at].all == ways[at].failed_tests;
        if (match == matches.end() || (match->second != 0 && !after_tests)) {
            found.stray.push_back(std::format("block {} at {}", at, block.terminator_span.begin));
        }
    }
}

// The calls of built-in methods in the graphs, and one line for each operand of theirs that is
// open: the built-in table gives every mode.
struct BuiltinCalls {
    std::size_t seen{};
    std::vector<std::string> open;
};

void check_builtin_calls(const flow::Graph& graph, BuiltinCalls& found) {
    std::vector<bool> unknown(graph.temps.size());
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read != nullptr && read->access == flow::Access::access_open) {
                unknown[read->result.index] = true;
            }
        }
    }
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* call = std::get_if<flow::CallInstr>(&instruction.data);
            if (call == nullptr) {
                continue;
            }
            const flow::Callee& callee = graph.callees[call->callee.index];
            if (callee.kind != flow::CalleeKind::builtin_member) {
                continue;
            }
            ++found.seen;
            for (const flow::Argument& argument : call->arguments) {
                if (argument.mode == flow::ArgumentMode::open || unknown[argument.value.index]) {
                    found.open.push_back(std::format("{}.{}", callee.owner, callee.name));
                }
            }
        }
    }
}

// Calls visit with every accepted program.
template <class Visit> void for_each_program(Visit visit) {
    for (const Program& program : corpus()) {
        SCOPED_TRACE(program.name);
        visit(program);
    }
    for (const Program& program : checked_written()) {
        SCOPED_TRACE(program.name);
        visit(program);
    }
}

// Lowers every body of the program and checks each graph; the count of its graphs.
[[nodiscard]] std::size_t check_graphs(const Typed& typed, Unreachables& unreachables,
                                       BuiltinCalls& built_in) {
    const flow::GraphSet set = built(typed);
    EXPECT_EQ(set.graphs.size(), bodies(typed.checked.package));
    std::vector<Matches> matches;
    matches.reserve(typed.checked.package.modules.size());
    for (const nex::names::ParsedModule& module : typed.checked.package.modules) {
        matches.push_back(matches_of(module.tree));
    }
    for (const flow::Graph& graph : set.graphs) {
        for (const flow::Problem& problem :
             flow::verify(graph, typed.analysis.types, flow::VerifyMode::resolved)) {
            ADD_FAILURE() << flow::print(graph, typed.checked.map, typed.checked.resolution,
                                         typed.analysis.types)
                          << problem.message;
        }
        check_unreachables(graph, matches[graph.module.index], unreachables);
        check_builtin_calls(graph, built_in);
    }
    return set.graphs.size();
}

TEST(FlowClosure, EveryAcceptedBodyLowersAndVerifies) {
    std::size_t graphs = 0;
    Unreachables unreachables;
    BuiltinCalls built_in;
    for_each_program([&](const Program& program) {
        graphs += check_graphs(program.typed, unreachables, built_in);
    });
    EXPECT_GE(corpus().size(), 38U);
    EXPECT_GT(graphs, corpus().size());
    EXPECT_GT(unreachables.seen, 0U);
    EXPECT_EQ(unreachables.stray, std::vector<std::string>{});
    EXPECT_GT(built_in.seen, 0U);
    EXPECT_EQ(built_in.open, std::vector<std::string>{});
}

// The check above fails for an unreachable that stands anywhere else.
TEST(FlowClosure, AnUnreachableElsewhereIsReported) {
    const flow_fixture::Lowered made =
        flow_fixture::lowered({{.path = "main",
                                .text = "enum E { a, b }\n"
                                        "fn f(e: E) -> u8 {\n"
                                        "    return match e { .a => 1, .b => 2 }\n"
                                        "}\n"}});
    ASSERT_EQ(made.graphs.graphs.size(), 1U);
    const Matches matches = matches_of(made.typed.checked.package.modules.front().tree);
    flow::Graph graph = made.graphs.graphs.front();
    Unreachables as_lowered;
    check_unreachables(graph, matches, as_lowered);
    EXPECT_EQ(as_lowered.seen, 1U);
    EXPECT_EQ(as_lowered.stray, std::vector<std::string>{});

    // The return, which a jump leads to.
    for (flow::Block& block : graph.blocks) {
        if (std::holds_alternative<flow::ReturnTerminator>(block.terminator)) {
            block.terminator = flow::Unreachable{};
        }
    }
    Unreachables changed;
    check_unreachables(graph, matches, changed);
    EXPECT_EQ(changed.seen, 2U);
    EXPECT_EQ(changed.stray.size(), 1U);
}

TEST(FlowClosure, PrintingTwiceGivesTheSameBytes) {
    for_each_program(
        [](const Program& program) { EXPECT_EQ(emitted(program.typed), emitted(program.typed)); });
}

// The modules of a program that is checked, as texts again.
[[nodiscard]] std::vector<Module> modules_of(const Typed& typed) {
    std::vector<Module> parts;
    parts.reserve(typed.checked.package.modules.size());
    for (const nex::names::ParsedModule& parsed : typed.checked.package.modules) {
        parts.push_back(
            Module{.path = parsed.path,
                   .text = std::string{
                       typed.checked.map.text(parsed.tree.file()).value_or(std::string_view{})}});
    }
    return parts;
}

// The files are numbered by the order in which the modules are given.
TEST(FlowClosure, ModuleOrderDoesNotChangeTheGraphs) {
    std::size_t packages = 0;
    for_each_program([&](const Program& program) {
        std::vector<Module> parts = modules_of(program.typed);
        if (parts.size() < 2) {
            return;
        }
        const std::string first = emitted(type_check(parts));
        std::ranges::reverse(parts);
        EXPECT_EQ(emitted(type_check(parts)), first);
        ++packages;
    });
    EXPECT_GT(packages, 0U);
}

// build_graphs keeps what visit_graphs gives: the same graphs in the same order, printing the same
// bytes. The order of the walk itself is pinned by WorkAndDependenciesMatchAFixture.
TEST(FlowClosure, VisitingGivesTheGraphsOfTheSet) {
    for_each_program([](const Program& program) {
        const Typed& typed = program.typed;
        std::vector<flow::Graph> visited;
        flow::visit_graphs(typed.checked.map, typed.checked.package, typed.checked.resolution,
                           typed.analysis,
                           [&visited](flow::Graph graph) { visited.push_back(std::move(graph)); });
        const flow::GraphSet set = built(typed);
        ASSERT_EQ(visited.size(), set.graphs.size());
        EXPECT_EQ(
            flow::print(flow::GraphSet{.graphs = std::move(visited)}, typed.checked.map,
                        typed.checked.resolution, typed.analysis.types),
            flow::print(set, typed.checked.map, typed.checked.resolution, typed.analysis.types));
    });
}

// The heading, the work counts and the dependencies of each graph.
[[nodiscard]] std::string work_lines(const Typed& typed) {
    const std::string text = flow::print(built(typed), typed.checked.map, typed.checked.resolution,
                                         typed.analysis.types, {.spans = false, .work = true});
    std::string found;
    for (const auto part : std::views::split(text, '\n')) {
        const std::string_view line{part};
        if (line.starts_with("fn ") || line.starts_with("default ") || line.starts_with("work: ") ||
            line.starts_with("uses: ")) {
            found += line;
            found += '\n';
        }
    }
    return found;
}

// Counted by hand. STEP and OWN are named only in the initializer of a local const, and LIMIT only
// in a comptime assert: both are dependencies, though nothing is lowered for them.
TEST(FlowClosure, WorkAndDependenciesMatchAFixture) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "import lib\n"
                                             "import lib.{LIMIT}\n"
                                             "const OWN: u8 = 1\n"
                                             "fn helper(n: u8) -> u8 { return n }\n"
                                             "struct Frame { size: u8 = lib.WIDTH, kind: u8 }\n"
                                             "fn run() -> u8 {\n"
                                             "    const step = lib.STEP + OWN\n"
                                             "    comptime assert(LIMIT > step)\n"
                                             "    let f = Frame { kind: helper(step) }\n"
                                             "    return lib.twice(f.size)\n"
                                             "}\n"},
                                    {.path = "lib",
                                     .text = "pub const LIMIT: u8 = 9\n"
                                             "pub const STEP: u8 = 2\n"
                                             "pub const WIDTH: u8 = 4\n"
                                             "pub fn twice(n: u8) -> u8 => n * 2\n"}});
    ASSERT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    EXPECT_EQ(work_lines(typed),
              "fn lib.twice\n"
              "work: nodes 3, blocks 2, instructions 4, temporaries 3\n"
              "uses: none\n"
              "fn main.helper\n"
              "work: nodes 3, blocks 2, instructions 2, temporaries 1\n"
              "uses: none\n"
              "default main.Frame.size\n"
              "work: nodes 1, blocks 2, instructions 2, temporaries 1\n"
              "uses: const lib.WIDTH\n"
              "fn main.run\n"
              "work: nodes 10, blocks 3, instructions 12, temporaries 6\n"
              "uses: const lib.STEP, const main.OWN, const lib.LIMIT, fn main.helper, "
              "default main.Frame.size, fn lib.twice\n");
}

// A temporary that is consumed twice, in a block of an exit chain.
TEST(FlowClosure, EmitNamesTheFirstProblem) {
    nex::SourceMap map;
    ASSERT_TRUE(map.add("src/main.nex", "x\n"));
    const nex::names::Resolution resolution;
    nex::analysis::TypeTable types;
    const nex::analysis::TypeRef u8 = types.of(nex::analysis::TypeKind::u8);

    Draft draft;
    const flow::TempId held = draft.add_temp(u8, true);
    const flow::LocalId kept = draft.add_local(flow::LocalKind::binding, "x", u8);
    const flow::BlockId body = draft.add_block();
    const flow::BlockId chain = draft.add_chain_block();
    draft.emit(body, flow::Begin{.item = held});
    draft.emit(body, flow::Const{.result = held, .value = std::uint64_t{0}});
    draft.emit(body, flow::Init{.local = kept, .value = held});
    draft.end(body, flow::Jump{.target = chain});
    draft.emit(chain, flow::Init{.local = kept, .value = held});
    draft.emit(chain, flow::EndScope{.item = held});
    draft.end(chain, flow::ReturnTerminator{});
    const flow::GraphSet graphs{.graphs = {draft.take()}};

    const auto text = flow::emit_cfg(graphs, map, resolution, types);
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error(), "fn ? @1:2: rule 4 in c1: %1 is consumed again");
}

// A graph that the lowering left with an open mark is a fault too.
TEST(FlowClosure, EmitNamesAnOpenMark) {
    nex::SourceMap map;
    ASSERT_TRUE(map.add("src/main.nex", "x\n"));
    const nex::names::Resolution resolution;
    nex::analysis::TypeTable types;

    Draft draft;
    const flow::TempId value = draft.add_temp(types.of(nex::analysis::TypeKind::u8), false);
    const flow::BlockId body = draft.add_block();
    draft.emit(body, flow::OpenValue{.result = value, .name = "x"});
    draft.end(body, flow::ReturnTerminator{});
    const flow::GraphSet graphs{.graphs = {draft.take()}};

    const auto text = flow::emit_cfg(graphs, map, resolution, types);
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error(), "fn ? @1:2: rule 6 in b0: a value is open");
}

}  // namespace
