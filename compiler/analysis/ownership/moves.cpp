// Three passes. A scan (events.hpp) lists what happens to each value, in block order. Then a
// forward analysis finds the uses that a move may reach, one bit for each value that is moved, 64
// values at a time and only over the blocks that a moved value reaches. Last, for a value with such
// a use, a walk back from each use finds the moves that reach it first.
#include "analysis/ownership/moves.hpp"

#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/events.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/rows.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <queue>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::BlockId;
using flow::Graph;
using flow::Instruction;
using flow::LocalKind;
using flow::TempId;

// ----- What happens to each value -----

// Whether the event leaves nothing of what the value was, so that no earlier move matters after it.
// The begin and the end of its storage do so as much as a whole write.
[[nodiscard]] constexpr bool writes(const ValueEvent& event) noexcept {
    return event.initialises || event.begins || event.ends;
}

// Whether the value is gone after the event.
[[nodiscard]] constexpr bool leaves_moved(const ValueEvent& event) noexcept {
    return event.moves && !writes(event);
}

// Whether the event changes whether the value is gone. A use alone does not.
[[nodiscard]] constexpr bool decides(const ValueEvent& event) noexcept {
    return event.moves || writes(event);
}

using Events = std::span<const ValueEvent>;  // of one value, in block order

// Whether a move of the value may reach a use of it. Most temporaries are made and consumed once in
// one block, and need no analysis.
[[nodiscard]] bool may_be_misused(Events events) {
    if (std::ranges::none_of(events, &ValueEvent::moves)) {
        return false;
    }
    if (std::ranges::count_if(events, &ValueEvent::uses) > 1) {
        return true;
    }
    const auto use = std::ranges::find_if(events, &ValueEvent::uses);
    return use == events.begin() || !writes(*std::prev(use)) ||
           std::prev(use)->point.block != use->point.block;
}

// ----- Which uses a move may reach -----

// A value with a use that a move may reach.
struct Misused {
    Events events;
    std::size_t item{};             // the place of the value in the log
    std::vector<std::size_t> uses;  // such uses, by their place in the events
};

// Which values may be moved where a block starts. The state is kept from batch to batch, and only
// what a batch wrote is cleared.
class MovedAnalysis {
public:
    explicit MovedAnalysis(const Edges& edges) : edges_{edges}, blocks_(edges.successors.size()) {}

    // At most kBatch values; the bad uses of each, none for most.
    [[nodiscard]] std::vector<std::vector<std::size_t>> run(std::span<const Events> batch) {
        std::vector<std::uint32_t> written;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const std::uint64_t bit = bit_of(at);
            for (const ValueEvent& event : batch[at]) {
                if (!decides(event)) {
                    continue;
                }
                // The last move or write of the block decides what leaves it.
                State& state = blocks_[event.point.block];
                state.decided |= bit;
                state.leaves = leaves_moved(event) ? state.leaves | bit : state.leaves & ~bit;
                written.push_back(event.point.block);
            }
        }
        for (const std::uint32_t block : written) {
            spread(block, blocks_[block].leaves);
        }
        // In order, so that a block waits for what is before it and is mostly visited once.
        while (!waiting_.empty()) {
            const std::uint32_t block = edges_.get().blocks[waiting_.top()].index;
            waiting_.pop();
            State& state = blocks_[block];
            spread(block, std::exchange(state.fresh, 0) & ~state.decided);
        }

        std::vector<std::vector<std::size_t>> found(batch.size());
        for (std::size_t at = 0; at < batch.size(); ++at) {
            found[at] = bad_uses(batch[at], bit_of(at));
        }
        for (const std::uint32_t block : written) {
            blocks_[block] = {};
        }
        for (const std::uint32_t block : entered_) {
            blocks_[block] = {};
        }
        entered_.clear();
        return found;
    }

