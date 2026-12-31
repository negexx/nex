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

// Each take_in adds what its kind consumes. Every kind has one, so that a new kind does not compile
// until it is answered for.
void take_in(const Read& read, std::vector<TempId>& temps) {
    const bool leaves = read.access == Access::move || read.access == Access::transfer_open;
    const auto* temp = std::get_if<TempId>(&read.place.root);
    if (leaves && temp != nullptr && read.place.projections.empty()) {
        temps.push_back(*temp);
    }
}

void take_in(const Const& /*made*/, std::vector<TempId>& /*temps*/) {}

void take_in(const Static& /*made*/, std::vector<TempId>& /*temps*/) {}

void take_in(const UnaryInstr& /*unary*/, std::vector<TempId>& /*temps*/) {}

void take_in(const BinaryInstr& /*binary*/, std::vector<TempId>& /*temps*/) {}

void take_in(const Convert& /*convert*/, std::vector<TempId>& /*temps*/) {}

void take_in(const Len& /*len*/, std::vector<TempId>& /*temps*/) {}

void take_in(const CheckIndex& /*check*/, std::vector<TempId>& /*temps*/) {}

void take_in(const CheckRange& /*check*/, std::vector<TempId>& /*temps*/) {}

void take_in(const Subview& /*view*/, std::vector<TempId>& /*temps*/) {}

void take_in(const CallInstr& call, std::vector<TempId>& temps) {
    temps.append_range(call.arguments | std::views::filter([](const Argument& argument) {
                           return argument.mode == ArgumentMode::take;
                       }) |
                       std::views::transform(&Argument::value));
}

void take_in(const Aggregate& made, std::vector<TempId>& temps) {
    temps.append_range(made.parts |
                       std::views::filter([](const Part& part) { return !part.spread; }) |
                       std::views::transform(&Part::value));
}

void take_in(const DefaultValue& /*made*/, std::vector<TempId>& /*temps*/) {}

void take_in(const OpenValue& /*made*/, std::vector<TempId>& /*temps*/) {}

void take_in(const Init& init, std::vector<TempId>& temps) {
    if (init.value) {
        temps.push_back(*init.value);
    }
}

void take_in(const Store& store, std::vector<TempId>& temps) { temps.push_back(store.value); }

// It consumes a local, and no temporary.
void take_in(const Unpack& /*unpack*/, std::vector<TempId>& /*temps*/) {}

void take_in(const FailTest& test, std::vector<TempId>& temps) { temps.push_back(test.error); }

void take_in(const Begin& /*begin*/, std::vector<TempId>& /*temps*/) {}

void take_in(const EndScope& /*end*/, std::vector<TempId>& /*temps*/) {}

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
    std::visit([&temps](const auto& data) { take_in(data, temps); }, instruction.data);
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
