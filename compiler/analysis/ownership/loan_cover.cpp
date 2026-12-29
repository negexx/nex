#include "analysis/ownership/loan_cover.hpp"

#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/loan_scan.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

namespace {

using flow::Graph;
using flow::Instruction;
using flow::TempId;

}  // namespace

void Cover::run(std::span<const Loan> batch) {
    for (std::size_t at = 0; at < batch.size(); ++at) {
        state_of(batch[at].from.block).starts |= bit_of(at);
        state_of(batch[at].to.block).ends |= bit_of(at);
    }
    for (std::size_t at = 0; at < batch.size(); ++at) {
        if (batch[at].from.block != batch[at].to.block) {
            spread(batch[at].to.block, bit_of(at));
        }
    }
    // The last blocks first, so that a block waits for what is after it and is mostly visited
    // once.
    while (!waiting_.empty()) {
        const std::uint32_t block = edges_.get().blocks[waiting_.top()].index;
        waiting_.pop();
        spread(block, std::exchange(blocks_[block].fresh, 0));
    }

    const std::vector<RootId> lent = lend(batch);
    for (const std::uint32_t block : touched_) {
        match(block, batch);
        blocks_[block] = {};
    }
    touched_.clear();
    for (const RootId root : lent) {
        lent_[root.index] = 0;
    }
}

Cover::State& Cover::state_of(std::uint32_t block) {
    State& state = blocks_[block];
    if ((state.starts | state.ends | state.passed) == 0) {
        touched_.push_back(block);
    }
    return state;
}

void Cover::spread(std::uint32_t to, std::uint64_t loans) {
    for (const flow::BlockId from : edges_.get().predecessors[to]) {
        State& state = state_of(from.index);
        const std::uint64_t added = loans & ~state.passed;
        state.passed |= added;
        const std::uint64_t onward = added & ~state.starts;
        if (onward != 0 && state.fresh == 0) {
            waiting_.push(edges_.get().order[from.index]);
        }
        state.fresh |= onward;
    }
}

std::vector<RootId> Cover::lend(std::span<const Loan> batch) {
    std::map<HoldSet, std::uint64_t> sets;
    for (std::size_t at = 0; at < batch.size(); ++at) {
        const Held held = roots_.get().held(batch[at].value);
        sets[held.views] |= bit_of(at);
        sets[held.lends] |= bit_of(at);
    }
    std::vector<RootId> lent;
    for (const auto& [set, loans] : sets) {
        for (const Hold& hold : roots_.get().holds(set)) {
            if (!hold.named) {
                lent_[hold.root.index] |= loans;
                lent.push_back(hold.root);
            }
        }
    }
    return lent;
}

std::pair<std::uint32_t, std::uint32_t> Cover::range_of(const State& state,
                                                        std::span<const Loan> batch) {
    std::uint32_t from = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t to = 0;
    if (((state.passed | state.ends) & ~state.starts) != 0) {
        from = 0;
    }
    if (state.passed != 0) {
        to = std::numeric_limits<std::uint32_t>::max();
    }
    for (std::size_t at = 0; at < batch.size(); ++at) {
        if ((state.starts & bit_of(at)) != 0) {
            from = std::min(from, batch[at].from.at + 1);
        }
        if ((state.ends & bit_of(at)) != 0) {
            to = std::max(to, batch[at].to.at);
        }
    }
    return {from, to};
}

void Cover::match(std::uint32_t block, std::span<const Loan> batch) {
    const std::size_t first = scan_.get().first_of(block);
    const std::size_t count = scan_.get().first_of(block + 1) - first;
    if (count == 0) {
        return;
    }
    const State& state = blocks_[block];
    const auto [from, to] = range_of(state, batch);
    const std::span<const Access> accesses = scan_.get().accesses().subspan(first, count);
    const auto in_block = [](const Access& access) { return access.point.at; };
    const auto start = std::ranges::lower_bound(accesses, from, {}, in_block);
    for (auto access = start; access != accesses.end() && access->point.at < to; ++access) {
        const std::uint64_t loans = lent_[access->root.index] & (state.passed | state.ends);
        if (const auto loan = innermost(loans, state, access->point.at, batch)) {
            const std::size_t place = first + static_cast<std::size_t>(access - accesses.begin());
            under_[place] = batch[*loan];
            if (access->path != PathId{} && !overlapped_[place]) {
                overlapped_[place] = overlaps_any(loans, state, *access, batch);
            }
        }
    }
}