private:
    // One bit for each value of the batch.
    struct State {
        std::uint64_t decided{};  // the block has an event of the value
        std::uint64_t leaves{};   // which leaves it moved
        std::uint64_t enters{};   // it may be moved where the block starts
        std::uint64_t fresh{};    // of those, the ones that are not spread yet
    };

    // Each value crosses each edge once.
    void spread(std::uint32_t from, std::uint64_t moved) {
        if (moved == 0) {
            return;
        }
        for (const BlockId next : edges_.get().successors[from]) {
            State& state = blocks_[next.index];
            const std::uint64_t added = moved & ~state.enters;
            if (added == 0) {
                continue;
            }
            if (state.enters == 0) {
                entered_.push_back(next.index);
            }
            if (state.fresh == 0) {
                waiting_.push(edges_.get().order[next.index]);
            }
            state.enters |= added;
            state.fresh |= added;
        }
    }

    [[nodiscard]] std::vector<std::size_t> bad_uses(Events events, std::uint64_t bit) const {
        std::vector<std::size_t> found;
        bool moved = false;
        for (std::size_t at = 0; at < events.size(); ++at) {
            const std::uint32_t block = events[at].point.block;
            if (at == 0 || events[at - 1].point.block != block) {
                moved = (blocks_[block].enters & bit) != 0;
            }
            if (events[at].uses && moved) {
                found.push_back(at);
            }
            if (decides(events[at])) {
                moved = leaves_moved(events[at]);
            }
        }
        return found;
    }

    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;           // by BlockId
    std::vector<std::uint32_t> entered_;  // the blocks where enters is not 0
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> waiting_;
};

// ----- Where each move is reported -----

// What the use at a place in the events is the first of, by the place of each move there. A walk
// back from each use, in source order, stops at the move or write before it on each path, passing
// the events that only use the value, and no block is passed twice: a move that an earlier walk
// found has its use already.
[[nodiscard]] std::vector<std::optional<std::size_t>>
first_uses(const Edges& edges, Events events, std::span<const std::size_t> uses) {
    // The last move or write of each block, and the one above each event in its block.
    std::vector<std::optional<std::size_t>> last(edges.successors.size());  // by BlockId
    std::vector<std::optional<std::size_t>> above(events.size());
    for (std::size_t at = 0; at < events.size(); ++at) {
        const std::uint32_t block = events[at].point.block;
        above[at] = last[block];
        if (decides(events[at])) {
            last[block] = at;
        }
    }
    std::vector<std::optional<std::size_t>> first(events.size());
    const auto meet = [&events, &first](std::size_t before, std::size_t use) {
        if (leaves_moved(events[before]) && !first[before]) {
            first[before] = use;
        }
    };
    std::vector<bool> passed(edges.successors.size());
    for (const std::size_t use : uses) {
        const std::uint32_t block = events[use].point.block;
        if (const std::optional<std::size_t> before = above[use]) {
            meet(*before, use);
            continue;
        }
        std::vector<std::uint32_t> starts{block};  // whose start the walk has reached
        while (!starts.empty()) {
            const std::uint32_t start = starts.back();
            starts.pop_back();
            for (const BlockId from : edges.predecessors[start]) {
                if (passed[from.index]) {
                    continue;
                }
                passed[from.index] = true;
                if (const std::optional<std::size_t> before = last[from.index]) {
                    meet(*before, use);
                } else {
                    starts.push_back(from.index);
                }
            }
        }
    }
    return first;
}

// Whether a use that a move reaches leads back to that move with no whole write between: the two
// are then on a cycle of blocks that do not write the value. Built once for a value, and so linear
// for all its uses together.
class WriteFreeCycles {
public:
    WriteFreeCycles(const Edges& edges, Events events) : cycle_(edges.successors.size()) {
        analysis::detail::Graph arcs(edges.successors.size());
        for (std::uint32_t block = 0; block < arcs.size(); ++block) {
            arcs[block] = edges.successors[block] | std::views::transform(&BlockId::index) |
                          std::ranges::to<std::vector>();
        }
        for (const ValueEvent& event : events) {
            if (writes(event)) {
                arcs[event.point.block].clear();
            }
        }
        const analysis::detail::Components components = analysis::detail::strongly_connected(arcs);
        for (std::size_t at = 0; at < components.size(); ++at) {
            if (analysis::detail::is_cycle(arcs, components[at])) {
                for (const std::uint32_t block : components[at]) {
                    cycle_[block] = at;
                }
            }
        }
    }

