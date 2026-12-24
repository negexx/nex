#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/literals.hpp"
#include "frontend/syntax.hpp"

#include <algorithm>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace {

// The relation of a comparison operator, none for another operator.
[[nodiscard]] constexpr std::optional<Relation> relation_of(BinaryOp op) noexcept {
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
[[nodiscard]] constexpr Relation negated(Relation relation) noexcept {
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

// Whether the temporary is known to hold an integer. A type parameter or a type that is handed_off
// is not known to.
[[nodiscard]] bool is_integer_type(const Graph& graph, const TypeTable& types, TempId temp) {
    const TypeKind kind = types.get(graph.temps[temp.index].type).kind;
    return analysis::detail::is_integer(kind) || kind == TypeKind::untyped_integer;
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
        if (!relation || !is_integer_type(graph, types, binary->lhs) ||
            !is_integer_type(graph, types, binary->rhs)) {
            return std::nullopt;
        }
        return Fact{.left = binary->lhs,
                    .relation = edge == Edge::on_true ? *relation : negated(*relation),
                    .right = binary->rhs};
    }
    return std::nullopt;
}

void consumed_into(const Instruction& instruction, std::vector<TempId>& temps) {
    const InstructionData& data = instruction.data;
    if (const auto* init = std::get_if<Init>(&data)) {
        if (init->value) {
            temps.push_back(*init->value);
        }
    } else if (const auto* store = std::get_if<Store>(&data)) {
        temps.push_back(store->value);
    } else if (const auto* test = std::get_if<FailTest>(&data)) {
        temps.push_back(test->error);
    } else if (const auto* made = std::get_if<Aggregate>(&data)) {
        temps.append_range(made->parts |
                           std::views::filter([](const Part& part) { return !part.spread; }) |
                           std::views::transform(&Part::value));
    } else if (const auto* call = std::get_if<CallInstr>(&data)) {
        temps.append_range(call->arguments | std::views::filter([](const Argument& argument) {
                               return argument.mode == ArgumentMode::take;
                           }) |
                           std::views::transform(&Argument::value));
    } else if (const auto* read = std::get_if<Read>(&data)) {
        const bool leaves = read->access == Access::move || read->access == Access::transfer_open;
        const auto* temp = std::get_if<TempId>(&read->place.root);
        if (leaves && temp != nullptr && read->place.projections.empty()) {
            temps.push_back(*temp);
        }
    }
}

std::vector<TempId> consumed(const Instruction& instruction) {
    std::vector<TempId> temps;
    consumed_into(instruction, temps);
    return temps;
}

std::vector<bool> reachable(const Graph& graph) {
    std::vector<bool> reached(graph.blocks.size());
    std::vector<BlockId> waiting;
    waiting.reserve(graph.blocks.size());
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
        std::ranges::for_each(detail::targets(end), reach);
    }
    return reached;
}

bool is_open_type(const TypeTable& types, TypeRef type) noexcept {
    return types.has_handed_off(type) || types.has_open_length(type) ||
           types.get(type).kind == TypeKind::error;
}

}  // namespace nex::analysis::flow
