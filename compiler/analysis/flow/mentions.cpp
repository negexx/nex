// What each instruction and terminator mentions (see mentions.hpp).
#include "analysis/flow/mentions.hpp"

#include "analysis/flow/graph.hpp"

#include <optional>
#include <ranges>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

void add_place(Mentions& mentions, const Place& place) {
    if (const auto* temp = std::get_if<TempId>(&place.root)) {
        mentions.read.push_back(*temp);
    } else {
        mentions.locals.push_back(std::get<LocalId>(place.root));
    }
    for (const Projection& step : place.projections) {
        if (step.index) {
            mentions.read.push_back(*step.index);
        }
    }
}

[[nodiscard]] Mentions names_of(const Read& read) {
    Mentions mentions{.defined = read.result, .read = {}, .locals = {}};
    add_place(mentions, read.place);
    return mentions;
}

[[nodiscard]] Mentions names_of(const Const& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const Static& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const DefaultValue& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const OpenValue& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const UnaryInstr& unary) {
    return {.defined = unary.result, .read = {unary.operand}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const BinaryInstr& binary) {
    return {.defined = binary.result, .read = {binary.lhs, binary.rhs}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const Convert& convert) {
    return {.defined = convert.result, .read = {convert.operand}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const Len& len) {
    return {.defined = len.result, .read = {len.base}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const CheckIndex& check) {
    return {.read = {check.index, check.length}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const CheckRange& check) {
    return {.read = {check.lower, check.upper, check.length}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const Subview& view) {
    return {.defined = view.result, .read = {view.base, view.lower, view.upper}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const CallInstr& call) {
    return {.defined = call.result,
            .read = call.arguments | std::views::transform(&Argument::value) |
                    std::ranges::to<std::vector>(),
            .locals = {}};
}

[[nodiscard]] Mentions names_of(const Aggregate& made) {
    return {.defined = made.result,
            .read =
                made.parts | std::views::transform(&Part::value) | std::ranges::to<std::vector>(),
            .locals = {}};
}

[[nodiscard]] Mentions names_of(const Init& init) {
    Mentions mentions{.read = {}, .locals = {init.local}};
    if (init.value) {
        mentions.read.push_back(*init.value);
    }
    return mentions;
}

[[nodiscard]] Mentions names_of(const Store& store) {
    Mentions mentions{.read = {store.value}, .locals = {}};
    add_place(mentions, store.place);
    return mentions;
}

[[nodiscard]] Mentions names_of(const FailTest& fail) {
    return {.read = {fail.error}, .locals = {}};
}

[[nodiscard]] Mentions names_of(const Begin& /*begin*/) { return {}; }

[[nodiscard]] Mentions names_of(const EndScope& /*end*/) { return {}; }

[[nodiscard]] Mentions names_of(const Terminator& end) {
    Mentions mentions;
    if (const auto* branch = std::get_if<Branch>(&end)) {
        mentions.read.push_back(branch->condition);
    } else if (const auto* test = std::get_if<CaseTest>(&end)) {
        add_place(mentions, test->place);
    }
    return mentions;
}

}  // namespace

Mentions mentions_of(const Instruction& instruction) {
    return std::visit([](const auto& data) { return names_of(data); }, instruction.data);
}

Mentions mentions_of(const Terminator& terminator) { return names_of(terminator); }

std::vector<std::vector<Mentions>> mentions_in(const Graph& graph) {
    std::vector<std::vector<Mentions>> mentions;
    mentions.reserve(graph.blocks.size());
    for (const Block& block : graph.blocks) {
        std::vector<Mentions>& of_block = mentions.emplace_back();
        of_block.reserve(block.instructions.size() + 1);
        for (const Instruction& instruction : block.instructions) {
            of_block.push_back(mentions_of(instruction));
        }
        of_block.push_back(mentions_of(block.terminator));
    }
    return mentions;
}

}  // namespace nex::analysis::flow::detail