    [[nodiscard]] bool joins(Point a, Point b) const noexcept {
        return cycle_[a.block].has_value() && cycle_[a.block] == cycle_[b.block];
    }

private:
    std::vector<std::optional<std::size_t>> cycle_;  // by BlockId
};

// What the diagnostics say of a move, which needs what consumes each temporary: found once, and
// only for a graph with something to report.
class Reasons {
public:
    Reasons(const Graph& graph, const names::Resolution& resolution)
        : graph_{graph}, resolution_{resolution}, consumers_(graph.temps.size()) {
        // Of every block: a value may be moved where its consumer is not reached.
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            Point point{.block = block, .at = 0};
            for (const Instruction& instruction : graph.blocks[block].instructions) {
                for (const TempId temp : flow::consumed(instruction)) {
                    consume(temp, point);
                }
                ++point.at;
            }
            if (const auto* test = std::get_if<flow::CaseTest>(&graph.blocks[block].terminator)) {
                if (const auto* temp =
                        std::get_if<TempId>(&graph.case_subjects[test->subject].place.root)) {
                    consume(*temp, point);
                }
            }
        }
    }

    // The move at that point of the value: a local or an owned temporary, by its place in the log.
    [[nodiscard]] RelatedLocation of(Point move, std::size_t item) const {
        const Graph& graph = graph_.get();
        const Instruction& instruction = graph.blocks[move.block].instructions[move.at];
        // The only value that an Unpack moves is its source, a local.
        if (std::holds_alternative<flow::Unpack>(instruction.data)) {
            return {.span = instruction.span, .message = "moved here, by this pattern"};
        }
        const auto* read = std::get_if<flow::Read>(&instruction.data);
        if (read == nullptr) {
            const TempId temp{.index = static_cast<std::uint32_t>(item - graph.locals.size())};
            return taken_by(instruction, temp, instruction.span);
        }
        const std::optional<Point> consumer = consumers_[read->result.index];
        if (is_payload_move(*read) || (consumer && is_terminator(*consumer))) {
            return {.span = instruction.span, .message = "moved here, by `?` or `catch`"};
        }
        if (!consumer) {
            return {.span = instruction.span, .message = "moved here, by `_ =`"};
        }
        return taken_by(graph.blocks[consumer->block].instructions[consumer->at], read->result,
                        instruction.span);
    }

private:
    void consume(TempId temp, Point point) {
        if (!consumers_[temp.index]) {
            consumers_[temp.index] = point;
        }
    }

    [[nodiscard]] bool is_terminator(Point point) const noexcept {
        return point.at == graph_.get().blocks[point.block].instructions.size();
    }

    [[nodiscard]] RelatedLocation taken_by(const Instruction& instruction, TempId temp,
                                           Span move) const {
        if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            const std::string_view name =
                callee_name(graph_.get().callees[call->callee.index], resolution_);
            const bool receiver = call->receiver && call->arguments.front().value == temp;
            return {.span = instruction.span,
                    .message = receiver ? std::format("moved here: `{}` takes its receiver", name)
                                        : std::format("moved here: the parameter of `{}` is `take`",
                                                      name)};
        }
        if (const auto* init = std::get_if<flow::Init>(&instruction.data)) {
            return given_to(*init, instruction.span, move);
        }
        if (std::holds_alternative<flow::Store>(instruction.data)) {
            return {.span = instruction.span, .message = "moved here, by this assignment"};
        }
        if (std::holds_alternative<flow::Aggregate>(instruction.data)) {
            return {.span = instruction.span, .message = "moved here, into a new value"};
        }
        return {.span = move, .message = "moved here"};
    }

    [[nodiscard]] RelatedLocation given_to(const flow::Init& init, Span span, Span move) const {
        const flow::Local& local = graph_.get().locals[init.local.index];
        switch (local.kind) {
            case LocalKind::binding:
                return {.span = span, .message = std::format("moved here, into `{}`", local.name)};
            case LocalKind::result:
                return {.span = span,
                        .message = std::format("moved here, by `{}`",
                                               init.wrap == flow::Wrap::err ? "throw" : "return")};
            case LocalKind::join:
                return {.span = span, .message = "moved here, as the value of this branch"};
            case LocalKind::scrutinee:
                // Only `match take` moves a named value into one.
                return {.span = move, .message = "moved here, by `match take`"};
            case LocalKind::parameter:
            case LocalKind::self:
            case LocalKind::lent:  // it is given a loan, which is no move
            case LocalKind::counter:
                break;
        }
        return {.span = move, .message = "moved here"};
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::vector<std::optional<Point>> consumers_;  // by TempId: the first, a case test included
};

