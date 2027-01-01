// Shared by the control-flow graph tests: a graph written by hand, one thing at a time, and the
// graphs that are lowered from the texts of a package.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "expect_same.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace flow_fixture {

// The span of everything in a drafted graph.
inline constexpr nex::Span kSpan{.file = {.index = 0, .revision = 1}, .begin = 1, .end = 2};

// Builds a graph. Each add gives the ID of what it added.
class Draft {
public:
    [[nodiscard]] nex::analysis::flow::Graph& graph() noexcept { return graph_; }

    nex::analysis::flow::TempId add_temp(nex::analysis::TypeRef type, bool owned) {
        graph_.temps.push_back({.type = type, .span = kSpan, .owned = owned});
        return {.index = last(graph_.temps.size())};
    }

    nex::analysis::flow::LocalId add_local(nex::analysis::flow::LocalKind kind,
                                           std::string_view name,
                                           nex::analysis::TypeRef type = {}) {
        graph_.locals.push_back({.kind = kind, .name = name, .type = type, .span = kSpan});
        return {.index = last(graph_.locals.size())};
    }

    nex::analysis::flow::BlockId add_block() {
        graph_.blocks.push_back({.instructions = {}, .span = kSpan});
        return {.index = last(graph_.blocks.size())};
    }

    // A block of an exit chain.
    nex::analysis::flow::BlockId add_chain_block() {
        const nex::analysis::flow::BlockId block = add_block();
        graph_.blocks[block.index].chain = true;
        return block;
    }

    // What a graph keeps beside its instructions and blocks.
    nex::analysis::flow::CalleeId callee(const nex::analysis::flow::Callee& callee) {
        graph_.callees.push_back(callee);
        return {.index = last(graph_.callees.size())};
    }

    std::uint32_t open_name(std::string_view name) {
        graph_.open_names.push_back(name);
        return last(graph_.open_names.size());
    }

    nex::analysis::flow::CaseTest case_test(nex::analysis::flow::CaseSubject subject,
                                            nex::analysis::flow::BlockId on_match,
                                            nex::analysis::flow::BlockId on_other) {
        graph_.case_subjects.push_back(std::move(subject));
        return {.subject = last(graph_.case_subjects.size()),
                .on_match = on_match,
                .on_other = on_other};
    }

    void emit(nex::analysis::flow::BlockId block, nex::analysis::flow::InstructionData data) {
        graph_.blocks[block.index].instructions.push_back({.data = std::move(data), .span = kSpan});
    }

    void end(nex::analysis::flow::BlockId block, nex::analysis::flow::Terminator terminator) {
        graph_.blocks[block.index].terminator = terminator;
        graph_.blocks[block.index].terminator_span = kSpan;
    }

    // The graph drafted so far. The draft is spent.
    [[nodiscard]] nex::analysis::flow::Graph take() { return std::move(graph_); }

private:
    [[nodiscard]] static std::uint32_t last(std::size_t size) noexcept {
        return static_cast<std::uint32_t>(size - 1);
    }

    nex::analysis::flow::Graph graph_{.site = {},
                                      .name = {},
                                      .span = kSpan,
                                      .parameters = {},
                                      .locals = {},
                                      .temps = {},
                                      .blocks = {},
                                      .dependencies = {}};
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Lowered {
    analysis_fixture::Typed typed;
    nex::analysis::flow::GraphSet graphs;
};

[[nodiscard]] inline std::string text_of(const Lowered& lowered,
                                         const nex::analysis::flow::Graph& graph,
                                         nex::analysis::flow::PrintOptions options) {
    return nex::analysis::flow::print(graph, lowered.typed.checked.map,
                                      lowered.typed.checked.resolution,
                                      lowered.typed.analysis.types, options);
}

// The graphs of the modules, which must type check with no diagnostic; every graph verifies in
// resolved mode (ADD_FAILURE with the problems otherwise).
[[nodiscard]] inline Lowered lowered(std::vector<names_fixture::Module> modules) {
    namespace flow = nex::analysis::flow;
    Lowered made{.typed = analysis_fixture::type_check(std::move(modules)), .graphs = {}};
    const analysis_fixture::Typed& typed = made.typed;
    if (!typed.checked.resolution.diagnostics.empty() || !typed.analysis.diagnostics.empty()) {
        EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
                  std::vector<names_fixture::Reported>{});
        return made;
    }
    made.graphs = flow::build_graphs(typed.checked.map, typed.checked.package,
                                     typed.checked.resolution, typed.analysis);
    for (const flow::Graph& graph : made.graphs.graphs) {
        const std::vector<flow::Problem> problems =
            flow::verify(graph, typed.analysis.types, flow::VerifyMode::resolved);
        if (problems.empty()) {
            continue;
        }
        std::string found;
        for (const flow::Problem& problem : problems) {
            found += std::format("block {}: {}\n",
                                 problem.block ? std::to_string(problem.block->index) : "-",
                                 problem.message);
        }
        ADD_FAILURE() << found << text_of(made, graph, {.spans = false, .work = false});
    }
    return made;
}

