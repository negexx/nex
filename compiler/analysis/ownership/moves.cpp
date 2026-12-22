// Three passes. A scan lists what happens to each local and owned temporary, in block order. Then a
// forward analysis finds the uses that a move may reach, one bit for each value that is moved, 64
// values at a time and only over the blocks that a moved value reaches. Last, for a value with such
// a use, a walk back from each use finds the moves that reach it first. The scan also finds the
// moves that the rules of places.hpp reject, which are uses and move nothing.
#include "analysis/ownership/moves.hpp"

#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/places.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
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
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::BlockId;
using flow::Graph;
using flow::Instruction;
using flow::LocalId;
using flow::LocalKind;
using flow::TempId;

// ----- What happens to each value -----

// An instruction of a block, or its terminator, which comes after them all.
struct Point {
    std::uint32_t block{};
    std::uint32_t at{};

    friend bool operator==(const Point&, const Point&) = default;
};

// What one point does to one value: it uses it, then moves it, then writes the whole of it.
struct Event {
    Point point;
    bool uses{};
    bool moves{};
    bool writes{};
};

// Whether the value is gone after the event.
[[nodiscard]] constexpr bool leaves_moved(const Event& event) noexcept {
    return event.moves && !event.writes;
}

// Whether the event changes whether the value is gone. A use alone does not.
[[nodiscard]] constexpr bool decides(const Event& event) noexcept {
    return event.moves || event.writes;
}

using Events = std::vector<Event>;  // of one value, in block order

[[nodiscard]] bool is_payload_move(const flow::Read& read) noexcept {
    return read.access == flow::Access::move && !read.place.projections.empty() &&
           read.place.projections.back().kind == flow::ProjectionKind::payload;
}

[[nodiscard]] std::string_view callee_name(const flow::Callee& callee,
                                           const names::Resolution& resolution) {
    return callee.symbol ? std::string_view{names::symbol(resolution, *callee.symbol).name}
                         : callee.name;
}

// The events of each local, then of each owned temporary, in the blocks that are reached. A value
// that is no owned temporary is Copy or a loan, and is never moved.
class EventLog {
public:
    EventLog(const Graph& graph, const std::vector<bool>& reached, std::optional<ViewTypes> views)
        : graph_{graph}, views_{views}, rules_{graph},
          events_(graph.locals.size() + graph.temps.size()) {
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            if (reached[block]) {
                read(block);
            }
        }
        if (views) {
            std::ranges::move(held_views(graph, *views, reached), std::back_inserter(rejected_));
        }
    }

    [[nodiscard]] std::span<const Events> all() const noexcept { return events_; }

    // What is refused where it stands, in source order. A ? takes the success and the error in one
    // place, which counts once, and a move that may not be made (NX0210, NX0211) comes before what
    // is done with a view holder there.
    [[nodiscard]] std::vector<Violation> rejected() const {
        const auto held = [](const Violation& violation) {
            return violation.code == analysis::detail::kHeldView;
        };
        std::vector<Violation> moves = rejected_;
        std::ranges::stable_sort(moves, {}, [&held](const Violation& violation) {
            return std::tuple{violation.at.begin, violation.at.end, held(violation),
                              violation.code};
        });
        const auto repeated =
            std::ranges::unique(moves, [&held](const Violation& first, const Violation& next) {
                return first.at.begin == next.at.begin && first.at.end == next.at.end &&
                       (first.code == next.code || held(next));
            });
        moves.erase(repeated.begin(), repeated.end());
        return moves;
    }

