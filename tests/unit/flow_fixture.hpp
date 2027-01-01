// Shared by the control-flow graph tests: a graph written by hand, one thing at a time, and the
// graphs that are lowered from the texts of a package.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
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
    flow::Unpack unpack{};
    std::size_t arm = 0;
    const flow::CaseSubject* subject = nullptr;
    for (const flow::Block& block : graph.blocks) {
        const auto* test = std::get_if<flow::CaseTest>(&block.terminator);
        if (test == nullptr || subject != nullptr) {
            continue;
        }
        const flow::CaseSubject& tested = graph.case_subjects[test->subject];
        const auto* local = std::get_if<flow::LocalId>(&tested.place.root);
        if (local != nullptr && tested.place.projections.empty() &&
            (graph.locals[local->index].kind == flow::LocalKind::scrutinee ||
             graph.locals[local->index].kind == flow::LocalKind::join)) {
            unpack.source = *local;
            subject = &tested;
            arm = test->on_match.index;
        }
    }
    if (subject == nullptr) {
        ADD_FAILURE() << "no test of a scrutinee";
        return graph;
    }
    std::vector<flow::TempId> gone;
    for (std::uint32_t position = 0; position < names.size(); ++position) {
        flow::Unpacked part{.path = {{.kind = flow::ProjectionKind::payload,
                                      .symbol = subject->symbol,
                                      .name = subject->name,
                                      .position = position}}};
        if (!names[position].empty()) {
            const auto local = std::ranges::find(graph.locals, names[position], &flow::Local::name);
            const flow::LocalId id{.index =
                                       static_cast<std::uint32_t>(local - graph.locals.begin())};
            part.binding = id;
            for (const flow::Instruction& instruction : graph.blocks[arm].instructions) {
                const auto* init = std::get_if<flow::Init>(&instruction.data);
                if (init != nullptr && init->local == id && init->value) {
                    gone.push_back(*init->value);
                }
            }
        }
        unpack.parts.push_back(std::move(part));
    }
    if (names.empty()) {
        unpack.parts.push_back({.path = {}});
    }
    const auto is_gone = [&gone](flow::TempId temp) { return std::ranges::contains(gone, temp); };
    const nex::analysis::TypeRef boolean = types.of(nex::analysis::TypeKind::boolean);
    for (const flow::TempId temp : gone) {
        graph.temps[temp.index].type = boolean;
        graph.temps[temp.index].owned = false;
    }
    std::size_t at = 0;
    nex::Span span = graph.blocks[arm].span;
    for (flow::Block& block : graph.blocks) {
        std::vector<flow::Instruction> kept;
        for (flow::Instruction& instruction : block.instructions) {
            const auto* init = std::get_if<flow::Init>(&instruction.data);
            const auto* begin = std::get_if<flow::Begin>(&instruction.data);
            const auto* end = std::get_if<flow::EndScope>(&instruction.data);
            const flow::Item* item = begin != nullptr ? &begin->item
                                     : end != nullptr ? &end->item
                                                      : nullptr;
            const auto* marked = item != nullptr ? std::get_if<flow::TempId>(item) : nullptr;
            if (init != nullptr && init->value && is_gone(*init->value)) {
                at = kept.size();
                span = instruction.span;
                continue;
            }
            if (marked != nullptr && is_gone(*marked)) {
                continue;
            }
            // The one that the lowering wrote for the arm gives way to this one.
            const auto* lowered = std::get_if<flow::Unpack>(&instruction.data);
            if (lowered != nullptr && lowered->source == unpack.source &&
                &block == &graph.blocks[arm]) {
                continue;
            }
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            const auto* call = std::get_if<flow::CallInstr>(&instruction.data);
            if (read != nullptr && is_gone(read->result)) {
                instruction.data = flow::Const{.result = read->result, .value = false};
            } else if (call != nullptr && call->result && is_gone(*call->result)) {
                instruction.data = flow::Const{.result = *call->result, .value = false};
            }
            kept.push_back(std::move(instruction));
        }
        block.instructions = std::move(kept);
    }
    std::vector<flow::Instruction>& instructions = graph.blocks[arm].instructions;
    instructions.insert(instructions.begin() + static_cast<std::ptrdiff_t>(at),
                        {.data = std::move(unpack), .span = span});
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

// The graph of that name, with each of the named pattern bindings lent to read or to edit, and not
// given its payload: what a plain `match` and a `match edit` of a place are to lower to (ADR 0056,
// row 24). No source text lowers to one yet. The names are of one local each. It must still verify.
[[nodiscard]] inline nex::analysis::flow::Graph lent(const Lowered& lowered, std::string_view name,
                                                     const std::vector<std::string_view>& bindings,
                                                     nex::AccessMode mode) {
    namespace flow = nex::analysis::flow;
    const flow::Graph* from = graph_of(lowered, name);
    if (from == nullptr) {
        return {};
    }
    flow::Graph graph = *from;
    const flow::Access access =
        mode == nex::AccessMode::edit ? flow::Access::borrow_edit : flow::Access::borrow_read;
    for (const std::string_view binding : bindings) {
        const auto local = std::ranges::find(graph.locals, binding, &flow::Local::name);
        if (local == graph.locals.end()) {
            ADD_FAILURE() << "no local " << binding;
            return graph;
        }
        local->kind = flow::LocalKind::lent;
        local->mode = mode;
    }
    std::vector<flow::TempId> payloads;
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* init = std::get_if<flow::Init>(&instruction.data);
            if (init != nullptr && init->value &&
                graph.locals[init->local.index].kind == flow::LocalKind::lent) {
                payloads.push_back(*init->value);
                graph.temps[init->value->index].kind = flow::TempKind::loan;
                graph.temps[init->value->index].owned = false;
            }
        }
    }
    EXPECT_EQ(payloads.size(), bindings.size());
    // What the pattern is tested on is lent as the payload is. Each loan is made after the one that
    // it is borrowed of.
    std::vector<flow::TempId> loans = payloads;
    for (flow::Block& block : graph.blocks | std::views::reverse) {
        // A loan is no value, and has no scope of its own.
        std::erase_if(block.instructions, [&payloads](const flow::Instruction& instruction) {
            const auto* begin = std::get_if<flow::Begin>(&instruction.data);
            const auto* end = std::get_if<flow::EndScope>(&instruction.data);
            const flow::Item* item = begin != nullptr ? &begin->item
                                     : end != nullptr ? &end->item
                                                      : nullptr;
            const auto* temp = item != nullptr ? std::get_if<flow::TempId>(item) : nullptr;
            return temp != nullptr && std::ranges::contains(payloads, *temp);
        });
        for (flow::Instruction& instruction : block.instructions | std::views::reverse) {
            auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read == nullptr || !std::ranges::contains(loans, read->result)) {
                continue;
            }
            read->access = access;
            if (const auto* root = std::get_if<flow::TempId>(&read->place.root);
                root != nullptr && graph.temps[root->index].kind == flow::TempKind::loan) {
                loans.push_back(*root);
            }
        }
    }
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