// The graph of that name in module "main" ("add", "Counter.bump", "\"name\"" for a test);
// ADD_FAILURE and nullptr when there is none.
[[nodiscard]] inline const nex::analysis::flow::Graph* graph_of(const Lowered& lowered,
                                                                std::string_view name) {
    const nex::names::Resolution& resolution = lowered.typed.checked.resolution;
    for (const nex::analysis::flow::Graph& graph : lowered.graphs.graphs) {
        if (lowered.typed.checked.package.modules[graph.module.index].path != "main") {
            continue;
        }
        std::string own{graph.name};
        if (graph.symbol) {
            const nex::names::Symbol& symbol = nex::names::symbol(resolution, *graph.symbol);
            own = symbol.parent
                      ? std::format("{}.{}", nex::names::symbol(resolution, *symbol.parent).name,
                                    symbol.name)
                      : symbol.name;
        }
        if (own == name) {
            return &graph;
        }
    }
    ADD_FAILURE() << "no graph " << name;
    return nullptr;
}

// The printed graph of that name, with spans and work off unless asked.
[[nodiscard]] inline std::string printed(const Lowered& lowered, std::string_view name,
                                         nex::analysis::flow::PrintOptions options = {
                                             .spans = false, .work = false}) {
    const nex::analysis::flow::Graph* graph = graph_of(lowered, name);
    return graph != nullptr ? text_of(lowered, *graph, options) : std::string{};
}

// The first case test of a whole scrutinee or join: what it tests, and the block of its arm.
struct TestedArm {
    nex::analysis::flow::CaseSubject subject;
    nex::analysis::flow::LocalId source;
    std::size_t arm{};
};

[[nodiscard]] inline std::optional<TestedArm>
first_tested_arm(const nex::analysis::flow::Graph& graph) {
    namespace flow = nex::analysis::flow;
    for (const flow::Block& block : graph.blocks) {
        const auto* test = std::get_if<flow::CaseTest>(&block.terminator);
        if (test == nullptr) {
            continue;
        }
        const flow::CaseSubject& tested = graph.case_subjects[test->subject];
        const auto* local = std::get_if<flow::LocalId>(&tested.place.root);
        if (local == nullptr || !tested.place.projections.empty()) {
            continue;
        }
        const flow::LocalKind kind = graph.locals[local->index].kind;
        if (kind == flow::LocalKind::scrutinee || kind == flow::LocalKind::join) {
            return TestedArm{.subject = tested, .source = *local, .arm = test->on_match.index};
        }
    }
    return std::nullopt;
}

// The values that the block initializes the local with.
[[nodiscard]] inline std::vector<nex::analysis::flow::TempId>
initializers_of(const nex::analysis::flow::Block& block, nex::analysis::flow::LocalId local) {
    std::vector<nex::analysis::flow::TempId> values;
    for (const nex::analysis::flow::Instruction& instruction : block.instructions) {
        const auto* init = std::get_if<nex::analysis::flow::Init>(&instruction.data);
        if (init != nullptr && init->local == local && init->value) {
            values.push_back(*init->value);
        }
    }
    return values;
}

// The temporary whose scope the instruction begins or ends.
[[nodiscard]] inline std::optional<nex::analysis::flow::TempId>
scoped_temp(const nex::analysis::flow::Instruction& instruction) {
    namespace flow = nex::analysis::flow;
    std::optional<flow::Item> item;
    if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
        item = begin->item;
    } else if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
        item = end->item;
    }
    const auto* temp = item ? std::get_if<flow::TempId>(&*item) : nullptr;
    return temp != nullptr ? std::optional{*temp} : std::nullopt;
}