private:
    // A temporary that is not owned is not followed.
    [[nodiscard]] static constexpr bool followed(LocalId /*local*/) noexcept { return true; }

    [[nodiscard]] bool followed(TempId temp) const { return graph_.get().temps[temp.index].owned; }

    [[nodiscard]] static constexpr std::size_t slot(LocalId local) noexcept { return local.index; }

    [[nodiscard]] std::size_t slot(TempId temp) const noexcept {
        return graph_.get().locals.size() + temp.index;
    }

    [[nodiscard]] static Event& event_in(Events& events, Point point) {
        if (events.empty() || events.back().point != point) {
            events.push_back({.point = point});
        }
        return events.back();
    }

    void mark(auto value, Point point, bool Event::* what) {
        if (followed(value)) {
            event_in(events_[slot(value)], point).*what = true;
        }
    }

    void read(std::uint32_t block) {
        const flow::Block& from = graph_.get().blocks[block];
        Point point{.block = block, .at = 0};
        for (const Instruction& instruction : from.instructions) {
            read(instruction, point);
            ++point.at;
        }
        const flow::detail::Mentions mentions = flow::detail::mentions_of(from.terminator);
        mark_all(mentions.read, point, &Event::uses);
        mark_all(mentions.locals, point, &Event::uses);
    }

    void read(const Instruction& instruction, Point point) {
        const flow::detail::Mentions mentions = flow::detail::mentions_of(instruction);
        // Init and a store to a bare local name one local, which they write.
        const auto* store = std::get_if<flow::Store>(&instruction.data);
        const bool whole = std::holds_alternative<flow::Init>(instruction.data) ||
                           (store != nullptr && store->place.projections.empty());
        mark_all(mentions.read, point, &Event::uses);
        mark_all(mentions.locals, point, whole ? &Event::writes : &Event::uses);
        mark_all(flow::consumed(instruction), point, &Event::moves);
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            const bool bare = read->access == flow::Access::move &&
                              read->place.projections.empty() &&
                              std::holds_alternative<LocalId>(read->place.root);
            if (std::optional<Violation> broken = rules_.rejected(*read, instruction.span)) {
                rejected_.push_back(std::move(*broken));
            } else if ((bare && !stays(read->result)) || is_payload_move(*read)) {
                mark_item(read->place.root, point, &Event::moves);
            }
        }
        if (mentions.defined) {
            mark(*mentions.defined, point, &Event::writes);
        }
        if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
            mark_item(begin->item, point, &Event::writes);
        }
        if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
            mark_item(end->item, point, &Event::writes);
        }
    }

    // A view holder is not moved: `_ =` only uses it, and everything else that takes it is
    // refused.
    [[nodiscard]] bool stays(TempId read) const {
        return views_ && views_->holder(graph_.get().temps[read.index].type);
    }

    void mark_all(const auto& values, Point point, bool Event::* what) {
        for (const auto value : values) {
            mark(value, point, what);
        }
    }

    void mark_item(const flow::Item& item, Point point, bool Event::* what) {
        std::visit([this, point, what](auto value) { mark(value, point, what); }, item);
    }

    std::reference_wrapper<const Graph> graph_;
    std::optional<ViewTypes> views_;
    MoveRules rules_;
    std::vector<Events> events_;
    std::vector<Violation> rejected_;
};

// Whether a move of the value may reach a use of it. Most temporaries are made and consumed once in
// one block, and need no analysis.
[[nodiscard]] bool may_be_misused(const Events& events) {
    if (std::ranges::none_of(events, &Event::moves)) {
        return false;
    }
    if (std::ranges::count_if(events, &Event::uses) > 1) {
        return true;
    }
    const auto use = std::ranges::find_if(events, &Event::uses);
    return use == events.begin() || !std::prev(use)->writes ||
           std::prev(use)->point.block != use->point.block;
}

// ----- Which uses a move may reach -----

// The edges between the blocks that are reached, and a reverse postorder of them.
struct Edges {
    std::vector<std::vector<BlockId>> successors;
    std::vector<std::vector<BlockId>> predecessors;
    std::vector<std::uint32_t> order;  // by BlockId: its place in blocks
    std::vector<BlockId> blocks;
};

[[nodiscard]] Edges edges_of(const Graph& graph, const std::vector<bool>& reached) {
    const std::size_t count = graph.blocks.size();
    Edges edges{.successors = std::vector<std::vector<BlockId>>(count),
                .predecessors = std::vector<std::vector<BlockId>>(count),
                .order = std::vector<std::uint32_t>(count),
                .blocks = {}};
    for (std::uint32_t block = 0; block < count; ++block) {
        if (!reached[block]) {
            continue;
        }
        edges.successors[block] = flow::detail::successors(graph.blocks[block].terminator);
        for (const BlockId next : edges.successors[block]) {
            edges.predecessors[next.index].push_back({.index = block});
        }
    }

    struct Visit {
        BlockId block;
        std::size_t next{};
    };

    std::vector<bool> entered(count);
    std::vector<Visit> open{{.block = {.index = 0}}};
    entered[0] = true;
    while (!open.empty()) {
        Visit& visit = open.back();
        const std::vector<BlockId>& next = edges.successors[visit.block.index];
        if (visit.next == next.size()) {
            edges.blocks.push_back(visit.block);
            open.pop_back();
            continue;
        }
        const BlockId to = next[visit.next++];
        if (!entered[to.index]) {
            entered[to.index] = true;
            open.push_back({.block = to});
        }
    }
    std::ranges::reverse(edges.blocks);
    for (std::uint32_t at = 0; at < edges.blocks.size(); ++at) {
        edges.order[edges.blocks[at].index] = at;
    }
    return edges;
}

