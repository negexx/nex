#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/literals.hpp"
#include "frontend/syntax.hpp"

#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace {

// The relation of a comparison operator, none for another operator.
constexpr std::optional<Relation> relation_of(BinaryOp op) noexcept {
    using enum BinaryOp;
    switch (op) {
        case equal:
            return Relation::equal;
        case not_equal:
            return Relation::not_equal;
        case less:
            return Relation::less;
        case less_equal:
            return Relation::less_equal;
        case greater:
            return Relation::greater;
        case greater_equal:
            return Relation::greater_equal;
        default:
            return std::nullopt;
    }
}

// What holds where the relation does not. So of integers only: a NaN is in neither.
constexpr Relation negated(Relation relation) noexcept {
    using enum Relation;
    switch (relation) {
        case equal:
            return not_equal;
        case not_equal:
            return equal;
        case less:
            return greater_equal;
        case less_equal:
            return greater;
        case greater:
            return less_equal;
        case greater_equal:
            return less;
    }
    std::unreachable();
}

}  // namespace

std::optional<Fact> fact_of(const Graph& graph, const TypeTable& types, BlockId block, Edge edge) {
    const Block& from = graph.blocks[block.index];
    const auto* branch = std::get_if<Branch>(&from.terminator);
    if (branch == nullptr) {
        return std::nullopt;
    }
    for (const Instruction& instruction : from.instructions) {
        const auto* binary = std::get_if<BinaryInstr>(&instruction.data);
        if (binary == nullptr || binary->result != branch->condition) {
            continue;
        }
        const std::optional<Relation> relation = relation_of(binary->op);
        const TypeKind kind = types.get(graph.temps[binary->lhs.index].type).kind;
        if (!relation || (!detail::is_integer(kind) && kind != TypeKind::untyped_integer)) {
            return std::nullopt;
        }
        return Fact{.left = binary->lhs,
                    .relation = edge == Edge::on_true ? *relation : negated(*relation),
                    .right = binary->rhs};
    }
    return std::nullopt;
}

std::vector<TempId> consumed(const Instruction& instruction) {
    const InstructionData& data = instruction.data;
    if (const auto* init = std::get_if<Init>(&data)) {
        return init->value ? std::vector{*init->value} : std::vector<TempId>{};
    }
    if (const auto* store = std::get_if<Store>(&data)) {
        return {store->value};
    }
    if (const auto* test = std::get_if<FailTest>(&data)) {
        return {test->error};
    }
    if (const auto* made = std::get_if<Aggregate>(&data)) {
        return made->parts | std::views::filter([](const Part& part) { return !part.spread; }) |
               std::views::transform(&Part::value) | std::ranges::to<std::vector>();
    }
    if (const auto* call = std::get_if<CallInstr>(&data)) {
        return call->arguments | std::views::filter([](const Argument& argument) {
                   return argument.mode == ArgumentMode::take;
               }) |
               std::views::transform(&Argument::value) | std::ranges::to<std::vector>();
    }
    if (const auto* read = std::get_if<Read>(&data)) {
        const bool leaves = read->access == Access::move || read->access == Access::transfer_open;
        const auto* temp = std::get_if<TempId>(&read->place.root);
        if (leaves && temp != nullptr && read->place.projections.empty()) {
            return {*temp};
        }
    }
    return {};
}

std::vector<bool> reachable(const Graph& graph) {
    std::vector<bool> reached(graph.blocks.size());
    std::vector<BlockId> waiting;
    const auto reach = [&reached, &waiting](BlockId block) {
        if (!reached[block.index]) {
            reached[block.index] = true;
            waiting.push_back(block);
        }
    };
    if (!graph.blocks.empty()) {
        reach(BlockId{.index = 0});
    }
    while (!waiting.empty()) {
        const Terminator& end = graph.blocks[waiting.back().index].terminator;
        waiting.pop_back();
        if (const auto* jump = std::get_if<Jump>(&end)) {
            reach(jump->target);
        } else if (const auto* branch = std::get_if<Branch>(&end)) {
            reach(branch->on_true);
            reach(branch->on_false);
        } else if (const auto* test = std::get_if<CaseTest>(&end)) {
            reach(test->on_match);
            reach(test->on_other);
        }
    }
    return reached;
}

}  // namespace nex::analysis::flow