// Where an Unpack takes the place of an Init.
struct UnpackSite {
    std::size_t at{};
    nex::Span span;
};

// Takes the initialization of a local with one of the temporaries out of the block, and makes each
// of them a constant that nothing reads.
inline void forget(nex::analysis::flow::Block& block,
                   const std::vector<nex::analysis::flow::TempId>& gone, UnpackSite& site) {
    namespace flow = nex::analysis::flow;
    const auto is_gone = [&gone](const std::optional<flow::TempId>& temp) {
        return temp && std::ranges::contains(gone, *temp);
    };
    std::vector<flow::Instruction> kept;
    for (flow::Instruction& instruction : block.instructions) {
        const auto* init = std::get_if<flow::Init>(&instruction.data);
        if (init != nullptr && is_gone(init->value)) {
            site = {.at = kept.size(), .span = instruction.span};
            continue;
        }
        if (is_gone(scoped_temp(instruction))) {
            continue;
        }
        std::optional<flow::TempId> made;
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            made = read->result;
        } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            made = call->result;
        }
        if (made && is_gone(made)) {
            instruction.data = flow::Const{.result = *made, .value = false};
        }
        kept.push_back(std::move(instruction));
    }
    block.instructions = std::move(kept);
}

// A test writes an Unpack of its own shape (ADR 0056) into a lowered graph, in place of any that
// the arm of the first case test of a scrutinee or a join has. Payload n of the case goes to the
// local named names[n], and is cleaned where that is "". With no names, the whole value is cleaned.
// Each named local is declared in the arm by a `let` of one read or call of no argument, which
// gives way to a constant that nothing reads; the Unpack stands where its Init was, or else where
// the arm starts.
[[nodiscard]] inline nex::analysis::flow::Graph
with_unpack(nex::analysis::flow::Graph graph, const std::vector<std::string_view>& names,
            nex::analysis::TypeTable& types) {
    namespace flow = nex::analysis::flow;
    const std::optional<TestedArm> tested = first_tested_arm(graph);
    if (!tested) {
        ADD_FAILURE() << "no test of a scrutinee";
        return graph;
    }
    flow::Block& arm = graph.blocks[tested->arm];
    // The one that the lowering wrote for the arm gives way to this one.
    std::erase_if(arm.instructions, [&tested](const flow::Instruction& instruction) {
        const auto* lowered = std::get_if<flow::Unpack>(&instruction.data);
        return lowered != nullptr && lowered->source == tested->source;
    });
    flow::Unpack unpack{};
    unpack.source = tested->source;
    std::vector<flow::TempId> gone;
    for (std::uint32_t position = 0; position < names.size(); ++position) {
        flow::Unpacked part{.path = {{.kind = flow::ProjectionKind::payload,
                                      .symbol = tested->subject.symbol,
                                      .name = tested->subject.name,
                                      .position = position}}};
        if (!names[position].empty()) {
            const auto local = std::ranges::find(graph.locals, names[position], &flow::Local::name);
            const flow::LocalId id{.index =
                                       static_cast<std::uint32_t>(local - graph.locals.begin())};
            part.binding = id;
            gone.append_range(initializers_of(arm, id));
        }
        unpack.parts.push_back(std::move(part));
    }
    if (names.empty()) {
        unpack.parts.push_back({.path = {}});
    }
    const nex::analysis::TypeRef boolean = types.of(nex::analysis::TypeKind::boolean);
    for (const flow::TempId temp : gone) {
        graph.temps[temp.index].type = boolean;
        graph.temps[temp.index].owned = false;
    }
    UnpackSite site{.at = 0, .span = arm.span};
    for (flow::Block& block : graph.blocks) {
        forget(block, gone, site);
    }
    arm.instructions.insert(arm.instructions.begin() + static_cast<std::ptrdiff_t>(site.at),
                            {.data = std::move(unpack), .span = site.span});
    return graph;
}