// A value with a use that a move may reach.
struct Misused {
    std::reference_wrapper<const Events> events;
    std::size_t item{};             // the place of the value in the log
    std::vector<std::size_t> uses;  // such uses, by their place in the events
};

// Which values may be moved where a block starts. The state is kept from batch to batch, and only
// what a batch wrote is cleared.
class MovedAnalysis {
public:
    static constexpr std::size_t kBatch = 64;

    explicit MovedAnalysis(const Edges& edges) : edges_{edges}, blocks_(edges.successors.size()) {}

    // At most kBatch values; the bad uses of each, none for most.
    [[nodiscard]] std::vector<std::vector<std::size_t>>
    run(std::span<const std::reference_wrapper<const Events>> batch) {
        std::vector<std::uint32_t> written;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const std::uint64_t bit = std::uint64_t{1} << at;
            for (const Event& event : batch[at].get()) {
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
            found[at] = bad_uses(batch[at], std::uint64_t{1} << at);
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

    [[nodiscard]] std::vector<std::size_t> bad_uses(const Events& events, std::uint64_t bit) const {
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

[[nodiscard]] Span span_at(const Graph& graph, Point point) {
    const flow::Block& block = graph.blocks[point.block];
    return point.at < block.instructions.size() ? block.instructions[point.at].span
                                                : block.terminator_span;
}

// The order of the source, and of the graph where two places start at the same one.
[[nodiscard]] std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>
source_order(const Graph& graph, Point point) {
    return {span_at(graph, point).begin, point.block, point.at};
}

// What the use at a place in the events is the first of, by the place of each move there. A walk
// back from each use, in source order, stops at the move or write before it on each path, passing
// the events that only use the value, and no block is passed twice: a move that an earlier walk
// found has its use already.
[[nodiscard]] std::vector<std::optional<std::size_t>>
first_uses(const Edges& edges, const Events& events, std::span<const std::size_t> uses) {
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
    WriteFreeCycles(const Edges& edges, const Events& events) : cycle_(edges.successors.size()) {
        analysis::detail::Graph arcs(edges.successors.size());
        for (std::uint32_t block = 0; block < arcs.size(); ++block) {
            arcs[block] = edges.successors[block] | std::views::transform(&BlockId::index) |
                          std::ranges::to<std::vector>();
        }
        for (const Event& event : events) {
            if (event.writes) {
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
                if (const auto* temp = std::get_if<TempId>(&test->place.root)) {
                    consume(*temp, point);
                }
            }
        }
    }

    // The move at that point of the value: a local or an owned temporary, by its place in the log.
    [[nodiscard]] RelatedLocation of(Point move, std::size_t item) const {
        const Graph& graph = graph_.get();
        const Instruction& instruction = graph.blocks[move.block].instructions[move.at];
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
            const std::string_view name = callee_name(call->callee, resolution_);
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
            case LocalKind::parameter:
            case LocalKind::self:
            case LocalKind::counter:
            case LocalKind::scrutinee:
                break;
        }
        return {.span = move, .message = "moved here"};
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::vector<std::optional<Point>> consumers_;  // by TempId: the first, a case test included
};

[[nodiscard]] std::string value_name(const Graph& graph, std::size_t item) {
    if (item < graph.locals.size() && !graph.locals[item].name.empty()) {
        return std::format("`{}`", graph.locals[item].name);
    }
    return "this value";
}

// One violation for each move that reaches a use, in the source order of the moves, less those that
// repeat the place of an earlier one.
[[nodiscard]] std::vector<Violation> violations_of(const Graph& graph, const Edges& edges,
                                                   const Reasons& reasons, const Misused& value) {
    const Events& events = value.events;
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
    const std::string name = value_name(graph, value.item);
    std::vector<Violation> violations;
    std::set<std::pair<std::uint32_t, std::uint32_t>> said;
    for (const std::size_t move : moves) {
        const std::size_t use = first[move].value_or(move);
        const bool repeated = is_repeated(move, use);
        const Span at = span_at(graph, events[repeated ? move : use].point);
        if (!said.emplace(at.begin, at.end).second) {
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

// Every value with a bad use, its uses in source order, by the first of them.
[[nodiscard]] std::vector<Misused> misused_values(const Graph& graph, const Edges& edges,
                                                  std::span<const Events> log,
                                                  std::span<const std::size_t> items) {
    std::vector<Misused> misused;
    MovedAnalysis analysis{edges};
    for (std::size_t from = 0; from < items.size(); from += MovedAnalysis::kBatch) {
        const std::span<const std::size_t> batch =
            items.subspan(from, std::min(MovedAnalysis::kBatch, items.size() - from));
        const std::vector<std::vector<std::size_t>> found = analysis.run(
            batch |
            std::views::transform([log](std::size_t item) { return std::cref(log[item]); }) |
            std::ranges::to<std::vector>());
        for (std::size_t at = 0; at < batch.size(); ++at) {
            if (!found[at].empty()) {
                misused.push_back({.events = log[batch[at]], .item = batch[at], .uses = found[at]});
            }
        }
    }
    const auto order_of = [&graph](const Misused& value, std::size_t use) {
        return source_order(graph, value.events.get()[use].point);
    };
    for (Misused& value : misused) {
        std::ranges::sort(value.uses, {}, [&](std::size_t use) { return order_of(value, use); });
    }
    std::ranges::stable_sort(
        misused, {}, [&](const Misused& value) { return order_of(value, value.uses.front()); });
    return misused;
}

// The values that have a move and a use, which alone can be misused.
[[nodiscard]] std::vector<std::size_t> items_to_check(std::span<const Events> log) {
    std::vector<std::size_t> items;
    for (std::size_t item = 0; item < log.size(); ++item) {
        if (may_be_misused(log[item])) {
            items.push_back(item);
        }
    }
    return items;
}

// Counts a violation that there is no room for, and keeps the place of the first.
void leave_out(Findings& findings, Span at) {
    ++findings.left_out;
    if (!findings.first_left_out || at.begin < findings.first_left_out->begin) {
        findings.first_left_out = at;
    }
}

}  // namespace

Findings check_moves(const Graph& graph, const names::Resolution& resolution, std::size_t limit,
                     std::optional<ViewTypes> views) {
    const std::vector<bool> reached = flow::reachable(graph);
    const EventLog log{graph, reached, views};
    const std::vector<std::size_t> items = items_to_check(log.all());
    const std::vector<Violation> rejected = log.rejected();
    if (items.empty() && rejected.empty()) {
        return {};
    }
    const Edges edges = edges_of(graph, reached);
    const std::vector<Misused> misused = misused_values(graph, edges, log.all(), items);

    Findings findings;
    std::ranges::transform(rejected, std::back_inserter(findings.refused), &Violation::at);
    // Both lists are in source order, and are taken together in it. At one place, a use of what was
    // moved comes first.
    std::optional<Reasons> reasons;
    std::span<const Misused> values{misused};
    std::span<const Violation> moves{rejected};
    for (std::size_t taken = 0; !values.empty() || !moves.empty(); ++taken) {
        const std::optional<Span> use =
            values.empty()
                ? std::nullopt
                : std::optional{span_at(
                      graph, values.front().events.get()[values.front().uses.front()].point)};
        if (!use || (!moves.empty() && moves.front().at.begin < use->begin)) {
            if (taken < limit) {
                findings.kept.push_back(moves.front());
            } else {
                leave_out(findings, moves.front().at);
            }
            moves = moves.subspan(1);
            continue;
        }
        if (taken < limit) {
            if (!reasons) {
                reasons.emplace(graph, resolution);
            }
            std::ranges::move(violations_of(graph, edges, *reasons, values.front()),
                              std::back_inserter(findings.kept));
        } else {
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