// The fields are those of the events, whose slots come after the temporaries.
[[nodiscard]] std::string value_name(const Graph& graph, std::span<const MovedField> fields,
                                     std::size_t item) {
    const std::size_t first_field = graph.locals.size() + graph.temps.size();
    if (item >= first_field) {
        const MovedField& moved = fields[item - first_field];
        return std::format("`{}.{}`", graph.locals[moved.local.index].name, moved.field);
    }
    if (item < graph.locals.size() && !graph.locals[item].name.empty()) {
        return std::format("`{}`", graph.locals[item].name);
    }
    return "this value";
}

// One violation for each move that reaches a use, in the source order of the moves, less those that
// repeat the place of an earlier one.
[[nodiscard]] std::vector<Violation> violations_of(const Graph& graph, const Edges& edges,
                                                   const Reasons& reasons,
                                                   std::span<const MovedField> fields,
                                                   const Misused& value) {
    const Events events = value.events;
    const auto in_source = [&graph, &events](std::size_t at) {
        return source_order(graph, events[at].point);
    };
    const std::vector<std::optional<std::size_t>> first = first_uses(edges, events, value.uses);
    std::vector<std::size_t> moves;
    for (std::size_t at = 0; at < first.size(); ++at) {
        if (first[at]) {
            moves.push_back(at);
        }
    }
    std::ranges::sort(moves, {}, in_source);

    std::optional<WriteFreeCycles> cycles;
    const auto is_repeated = [&](std::size_t move, std::size_t use) {
        if (use == move) {
            return true;
        }
        if (in_source(use) > in_source(move)) {
            return false;
        }
        if (!cycles) {
            cycles.emplace(edges, events);
        }
        return cycles->joins(events[use].point, events[move].point);
    };
    const std::string name = value_name(graph, fields, value.item);
    std::vector<Violation> violations;
    std::set<std::pair<std::uint32_t, std::uint32_t>> said;
    for (const std::size_t move : moves) {
        const std::size_t use = first[move].value_or(move);
        const bool repeated = is_repeated(move, use);
        const Span at = span_at(graph, events[repeated ? move : use].point);
        if (!said.insert(span_key(at)).second) {
            continue;
        }
        RelatedLocation related = reasons.of(events[move].point, value.item);
        if (repeated) {
            related.message += ", in an earlier pass of the loop";
        }
        violations.push_back(
            {.code = analysis::detail::kUseAfterMove,
             .at = at,
             .message = repeated
                            ? std::format("{} is moved again on a later pass of the loop", name)
                            : std::format("{} is used after it was moved", name),
             .related = {std::move(related)}});
    }
    return violations;
}

// The uses of moved fields that are reported, by local and span. A use of a whole value uses each
// of its moved fields, and is reported once, for the first of them (ADR 0055, row 12).
class SaidOfFields {
public:
    SaidOfFields(const Graph& graph, std::span<const MovedField> fields)
        : first_{graph.locals.size() + graph.temps.size()}, fields_{fields} {}

    // Whether the use of the value at the place is new. That of a value that is no field always is.
    [[nodiscard]] bool add(std::size_t item, Span at) {
        return item < first_ ||
               said_.emplace(fields_[item - first_].local.index, span_key(at)).second;
    }

private:
    std::size_t first_;  // the item of the first field
    std::span<const MovedField> fields_;
    std::set<std::pair<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>>> said_;
};