// The same graph, which must still verify.
[[nodiscard]] inline nex::analysis::flow::Graph
unpacked(Lowered& lowered, std::string_view name, const std::vector<std::string_view>& names) {
    const nex::analysis::flow::Graph* from = graph_of(lowered, name);
    if (from == nullptr) {
        return {};
    }
    nex::analysis::flow::Graph graph = with_unpack(*from, names, lowered.typed.analysis.types);
    for (const nex::analysis::flow::Problem& problem : nex::analysis::flow::verify(
             graph, lowered.typed.analysis.types, nex::analysis::flow::VerifyMode::resolved)) {
        ADD_FAILURE() << problem.message << "\n"
                      << text_of(lowered, graph, {.spans = false, .work = false});
    }
    return graph;
}

// The loans that the named locals are initialized with.
[[nodiscard]] inline std::vector<nex::analysis::flow::TempId>
loans_of(const nex::analysis::flow::Graph& graph,
         const std::vector<nex::analysis::flow::LocalId>& named) {
    std::vector<nex::analysis::flow::TempId> loans;
    for (const nex::analysis::flow::Block& block : graph.blocks) {
        for (const nex::analysis::flow::LocalId local : named) {
            loans.append_range(initializers_of(block, local));
        }
    }
    return loans;
}

// Makes each of the loans, and those that they are borrowed of, one to edit.
inline void lend_to_edit(nex::analysis::flow::Graph& graph,
                         std::vector<nex::analysis::flow::TempId> loans) {
    namespace flow = nex::analysis::flow;
    std::vector<flow::TempId> matched;
    // Each loan is made after the one that it is borrowed of.
    for (flow::Block& block : graph.blocks | std::views::reverse) {
        for (flow::Instruction& instruction : block.instructions | std::views::reverse) {
            auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read == nullptr || !std::ranges::contains(loans, read->result)) {
                continue;
            }
            read->access = flow::Access::borrow_edit;
            read->matched = std::ranges::contains(matched, read->result);
            const auto* root = std::get_if<flow::TempId>(&read->place.root);
            if (root == nullptr || graph.temps[root->index].kind != flow::TempKind::loan) {
                continue;
            }
            loans.push_back(*root);
            if (read->pattern) {
                matched.push_back(*root);
            }
        }
    }
}

// The graph of that name, each of whose named pattern bindings is lent. With mode read it is as it
// was lowered. With mode edit they are lent to edit, as is what the pattern is tested on: what the
// `match edit` in the place of that `match` lowers to (ADR 0056, row 24), as
// OwnershipLoans.AMatchEditLowersToBindingsThatAreLentToEdit shows. So a program that is a list of
// cases for both modes is written once. The names are of one local each. It must still verify.
[[nodiscard]] inline nex::analysis::flow::Graph lent(const Lowered& lowered, std::string_view name,
                                                     const std::vector<std::string_view>& bindings,
                                                     nex::AccessMode mode) {
    namespace flow = nex::analysis::flow;
    const flow::Graph* from = graph_of(lowered, name);
    if (from == nullptr) {
        return {};
    }
    flow::Graph graph = *from;
    std::vector<flow::LocalId> named;
    for (const std::string_view binding : bindings) {
        const auto local = std::ranges::find(graph.locals, binding, &flow::Local::name);
        if (local == graph.locals.end() || local->kind != flow::LocalKind::lent) {
            ADD_FAILURE() << "no lent binding " << binding;
            return graph;
        }
        local->mode = mode;
        named.push_back({.index = static_cast<std::uint32_t>(local - graph.locals.begin())});
    }
    if (mode == nex::AccessMode::read) {
        return graph;
    }
    const std::vector<flow::TempId> loans = loans_of(graph, named);
    expect_same(loans.size(), bindings.size());
    lend_to_edit(graph, loans);
    for (const flow::Problem& problem :
         flow::verify(graph, lowered.typed.analysis.types, flow::VerifyMode::resolved)) {
        ADD_FAILURE() << problem.message << "\n"
                      << text_of(lowered, graph, {.spans = false, .work = false});
    }
    return graph;
}