bool Cover::overlaps_any(std::uint64_t loans, const State& state, const Access& access,
                         std::span<const Loan> batch) const {
    while (const auto loan = innermost(loans, state, access.point.at, batch)) {
        const Held held = roots_.get().held(batch[*loan].value);
        for (const HoldSet set : {held.views, held.lends}) {
            const std::span<const Hold> holds = roots_.get().holds(set);
            const auto hold = std::ranges::lower_bound(holds, access.root, {}, &Hold::root);
            if (hold != holds.end() && hold->root == access.root && !hold->named &&
                !roots_.get().paths().disjoint(hold->path, access.path)) {
                return true;
            }
        }
        loans &= bit_of(*loan) - 1;
    }
    return false;
}

std::optional<std::size_t> Cover::innermost(std::uint64_t loans, const State& state,
                                            std::uint32_t at, std::span<const Loan> batch) {
    while (loans != 0) {
        const auto last = static_cast<std::size_t>(std::bit_width(loans)) - 1;
        const bool made = (state.starts & bit_of(last)) == 0 || batch[last].from.at < at;
        const bool lasts = (state.passed & bit_of(last)) != 0 || at < batch[last].to.at;
        if (made && lasts) {
            return last;
        }
        loans &= ~bit_of(last);
    }
    return std::nullopt;
}

namespace {

// The operands of an instruction by their places in the source, less the temporary that is lent and
// what the instruction itself makes of its operands.
[[nodiscard]] std::vector<Span> operands_of(const Graph& graph, const Scan& scan,
                                            const Loan& loan) {
    const Span lent = graph.temps[loan.value.index].span;
    std::vector<Span> operands;
    for (const TempId operand : flow::detail::mentions_of(instruction_at(graph, loan.to)).read) {
        Span at = graph.temps[operand.index].span;
        // A bound that counts from the end is taken from the length, at the place of the index.
        const Instruction& made = instruction_at(graph, scan.made_at(operand));
        const auto* from_end = std::get_if<flow::BinaryInstr>(&made.data);
        if (from_end != nullptr && contains(at, lent)) {
            at = graph.temps[from_end->rhs.index].span;
        }
        if (!contains(at, lent)) {
            operands.push_back(at);
        }
    }
    std::ranges::sort(operands, {}, span_key);
    return operands;
}

// The operand that contains the access.
[[nodiscard]] Span operand_around(std::span<const Span> operands, Span access) {
    const auto after = std::ranges::upper_bound(operands, access.begin, {}, &Span::begin);
    if (after == operands.begin() || !contains(*std::prev(after), access)) {
        return access;
    }
    return *std::prev(after);
}

}  // namespace

[[nodiscard]] std::vector<Nested> nested_in(const Graph& graph, const Scan& scan,
                                            const Cover& cover) {
    std::vector<Nested> nested;
    for (std::size_t at = 0; at < cover.found().size(); ++at) {
        if (const std::optional<Loan>& loan = cover.found()[at]) {
            const Access& access = scan.accesses()[at];
            nested.push_back({.access = access,
                              .loan = *loan,
                              .conservative = access.path != PathId{} && !cover.overlapped(at)});
        }
    }
    std::ranges::stable_sort(nested, {}, [](const Nested& conflict) { return conflict.loan.to; });
    for (const auto group : nested | std::views::chunk_by([](const Nested& a, const Nested& b) {
                                return a.loan.to == b.loan.to;
                            })) {
        const std::vector<Span> operands = operands_of(graph, scan, group.front().loan);
        for (Nested& conflict : group) {
            conflict.operand = operand_around(operands, conflict.access.span);
        }
    }
    return nested;
}

}  // namespace nex::analysis::ownership::detail