// Every value with a bad use, its uses in source order, by the first of them.
[[nodiscard]] std::vector<Misused> misused_values(const Graph& graph, const Edges& edges,
                                                  const Rows<ValueEvent>& log,
                                                  std::span<const std::size_t> items) {
    std::vector<Misused> misused;
    MovedAnalysis analysis{edges};
    for (std::size_t from = 0; from < items.size(); from += kBatch) {
        const std::span<const std::size_t> batch =
            items.subspan(from, std::min(kBatch, items.size() - from));
        const std::vector<std::vector<std::size_t>> found = analysis.run(
            batch | std::views::transform([&log](std::size_t item) { return log[item]; }) |
            std::ranges::to<std::vector>());
        for (std::size_t at = 0; at < batch.size(); ++at) {
            if (!found[at].empty()) {
                misused.push_back({.events = log[batch[at]], .item = batch[at], .uses = found[at]});
            }
        }
    }
    const auto order_of = [&graph](const Misused& value, std::size_t use) {
        return source_order(graph, value.events[use].point);
    };
    for (Misused& value : misused) {
        std::ranges::sort(value.uses, {}, [&](std::size_t use) { return order_of(value, use); });
    }
    std::ranges::stable_sort(
        misused, {}, [&](const Misused& value) { return order_of(value, value.uses.front()); });
    return misused;
}

// The values that have a move and a use, which alone can be misused.
[[nodiscard]] std::vector<std::size_t> items_to_check(const Rows<ValueEvent>& log) {
    std::vector<std::size_t> items;
    for (std::size_t item = 0; item < log.size(); ++item) {
        if (may_be_misused(log[item])) {
            items.push_back(item);
        }
    }
    return items;
}

}  // namespace

Findings check_moves(const Graph& graph, const names::Resolution& resolution, std::size_t limit,
                     FieldMoves fields, std::optional<ViewTypes> views) {
    return check_moves(graph, facts_of(graph), resolution, limit, fields, views);
}

Findings check_moves(const Graph& graph, const GraphFacts& facts,
                     const names::Resolution& resolution, std::size_t limit, FieldMoves fields,
                     std::optional<ViewTypes> views) {
    const ValueEvents log{graph, facts.reached, fields, views};
    const std::vector<std::size_t> items = items_to_check(log.all());
    const std::vector<Violation> rejected = log.rejected();
    if (items.empty() && rejected.empty()) {
        return {};
    }
    const Edges& edges = facts.edges;
    const std::vector<Misused> misused = misused_values(graph, edges, log.all(), items);

    Findings findings;
    std::ranges::transform(rejected, std::back_inserter(findings.refused), &Violation::at);
    // Both lists are in source order, and are taken together in it. At one place, a use of what was
    // moved comes first.
    std::optional<Reasons> reasons;
    std::span<const Misused> values{misused};
    std::span<const Violation> moves{rejected};
    SaidOfFields said{graph, log.fields()};
    std::size_t taken = 0;
    while (!values.empty() || !moves.empty()) {
        const std::optional<Span> use =
            values.empty() ? std::nullopt
                           : std::optional{span_at(
                                 graph, values.front().events[values.front().uses.front()].point)};
        if (!use || (!moves.empty() && moves.front().at.begin < use->begin)) {
            if (taken < limit) {
                findings.kept.push_back(moves.front());
            } else {
                leave_out(findings, moves.front().at);
            }
            moves = moves.subspan(1);
            ++taken;
            continue;
        }
        const std::size_t item = values.front().item;
        if (taken < limit) {
            if (!reasons) {
                reasons.emplace(graph, resolution);
            }
            std::vector<Violation> found =
                violations_of(graph, edges, *reasons, log.fields(), values.front());
            std::erase_if(found, [&said, item](const Violation& violation) {
                return !said.add(item, violation.at);
            });
            // A value of which all is said already takes no room.
            taken += found.empty() ? 0U : 1U;
            std::ranges::move(found, std::back_inserter(findings.kept));
        } else if (said.add(item, *use)) {
            leave_out(findings, *use);
        }
        values = values.subspan(1);
    }
    std::ranges::stable_sort(findings.kept, {},
                             [](const Violation& violation) { return violation.at.begin; });
    // One value may have more errors than there is room for.
    while (findings.kept.size() > limit) {
        leave_out(findings, findings.kept.back().at);
        findings.kept.pop_back();
    }
    return findings;
}

}  // namespace nex::analysis::ownership::detail