// The lines of each block of a printed graph, the terminator last, by the block's label.
[[nodiscard]] inline std::map<std::string, std::vector<std::string>, std::less<>>
block_lines(std::string_view text) {
    std::map<std::string, std::vector<std::string>, std::less<>> blocks;
    std::vector<std::string>* block = nullptr;
    for (const auto part : std::views::split(text, '\n')) {
        const std::string_view line{part};
        if (line.starts_with("  ")) {
            if (block != nullptr) {
                block->emplace_back(line.substr(2));
            }
        } else if (const std::size_t colon = line.find(':'); colon != std::string_view::npos) {
            block = &blocks[std::string{line.substr(0, colon)}];
        }
    }
    return blocks;
}

// What an instruction, printed as line, adds to a trace.
[[nodiscard]] inline std::vector<std::string>
events_of(const nex::analysis::flow::Instruction& instruction, std::string_view line) {
    namespace flow = nex::analysis::flow;
    std::vector<std::string> events;
    // The place that init and store write, between the word and " = ".
    const auto written = [line] {
        const std::size_t from = line.find(' ') + 1;
        return line.substr(from, line.find(" = ") - from);
    };
    if (std::holds_alternative<flow::Init>(instruction.data) ||
        std::holds_alternative<flow::Store>(instruction.data)) {
        events.push_back(std::format("write {}", written()));
    } else if (std::holds_alternative<flow::CallInstr>(instruction.data)) {
        const std::size_t result = line.find(" = call");
        const std::string_view call =
            result == std::string_view::npos ? line : line.substr(result + 3);
        events.emplace_back(call.substr(0, call.find('(')));
    } else if (std::holds_alternative<flow::EndScope>(instruction.data)) {
        events.push_back(std::format("end {}", line.substr(line.find(' ') + 1)));
    } else if (std::holds_alternative<flow::FailTest>(instruction.data)) {
        events.emplace_back("fail-test");
    }
    for (const flow::TempId temp : flow::consumed(instruction)) {
        events.push_back(std::format("consume %{}", temp.index + 1));
    }
    return events;
}

// The events of the path that the outcomes choose: true takes on_true or on_match. One string per
// event: "call main.f", "write x" (init or store, the place as printed), "consume %4" (each
// consumed temporary, after the event of its instruction), "end x", "fail-test". It stops at
// return or unreachable and fails the test when it runs out of outcomes at a branch, or has
// outcomes left where it stops.
[[nodiscard]] inline std::vector<std::string> trace(const Lowered& lowered, std::string_view name,
                                                    std::vector<bool> outcomes) {
    namespace flow = nex::analysis::flow;
    std::vector<std::string> events;
    const flow::Graph* graph = graph_of(lowered, name);
    if (graph == nullptr) {
        return events;
    }
    // The labels of the printer: body blocks count from 0 and chain blocks from 1.
    std::vector<std::string> labels;
    labels.reserve(graph->blocks.size());
    std::uint32_t body = 0;
    std::uint32_t chain = 0;
    for (const flow::Block& block : graph->blocks) {
        labels.push_back(block.chain ? std::format("c{}", ++chain) : std::format("b{}", body++));
    }
    const auto lines = block_lines(text_of(lowered, *graph, {.spans = false, .work = false}));
    std::size_t taken = 0;
    std::uint32_t at = 0;
    for (;;) {
        const flow::Block& block = graph->blocks[at];
        const std::vector<std::string>& text = lines.find(labels[at])->second;
        for (std::size_t index = 0; index < block.instructions.size(); ++index) {
            std::ranges::move(events_of(block.instructions[index], text[index]),
                              std::back_inserter(events));
        }
        const auto* jump = std::get_if<flow::Jump>(&block.terminator);
        const auto* branch = std::get_if<flow::Branch>(&block.terminator);
        const auto* test = std::get_if<flow::CaseTest>(&block.terminator);
        if (jump != nullptr) {
            at = jump->target.index;
        } else if (branch == nullptr && test == nullptr) {
            if (taken != outcomes.size()) {
                ADD_FAILURE() << outcomes.size() - taken << " outcomes left over at " << labels[at];
            }
            return events;
        } else if (taken == outcomes.size()) {
            ADD_FAILURE() << "no outcome for the branch of " << labels[at];
            return events;
        } else if (outcomes[taken++]) {
            at = branch != nullptr ? branch->on_true.index : test->on_match.index;
        } else {
            at = branch != nullptr ? branch->on_false.index : test->on_other.index;
        }
    }
}

}  // namespace flow_fixture
