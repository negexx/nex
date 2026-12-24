// The holders are the nodes of a graph whose edges say where the views of each come from. A holder
// is made by one walk down the dominator tree, as in static single assignment form, so the edges
// are fixed before anything is spread along them. Then 64 holders are looked at together: a walk
// back over the blocks finds where each is live, and a walk back over the edges finds the roots
// that each has a view of. An access is blocked where a live holder has its root. Only holders that
// a view of an accessed root can reach are looked at.
//
// What a value is given to may last longer than what it views. For that, 64 owners at a time are
// spread forward along the edges, up to the values that are handed over.
//
// A view that is stored through a ViewMut goes to the binding that the ViewMut is reached by, and
// to the caller too: no local can own storage whose elements are views. So it is used where the
// function is left, whatever becomes of the binding.
//
// A call that is given a ViewMut of views may store the other arguments through it, so it is such a
// store. What each argument gives has a holder of its own, which has what the argument lends too.
// All before an argument and all after it are joined step by step, so that each of many targets has
// all but itself with a fixed number of edges for each argument.
//
// The result of a call that is given a ViewMut to edit holds its binding too, so that the old value
// is not used beside the new one. In `x = f(x)` the store ends the old value, so the new version of
// x does not hold x itself (ADR 0023). All that the old one viewed comes along the edges still, and
// any other view through it is live at the store or is not used again.
#include "analysis/ownership/holders.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/compact_optional.hpp"
#include "support/rows.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <queue>
#include <ranges>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::BlockId;
using flow::Instruction;
using flow::LocalId;
using flow::LocalKind;
using flow::TempId;

constexpr std::size_t kBatch = 64;

[[nodiscard]] constexpr std::uint64_t bit(std::size_t at) noexcept {
    return std::uint64_t{1} << at;
}

[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t> order_of(Point point) noexcept {
    return {point.block, point.at};
}

// The point of a track for that of an instruction or a terminator.
[[nodiscard]] constexpr Point in_track(Point point) noexcept {
    return {.block = point.block, .at = point.at + 1};
}

[[nodiscard]] bool is_exit(const flow::Block& block) noexcept {
    return std::holds_alternative<flow::ReturnTerminator>(block.terminator);
}

// The points that are in the block, of points in order.
[[nodiscard]] std::span<const Point> in_block(std::span<const Point> points, std::uint32_t block) {
    const auto found = std::ranges::equal_range(points, block, {}, &Point::block);
    return {found.begin(), found.end()};
}

// ----- Where a value is live -----

// The blocks that each of up to kBatch values is live into and out of. The state is kept from
// batch to batch, and only what a batch wrote is cleared. Each value has one bit.
class Liveness {
public:
    explicit Liveness(const Edges& edges) : edges_{edges}, blocks_(edges.successors.size()) {}

    void run(std::span<const Track> batch) {
        for (const std::uint32_t block : touched_) {
            blocks_[block] = {};
        }
        touched_.clear();
        for (std::size_t at = 0; at < batch.size(); ++at) {
            for (const Point def : batch[at].defs) {
                state_of(def.block).defines |= bit(at);
            }
        }
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const Track& track = batch[at];
            for (const Point use : track.uses) {
                const std::span<const Point> before = in_block(track.defs, use.block);
                if (before.empty() || before.front().at >= use.at) {
                    enter(use.block, bit(at));
                }
            }
        }
        // The last blocks first, so that a block waits for what is after it and is mostly visited
        // once. Each value crosses each edge once.
        while (!waiting_.empty()) {
            const std::uint32_t block = edges_.get().blocks[waiting_.top()].index;
            waiting_.pop();
            const std::uint64_t live = std::exchange(blocks_[block].fresh, 0);
            for (const BlockId from : edges_.get().predecessors[block]) {
                State& state = state_of(from.index);
                state.leaves |= live;
                enter(from.index, live & ~state.defines);
            }
        }
    }

    [[nodiscard]] std::uint64_t entering(std::uint32_t block) const {
        return blocks_[block].enters;
    }

    [[nodiscard]] std::uint64_t leaving(std::uint32_t block) const { return blocks_[block].leaves; }

    // The blocks where some value of the batch is used, made or live.
    [[nodiscard]] std::span<const std::uint32_t> touched() const noexcept { return touched_; }

private:
    struct State {
        std::uint64_t defines{};
        std::uint64_t enters{};
        std::uint64_t leaves{};
        std::uint64_t fresh{};  // of what enters, what is not spread yet
        bool touched{};
    };

    [[nodiscard]] State& state_of(std::uint32_t block) {
        State& state = blocks_[block];
        if (!state.touched) {
            state.touched = true;
            touched_.push_back(block);
        }
        return state;
    }

    void enter(std::uint32_t block, std::uint64_t live) {
        State& state = state_of(block);
        const std::uint64_t added = live & ~state.enters;
        if (added == 0) {
            return;
        }
        if (state.fresh == 0) {
            waiting_.push(edges_.get().order[block]);
        }
        state.enters |= added;
        state.fresh |= added;
    }

    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;  // by BlockId
    std::vector<std::uint32_t> touched_;
    std::priority_queue<std::uint32_t> waiting_;
};

// ----- The versions of the bindings -----

// By BlockId: the blocks where what the block decides meets what another way decides. A walk up
// from each predecessor stops where the one from an earlier predecessor passed, so the time is the
// size of the result.
[[nodiscard]] Rows<BlockId> frontiers_of(const Edges& edges,
                                         const flow::detail::Dominators& dominators) {
    const std::size_t count = edges.successors.size();
    std::vector<std::pair<std::uint32_t, BlockId>> found;
    std::vector<CompactOptional<BlockId>> last(count);  // by BlockId: of those found for it
    for (const BlockId block : edges.blocks) {
        const std::span<const BlockId> before = edges.predecessors[block.index];
        const std::optional<BlockId> top = dominators.immediate(block);
        if (before.size() < 2) {
            continue;
        }
        for (const BlockId from : before) {
            std::optional<BlockId> at = from;
            while (at && at != top) {
                if (last[at->index] == block) {
                    break;
                }
                last[at->index] = block;
                found.emplace_back(at->index, block);
                at = dominators.immediate(*at);
            }
        }
    }
    return {count, found};
}

// A local that may hold views is given a value.
struct Change {
    LocalId local;
    std::optional<TempId> value;
};

// Something is stored through a ViewMut that the binding holds, which keeps that too.
struct Stored {
    LocalId binding;
    TempId temp;  // the value, or the argument of a call that the others may be stored in
};

class Maker {
public:
    Maker(const flow::Graph& graph, const Roots& roots, const Edges& edges)
        : graph_{graph}, roots_{roots}, edges_{edges},
          caller_{.index = static_cast<std::uint32_t>(graph.locals.size())},
          followed_(graph.locals.size() + 1), of_temp_(graph.temps.size()),
          current_(graph.locals.size() + 1), given_(graph.locals.size()),
          meeting_(graph.blocks.size()) {
        for (std::size_t at = 0; at < graph.locals.size(); ++at) {
            const flow::Local& local = graph.locals[at];
            followed_[at] = local.kind != LocalKind::counter && local.kind != LocalKind::result &&
                            roots.has_view(local.type);
        }
        // With no local that holds a view there is no named one, and nothing outlives an owner.
        if (std::ranges::contains(followed_, true) ||
            (graph.result && roots.has_view(graph.locals[graph.result->index].type))) {
            // About one entry for each value: enough to spare most of the growing.
            const std::size_t values = graph.temps.size() + graph.locals.size();
            used_.reserve(values);
            defined_.reserve(values);
            linked_.reserve(values);
            note_locals();
            const flow::detail::Dominators dominators{graph};
            place_meetings(dominators);
            walk(dominators);
            from_ = {holders_.size(), linked_};
            for (const Replaced& replaced : replaced_) {
                release(replaced);
            }
            keep_passed();
        }
    }

    [[nodiscard]] HolderGraph take_nodes() {
        holders_.shrink_to_fit();
        return {.holders = std::move(holders_),
                .from = std::move(from_),
                .uses = std::move(uses_),
                .defs = std::move(defs_)};
    }

    [[nodiscard]] std::vector<CompactOptional<std::uint32_t>> take_temps() {
        return std::move(of_temp_);
    }

    [[nodiscard]] std::vector<std::pair<TempId, std::uint32_t>> take_stored() {
        std::ranges::stable_sort(of_stored_, {}, &std::pair<TempId, std::uint32_t>::first);
        return std::move(of_stored_);
    }

    [[nodiscard]] LocalTracks take_tracks() { return std::move(tracks_); }

    [[nodiscard]] std::vector<std::optional<std::uint32_t>> take_given() {
        return std::move(given_);
    }

private:
    // What is found of a holder, or of a local, with its number.
    using Points = std::vector<std::pair<std::uint32_t, Point>>;

    // A version that goes into another one at a point, which is no use of it by itself.
    struct Passed {
        std::uint32_t from{};
        Point point;
    };

    // A ViewMut binding is assigned.
    struct Replaced {
        std::uint32_t version{};  // the new one
        std::uint32_t value{};
    };

    [[nodiscard]] const flow::Local& local(LocalId id) const {
        return graph_.get().locals[id.index];
    }

    [[nodiscard]] bool passes_on(LocalId id) const {
        return id != caller_ && is_passing(local(id).kind);
    }

    [[nodiscard]] bool holds_views(TempId temp) const {
        return roots_.get().held(temp).views != HoldSet{};
    }

    // Whether it holds no view, and an element of a view, or what one leads to, is lent by it.
    [[nodiscard]] bool is_borrowed_of_view(TempId temp) const {
        return !holds_views(temp) && roots_.get().held(temp).lends != HoldSet{} &&
               roots_.get().source(temp).through.has_value();
    }

    [[nodiscard]] std::optional<LocalId> followed(const flow::Root& root) const {
        const auto* id = std::get_if<LocalId>(&root);
        return id != nullptr && followed_[id->index] ? std::optional{*id} : std::nullopt;
    }

    [[nodiscard]] std::optional<Change> change_of(const Instruction& instruction) const {
        if (const auto* init = std::get_if<flow::Init>(&instruction.data);
            init != nullptr && followed(init->local)) {
            return Change{.local = init->local, .value = init->value};
        }
        const auto* store = std::get_if<flow::Store>(&instruction.data);
        if (store == nullptr) {
            return std::nullopt;
        }
        // A local that may hold views has no field, so this replaces its value.
        const std::optional<LocalId> stored = followed(store->place.root);
        return stored ? std::optional{Change{.local = *stored, .value = store->value}}
                      : std::nullopt;
    }

    // What is stored through a ViewMut, by each binding that the ViewMut is reached by.
    [[nodiscard]] std::vector<Stored> stores_of(const Instruction& instruction) const {
        std::vector<Stored> stores;
        if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
            const auto* through = std::get_if<TempId>(&store->place.root);
            if (through != nullptr && holds_views(store->value)) {
                store_through(*through, store->value, stores);
            }
        } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            for (const flow::Argument& argument : call->arguments) {
                if (roots_.get().storing(argument.value).target) {
                    store_through(argument.value, argument.value, stores);
                }
            }
        }
        return stores;
    }

    // A binding that a ViewMut is reached by is one that supplies what it views. After a match
    // there may be several.
    void store_through(TempId view, TempId temp, std::vector<Stored>& stores) const {
        for (const Hold& hold : roots_.get().holds(roots_.get().held(view).views)) {
            if (hold.named) {
                stores.push_back(
                    {.binding = {.index = roots_.get().root(hold.root).index}, .temp = temp});
            }
        }
    }

    // ----- The locals -----

    // Where each local is used, given a value, and given a view.
    struct Noted {
        Points uses;
        Points defs;
        std::vector<std::pair<std::uint32_t, BlockId>> changed;
    };

    void note_locals() {
        Noted noted;
        for (const LocalId parameter : graph_.get().parameters) {
            if (followed_[parameter.index]) {
                noted.defs.emplace_back(parameter.index, Point{.block = 0, .at = 0});
                noted.changed.emplace_back(parameter.index, BlockId{.index = 0});
            }
        }
        noted.changed.emplace_back(caller_.index, BlockId{.index = 0});
        for (std::uint32_t block = 0; block < graph_.get().blocks.size(); ++block) {
            if (block == 0 || !edges_.get().predecessors[block].empty()) {
                note_locals(block, noted);
            }
        }
        const std::size_t count = followed_.size();
        tracks_ = {.uses = {count, noted.uses}, .defs = {count, noted.defs}};
        changed_ = {count, noted.changed};
        for (std::uint32_t at = 0; at < count; ++at) {
            if (followed_[at] && passes_on({.index = at})) {
                const std::uint32_t holder = add(LocalId{.index = at});
                const Track track = track_in(tracks_, {.index = at});
                for (const Point use : track.uses) {
                    used_.emplace_back(holder, use);
                }
                for (const Point def : track.defs) {
                    defined_.emplace_back(holder, def);
                }
                current_[at] = holder;
            }
        }
    }

    void note_locals(std::uint32_t block, Noted& noted) {
        const flow::Block& from = graph_.get().blocks[block];
        Point point{.block = block, .at = 1};
        for (const Instruction& instruction : from.instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            if (const auto used = read != nullptr ? followed(read->place.root) : std::nullopt) {
                noted.uses.emplace_back(used->index, point);
            }
            if (const std::optional<Change> change = change_of(instruction)) {
                noted.changed.emplace_back(change->local.index, BlockId{.index = block});
                noted.defs.emplace_back(change->local.index, point);
            }
            const std::vector<Stored> stores = stores_of(instruction);
            for (const Stored& stored : stores) {
                noted.changed.emplace_back(stored.binding.index, BlockId{.index = block});
            }
            if (!stores.empty()) {
                noted.changed.emplace_back(caller_.index, BlockId{.index = block});
            }
            ++point.at;
        }
        for (const LocalId used : flow::detail::mentions_of(graph_.get(), from.terminator).locals) {
            noted.uses.emplace_back(used.index, point);
        }
        if (is_exit(from)) {
            noted.uses.emplace_back(caller_.index, point);
        }
    }

    // ----- Where versions meet -----

    // A binding that is given a value once has one version wherever it is in scope.
    void place_meetings(const flow::detail::Dominators& dominators) {
        std::vector<LocalId> changing;
        for (std::uint32_t at = 0; at < changed_.size(); ++at) {
            if (changed_[at].size() > 1 && !passes_on({.index = at})) {
                changing.push_back({.index = at});
            }
        }
        if (changing.empty()) {
            return;
        }
        const Rows<BlockId> frontiers = frontiers_of(edges_, dominators);
        Liveness liveness{edges_};
        std::vector<std::optional<LocalId>> placed(graph_.get().blocks.size());  // the last there
        for (const std::span<const LocalId> batch : changing | std::views::chunk(kBatch)) {
            liveness.run(batch | std::views::transform([this](LocalId id) {
                             return track_in(tracks_, id);
                         }) |
                         std::ranges::to<std::vector>());
            for (std::size_t at = 0; at < batch.size(); ++at) {
                place_meetings(batch[at], frontiers, placed, [&liveness, at](BlockId block) {
                    return (liveness.entering(block.index) & bit(at)) != 0;
                });
            }
        }
    }

    void place_meetings(LocalId id, const Rows<BlockId>& frontiers,
                        std::vector<std::optional<LocalId>>& placed, const auto& is_live) {
        std::vector<BlockId> waiting{std::from_range, changed_[id.index]};
        while (!waiting.empty()) {
            const BlockId from = waiting.back();
            waiting.pop_back();
            for (const BlockId block : frontiers[from.index]) {
                if (placed[block.index] != id && is_live(block)) {
                    placed[block.index] = id;
                    meet(block, id);
                    waiting.push_back(block);
                }
            }
        }
    }

    void meet(BlockId block, LocalId id) {
        const std::uint32_t version = add(id);
        defined_.emplace_back(version, Point{.block = block.index, .at = 0});
        meeting_[block.index].push_back(version);
    }

    // ----- The walk -----

    std::uint32_t add(flow::Root of) {
        const auto id = static_cast<std::uint32_t>(holders_.size());
        Holder& made = holders_.emplace_back(
            Holder{.of = of, .formed = {}, .stored = std::nullopt, .released = std::nullopt});
        if (const auto* temp = std::get_if<TempId>(&of)) {
            const TypeKind kind =
                roots_.get().unwrapped_kind_of(graph_.get().temps[temp->index].type);
            made.shared = is_shared_view(kind);
            made.exclusive = kind == TypeKind::view_mut;
        } else if (const LocalId holding = std::get<LocalId>(of); holding != caller_) {
            made.binding = !passes_on(holding);
            made.shared = is_shared_view(roots_.get().unwrapped_kind_of(local(holding).type));
        }
        return id;
    }

    void set_current(LocalId id, std::uint32_t version) {
        undo_.emplace_back(id, current_[id.index]);
        current_[id.index] = version;
    }

    void walk(const flow::detail::Dominators& dominators) {
        for (const LocalId parameter : graph_.get().parameters) {
            if (followed_[parameter.index]) {
                const std::uint32_t version = add(parameter);
                defined_.emplace_back(version, Point{.block = 0, .at = 0});
                current_[parameter.index] = version;
                given_[parameter.index] = version;
            }
        }

        // A block that is waiting, or the end of one: how much of undo_ is of what is above it.
        struct Visit {
            BlockId block;
            std::optional<std::size_t> above = std::nullopt;
        };

        std::vector<Visit> open{{.block = {.index = 0}}};
        while (!open.empty()) {
            const Visit visit = open.back();
            open.pop_back();
            if (visit.above) {
                while (undo_.size() > *visit.above) {
                    const auto [id, before] = undo_.back();
                    current_[id.index] = before;
                    undo_.pop_back();
                }
                continue;
            }
            open.push_back({.block = visit.block, .above = undo_.size()});
            enter(visit.block.index);
            for (const BlockId child : dominators.children(visit.block) | std::views::reverse) {
                open.push_back({.block = child});
            }
        }
    }

    void enter(std::uint32_t block) {
        for (const std::uint32_t version : meeting_[block]) {
            set_current(std::get<LocalId>(holders_[version].of), version);
        }
        const flow::Block& from = graph_.get().blocks[block];
        Point point{.block = block, .at = 1};
        for (const Instruction& instruction : from.instructions) {
            use(flow::detail::mentions_of(instruction).read, point);
            if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
                gather(*call);
            }
            make(instruction, point);
            if (const std::optional<Change> change = change_of(instruction)) {
                apply(*change, point, std::holds_alternative<flow::Store>(instruction.data));
            }
            store(instruction, point);
            ++point.at;
        }
        use(flow::detail::mentions_of(graph_.get(), from.terminator).read, point);
        if (const std::optional<std::uint32_t> version = current_[caller_.index];
            version && is_exit(from)) {
            used_.emplace_back(*version, point);
        }
        for (const BlockId next : edges_.get().successors[block]) {
            for (const std::uint32_t version : meeting_[next.index]) {
                pass(current_[std::get<LocalId>(holders_[version].of).index], version, point);
            }
        }
    }

    void use(std::span<const TempId> temps, Point point) {
        for (const TempId temp : temps) {
            if (const std::optional<std::uint32_t> holder = of_temp_[temp.index]) {
                used_.emplace_back(*holder, point);
            }
        }
    }

    // The version goes into the other, once that is used itself.
    void pass(std::optional<std::uint32_t> from, std::uint32_t into, Point point) {
        if (from) {
            link(into, *from);
            passed_.emplace_back(into, Passed{.from = *from, .point = point});
        }
    }

    // The holder has the views of the other too.
    void link(std::uint32_t holder, std::uint32_t from) { linked_.emplace_back(holder, from); }

    // The holder of what is read. A read of any part of a binding uses the version that it has. The
    // uses of a temporary, and of a local that passes a value on, are noted already.
    [[nodiscard]] std::optional<std::uint32_t> read_from(const flow::Root& root, Point point) {
        if (const auto* temp = std::get_if<TempId>(&root)) {
            return of_temp_[temp->index];
        }
        const LocalId id = std::get<LocalId>(root);
        const std::optional<std::uint32_t> version = current_[id.index];
        if (version && !is_passing(local(id).kind)) {
            used_.emplace_back(*version, point);
        }
        return version;
    }

    // The holder of the temporary that the instruction makes, where that holds views or is borrowed
    // of what a view leads to.
    void make(const Instruction& instruction, Point point) {
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            const std::optional<std::uint32_t> from = read_from(read->place.root, point);
            make(read->result, point, from);
            if (is_borrowed_of_view(read->result)) {
                const std::uint32_t holder = add(read->result, point);
                holders_[holder].shared = read->access == flow::Access::borrow_read;
                if (from) {
                    link(holder, *from);
                }
            }
        } else if (const auto* range = std::get_if<flow::Subview>(&instruction.data)) {
            make(range->result, point, of_temp_[range->base.index]);
        } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            if (call->result && call->origin) {
                const TempId origin = call->arguments[*call->origin].value;
                make(*call->result, point, of_temp_[origin.index]);
                // It is borrowed from the argument as the call leaves that.
                if (const std::optional<std::uint32_t> holder = of_temp_[call->result->index]) {
                    holders_[*holder].stored = stored_in(origin);
                }
            }
        } else if (const auto* made = std::get_if<flow::Aggregate>(&instruction.data);
                   made != nullptr && holds_views(made->result)) {
            const std::uint32_t holder = add(made->result, point);
            for (const flow::Part& part : made->parts) {
                if (const std::optional<std::uint32_t> from = of_temp_[part.value.index]) {
                    link(holder, *from);
                }
            }
        }
    }

    void make(TempId result, Point point, std::optional<std::uint32_t> from) {
        if (!holds_views(result)) {
            return;
        }
        const std::uint32_t holder = add(result, point);
        const Source source = roots_.get().source(result);
        holders_[holder].formed = source.formed;
        if (!from && source.through) {
            from = of_temp_[source.through->index];
        }
        if (from && (source.carried || source.through)) {
            link(holder, *from);
        }
    }

    std::uint32_t add(TempId temp, Point point) {
        const std::uint32_t holder = add(flow::Root{temp});
        defined_.emplace_back(holder, point);
        of_temp_[temp.index] = holder;
        return holder;
    }

    void apply(const Change& change, Point point, bool replaces) {
        const std::optional<std::uint32_t> value =
            change.value ? of_temp_[change.value->index] : std::nullopt;
        const std::optional<std::uint32_t> before = current_[change.local.index];
        const bool passing = is_passing(local(change.local).kind);
        const std::uint32_t into = passing && before ? *before : add(flow::Root{change.local});
        if (value) {
            link(into, *value);
        }
        if (passing) {
            return;
        }
        if (value && replaces &&
            roots_.get().kind_of(local(change.local).type) == TypeKind::view_mut) {
            replaced_.push_back({.version = into, .value = *value});
        }
        defined_.emplace_back(into, point);
        set_current(change.local, into);
    }

    // ----- What a ViewMut binding is replaced by -----

    // Of the value and all that it comes from up to the bindings, those that hold the root because
    // it is formed there or on the way. What a match or a catch gives has all its edges only after
    // the walk.
    [[nodiscard]] std::vector<std::uint32_t> made_through(RootId root, std::uint32_t value) const {
        std::map<std::uint32_t, std::vector<std::uint32_t>> into{{value, {}}};
        std::vector<std::uint32_t> waiting{value};
        std::vector<std::uint32_t> made;
        std::set<std::uint32_t> known;
        while (!waiting.empty()) {
            const std::uint32_t at = waiting.back();
            waiting.pop_back();
            if (std::ranges::contains(roots_.get().holds(holders_[at].formed), root, &Hold::root)) {
                made.push_back(at);
                known.insert(at);
            }
            for (const std::uint32_t from : from_[at]) {
                if (holders_[from].binding) {
                    continue;
                }
                const auto [found, added] = into.try_emplace(from);
                found->second.push_back(at);
                if (added) {
                    waiting.push_back(from);
                }
            }
        }
        for (std::size_t at = 0; at < made.size(); ++at) {
            for (const std::uint32_t next : into.at(made[at])) {
                if (known.insert(next).second) {
                    made.push_back(next);
                }
            }
        }
        return made;
    }

    // Gives the new version copies of these that do not hold the binding. They themselves still do,
    // as operands up to the store. Each value is assigned once, so all copies together are linear.
    void release(const Replaced& replaced) {
        const RootId binding = Roots::storage(std::get<LocalId>(holders_[replaced.version].of));
        std::map<std::uint32_t, std::uint32_t> copies;
        for (const std::uint32_t at : made_through(binding, replaced.value)) {
            copies.emplace(at, static_cast<std::uint32_t>(holders_.size()));
            // It is never used or made by itself.
            Holder copy = holders_[at];
            copy.released = binding;
            holders_.push_back(copy);
            from_.add_copy_of(at);
        }
        const auto to_copy = [&copies](std::uint32_t& from) {
            const auto copy = copies.find(from);
            from = copy != copies.end() ? copy->second : from;
        };
        for (const std::uint32_t copy : copies | std::views::values) {
            std::ranges::for_each(from_[copy], to_copy);
        }
        std::ranges::for_each(from_[replaced.version], to_copy);
    }

    // ----- What is stored through a ViewMut -----

    // A holder of what both have.
    std::uint32_t join(std::uint32_t one, std::uint32_t other) {
        const std::uint32_t both = add(holders_[one].of);
        holders_[both].binding = false;
        holders_[both].shared = false;
        holders_[both].exclusive = false;
        link(both, one);
        link(both, other);
        return both;
    }

    std::optional<std::uint32_t> join(std::optional<std::uint32_t> one,
                                      std::optional<std::uint32_t> other) {
        if (one && other) {
            return join(*one, *other);
        }
        return one ? one : other;
    }

    // What the callee may make of the argument: a View of what it holds or lends, or a ViewMut.
    std::uint32_t give(TempId argument, bool exclusive) {
        const std::uint32_t given = add(flow::Root{argument});
        holders_[given].shared = !exclusive;
        holders_[given].exclusive = exclusive;
        holders_[given].formed = roots_.get().storing(argument).formed;
        if (const std::optional<std::uint32_t> own = of_temp_[argument.index]) {
            link(given, *own);
        }
        of_stored_.emplace_back(argument, given);
        return given;
    }

    // Finds what the call may store in each of its arguments: all of the others. The targets that
    // can hold a ViewMut are apart, as what they have is exclusive.
    void gather(const flow::CallInstr& call) {
        in_target_.clear();
        for (const bool exclusive : {false, true}) {
            const auto is_target = [this, exclusive](const flow::Argument& argument) {
                const Storing storing = roots_.get().storing(argument.value);
                return storing.target && storing.exclusive == exclusive;
            };
            if (std::ranges::any_of(call.arguments, is_target)) {
                gather(call.arguments, exclusive, is_target);
            }
        }
    }

    void gather(std::span<const flow::Argument> arguments, bool exclusive, const auto& is_target) {
        std::vector<std::optional<std::uint32_t>> given;
        for (const flow::Argument& argument : arguments) {
            const Storing storing = roots_.get().storing(argument.value);
            given.push_back(storing.source
                                ? std::optional{give(argument.value, exclusive && storing.edits)}
                                : std::nullopt);
        }
        std::vector<std::optional<std::uint32_t>> after(given.size() + 1);
        for (std::size_t at = given.size(); at-- > 0;) {
            after[at] = join(given[at], after[at + 1]);
        }
        std::optional<std::uint32_t> before;
        for (std::size_t at = 0; at < given.size(); ++at) {
            if (is_target(arguments[at])) {
                if (const std::optional<std::uint32_t> others = join(before, after[at + 1])) {
                    in_target_.emplace_back(arguments[at].value, *others);
                }
            }
            before = join(before, given[at]);
        }
    }

    // What the call that is walked may store in the argument.
    [[nodiscard]] std::optional<std::uint32_t> stored_in(TempId argument) const {
        const auto found =
            std::ranges::find(in_target_, argument, &std::pair<TempId, std::uint32_t>::first);
        return found == in_target_.end() ? std::nullopt : std::optional{found->second};
    }

    // Each binding has the value beside what it has already, and so has the caller. All that one
    // instruction stores makes one version of each.
    void store(const Instruction& instruction, Point point) {
        const std::vector<Stored> stores = stores_of(instruction);
        // Few instructions store, and even an empty map takes an allocation.
        if (stores.empty()) {
            return;
        }
        const bool called = std::holds_alternative<flow::CallInstr>(instruction.data);
        std::map<LocalId, std::uint32_t> values;
        for (const auto& [binding, temp] : stores) {
            const std::optional<std::uint32_t> own = of_temp_[temp.index];
            if (const auto value = called ? stored_in(temp) : own) {
                const auto [known, added] = values.try_emplace(binding, *value);
                if (!added) {
                    known->second = join(known->second, *value);
                }
            }
        }
        if (values.empty()) {
            return;
        }
        for (const auto [binding, value] : values) {
            const std::uint32_t into = add(flow::Root{binding});
            holders_[into].stored = value;
            defined_.emplace_back(into, point);
            pass(current_[binding.index], into, point);
            set_current(binding, into);
        }
        leave_to_caller(values, point);
    }

    // A holder between a value and the caller has the name of the binding for a report, and only
    // what is stored: the binding may view something else too.
    void leave_to_caller(const std::map<LocalId, std::uint32_t>& values, Point point) {
        const std::uint32_t left = add(flow::Root{caller_});
        for (const auto [binding, value] : values) {
            const std::uint32_t named = add(flow::Root{binding});
            holders_[named].stored = value;
            link(left, named);
        }
        defined_.emplace_back(left, point);
        pass(current_[caller_.index], left, point);
        set_current(caller_, left);
    }

    // A version is live up to where it goes into another one, if that is ever used.
    void keep_passed() {
        const Rows<Passed> passed_into{holders_.size(), passed_};
        std::vector<bool> used(holders_.size());
        for (const auto& [holder, point] : used_) {
            used[holder] = true;
        }
        std::vector<std::uint32_t> waiting;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            if (used[at]) {
                waiting.push_back(at);
            }
        }
        while (!waiting.empty()) {
            const std::uint32_t into = waiting.back();
            waiting.pop_back();
            for (const Passed& passed : passed_into[into]) {
                used_.emplace_back(passed.from, passed.point);
                if (!used[passed.from]) {
                    used[passed.from] = true;
                    waiting.push_back(passed.from);
                }
            }
        }
        uses_ = {holders_.size(), used_};
        for (std::size_t at = 0; at < uses_.size(); ++at) {
            std::ranges::sort(uses_[at], {}, order_of);
        }
        defs_ = {holders_.size(), defined_};
    }

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Roots> roots_;
    std::reference_wrapper<const Edges> edges_;
    // Stands after the locals for what the caller has: all that was stored through a ViewMut. The
    // exit of the function is its use. A graph has one exit, or none where it never returns.
    LocalId caller_;
    std::vector<bool> followed_;  // by LocalId: it may hold views
    LocalTracks tracks_;
    Rows<BlockId> changed_;  // by LocalId: where it is given a view
    std::vector<Holder> holders_;
    std::vector<Replaced> replaced_;
    // By holder, as they are found: what goes into it, where it is used and made, and whose views
    // it has.
    std::vector<std::pair<std::uint32_t, Passed>> passed_;
    Points used_;
    Points defined_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> linked_;
    Rows<std::uint32_t> from_;  // of linked_, once the walk is done
    Rows<Point> uses_;
    Rows<Point> defs_;
    std::vector<CompactOptional<std::uint32_t>> of_temp_;  // by TempId
    // By argument: what it gives to be stored, and of the call that is walked what is stored in it.
    std::vector<std::pair<TempId, std::uint32_t>> of_stored_;
    std::vector<std::pair<TempId, std::uint32_t>> in_target_;
    std::vector<std::optional<std::uint32_t>> current_;  // by LocalId: its holder at the walk
    std::vector<std::optional<std::uint32_t>> given_;    // by LocalId: that of a parameter first
    std::vector<std::pair<LocalId, std::optional<std::uint32_t>>> undo_;
    std::vector<std::vector<std::uint32_t>> meeting_;  // by BlockId: the versions that start it
};

// ----- The order of a spread -----

// What holders have to spread goes along edges, a batch of bits at a time. Taken in this order,
// each holder before those that it leads to, cycles apart, what comes to a holder has mostly
// gathered there before it goes on. Were the last to wait taken first, each bit of a batch would go
// round a cycle on its own.
class SpreadOrder {
public:
    // Of no holder, until one of holders is assigned.
    SpreadOrder() = default;

    // Of the holders that a walk from the roots reaches, a root being one that root() takes.
    // next(holder, visit) calls visit with each holder that the holder leads to.
    SpreadOrder(std::size_t count, const auto& root, const auto& next) : rank_(count) {
        std::vector<bool> seen(count);
        // A holder that is waiting, and whether what it leads to is done.
        std::vector<std::pair<std::uint32_t, bool>> walk;
        const auto visit = [&seen, &walk](std::uint32_t holder) {
            if (!seen[holder]) {
                walk.emplace_back(holder, false);
            }
        };
        for (std::uint32_t at = 0; at < count; ++at) {
            if (!root(at)) {
                continue;
            }
            visit(at);
            while (!walk.empty()) {
                const auto [holder, done] = walk.back();
                walk.pop_back();
                if (done) {
                    order_.push_back(holder);
                } else if (!seen[holder]) {
                    seen[holder] = true;
                    walk.emplace_back(holder, true);
                    next(holder, visit);
                }
            }
        }
        std::ranges::reverse(order_);
        for (std::uint32_t rank = 0; rank < order_.size(); ++rank) {
            rank_[order_[rank]] = rank;
        }
    }

    // Adds a holder that the walk reached, which does not wait already.
    void push(std::uint32_t holder) { waiting_.push(rank_[holder]); }

    [[nodiscard]] bool empty() const noexcept { return waiting_.empty(); }

    // Takes the first of those that wait.
    [[nodiscard]] std::uint32_t pop() {
        const std::uint32_t holder = order_[waiting_.top()];
        waiting_.pop();
        return holder;
    }

private:
    std::vector<std::uint32_t> order_;  // the holders, by rank
    std::vector<std::uint32_t> rank_;   // by holder: its place in order_
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> waiting_;
};

// ----- What each holder has a view of -----

// One bit for each holder of a batch, and which of them have it through exclusive views alone.
struct Bits {
    std::uint64_t all{};
    std::uint64_t exclusive{};

    [[nodiscard]] friend constexpr Bits without(Bits bits, Bits known) noexcept {
        return {.all = bits.all & ~known.all, .exclusive = bits.exclusive & ~known.exclusive};
    }

    friend constexpr void add(Bits& bits, Bits more) noexcept {
        bits.all |= more.all;
        bits.exclusive |= more.exclusive;
    }

    friend bool operator==(const Bits&, const Bits&) = default;
};

// The holders of a batch that have what a holder has: through a binding, itself included, or not.
struct Reach {
    Bits named;
    Bits plain;
    std::uint64_t direct{};  // on a way with no store through a ViewMut

    friend bool operator==(const Reach&, const Reach&) = default;
};

class Matching {
public:
    Matching(const HolderGraph& nodes, std::span<const CompactOptional<std::uint32_t>> of_temp,
             const Roots& roots, const Edges& edges, std::span<const Access> accesses,
             std::optional<PathId> overlapping)
        : nodes_{nodes}, holders_{nodes.holders}, of_temp_{of_temp}, roots_{roots},
          accesses_{accesses}, overlapping_{overlapping}, leads_(holders_.size()),
          reach_(holders_.size()), slot_(holders_.size()), held_(roots.count()),
          owned_(roots.count()), first_(edges.successors.size() + 1), found_(accesses.size()),
          liveness_{edges} {
        note_accesses(lead());
        // Back from a holder to those whose views it has: of the views that it holds, only those
        // of one that leads somewhere, and always what is stored.
        order_ = SpreadOrder{
            holders_.size(), [this](std::uint32_t at) { return leads_[at] != Lead::none; },
            [this](std::uint32_t at, const auto& visit) {
                for (const std::uint32_t from : nodes_.get().from[at]) {
                    if (leads_[from] != Lead::none) {
                        visit(from);
                    }
                }
                if (const std::optional<std::uint32_t> stored = holders_[at].stored) {
                    visit(*stored);
                }
            }};
    }

    [[nodiscard]] std::vector<LiveView> run() {
        for (const std::span<const std::uint32_t> batch :
             candidates() | std::views::chunk(kBatch)) {
            match(batch);
        }
        std::vector<LiveView> live;
        live.reserve(static_cast<std::size_t>(
            std::ranges::count_if(found_, &CompactOptional<std::uint32_t>::has_value)));
        for (std::size_t at = 0; at < found_.size(); ++at) {
            if (const CompactOptional<std::uint32_t> holder = found_[at]) {
                live.push_back({.access = static_cast<std::uint32_t>(at), .holder = *holder});
            }
        }
        return live;
    }

private:
    // Whether a holder has a view of an accessed root, and whether through a binding.
    enum class Lead : std::uint8_t { none, plain, named };

    // What a batch does at one point.
    struct Event {
        Point point;
        std::uint64_t uses{};
        std::uint64_t defs{};
    };

    // ----- What is worth looking at -----

    [[nodiscard]] bool counts(const Hold& hold) const {
        return !overlapping_ || !roots_.get().paths().disjoint(hold.path, *overlapping_);
    }

    // By root: whether an access of it may be blocked. Finds what each holder leads to on the way.
    [[nodiscard]] std::vector<bool> lead() {
        std::vector<bool> changed(held_.size());
        std::vector<bool> read(held_.size());
        for (const Access& access : accesses_) {
            (access.kind == AccessKind::read ? read : changed)[access.root.index] = true;
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> leading;
        std::vector<std::uint32_t> waiting;
        std::vector<bool> viewed(held_.size());
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            for (const std::uint32_t from : nodes_.get().from[at]) {
                leading.emplace_back(from, at);
            }
            if (const std::optional<std::uint32_t> stored = holders_[at].stored) {
                leading.emplace_back(*stored, at);
            }
            for (const Hold& hold : roots_.get().holds(holders_[at].formed)) {
                if (keeps(holders_[at], hold) && counts(hold) &&
                    (changed[hold.root.index] ||
                     (holders_[at].exclusive && read[hold.root.index]))) {
                    viewed[hold.root.index] = true;
                    raise(at, Lead::plain, waiting);
                }
            }
        }
        const Rows<std::uint32_t> into{holders_.size(), leading};
        while (!waiting.empty()) {
            const std::uint32_t at = waiting.back();
            waiting.pop_back();
            for (const std::uint32_t next : into[at]) {
                raise(next, leads_[at], waiting);
            }
        }
        return viewed;
    }

    void raise(std::uint32_t at, Lead lead, std::vector<std::uint32_t>& waiting) {
        const Lead raised = holders_[at].binding ? Lead::named : lead;
        if (leads_[at] < raised) {
            leads_[at] = raised;
            waiting.push_back(at);
        }
    }

    void note_accesses(const std::vector<bool>& viewed) {
        for (std::size_t at = 0; at < accesses_.size(); ++at) {
            if (viewed[accesses_[at].root.index]) {
                wanted_.push_back(at);
                ++first_[accesses_[at].point.block + 1];
            }
        }
        for (std::size_t block = 1; block < first_.size(); ++block) {
            first_[block] += first_[block - 1];
        }
    }

    // The wanted accesses of the block, by their places among all.
    [[nodiscard]] std::span<const std::size_t> wanted_in(std::uint32_t block) const {
        return std::span{wanted_}.subspan(first_[block], first_[block + 1] - first_[block]);
    }

    // The bindings first, as their names are what a report gives. The value of a catch may view
    // what the catch binds with no other binding between, and is used after that ends.
    [[nodiscard]] std::vector<std::uint32_t> candidates() const {
        const bool ends = std::ranges::contains(accesses_, AccessKind::end, &Access::kind);
        std::vector<std::uint32_t> all;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            const bool unnamed = ends && leads_[at] == Lead::plain &&
                                 std::holds_alternative<LocalId>(holders_[at].of);
            if ((leads_[at] == Lead::named || unnamed) &&
                meets_access(track_in(nodes_.get(), at))) {
                all.push_back(at);
            }
        }
        std::ranges::stable_partition(all,
                                      [this](std::uint32_t at) { return holders_[at].binding; });
        return all;
    }

    // Whether an access may come between where it is made and its last use. Most temporaries are
    // made and used in one block, with nothing between.
    [[nodiscard]] bool meets_access(Track track) const {
        if (track.uses.empty()) {
            return false;
        }
        if (track.defs.size() != 1) {
            return true;
        }
        const Point def = track.defs.front();
        const auto after = [def](Point use) { return use.block == def.block && use.at > def.at; };
        if (!std::ranges::all_of(track.uses, after)) {
            return true;
        }
        const std::uint32_t last = std::ranges::max(track.uses | std::views::transform(&Point::at));
        const std::span<const std::size_t> wanted = wanted_in(def.block);
        const auto next = std::ranges::upper_bound(wanted, def.at, {}, [this](std::size_t at) {
            return in_track(accesses_[at].point).at;
        });
        return next != wanted.end() && in_track(accesses_[*next].point).at <= last;
    }

    // ----- One batch -----

    void match(std::span<const std::uint32_t> batch) {
        liveness_.run(batch | std::views::transform([this](std::uint32_t holder) {
                          return track_in(nodes_.get(), holder);
                      }) |
                      std::ranges::to<std::vector>());
        find_roots(batch);
        const std::vector<Event> events = events_of(batch);
        for (const std::uint32_t block : liveness_.touched()) {
            if (!wanted_in(block).empty()) {
                const auto here = std::ranges::equal_range(
                    events, block, {}, [](const Event& event) { return event.point.block; });
                match(block, {here.begin(), here.end()}, batch);
            }
        }
        for (const RootId root : rooted_) {
            held_[root.index] = {};
            owned_[root.index] = 0;
        }
        rooted_.clear();
    }

    void find_roots(std::span<const std::uint32_t> batch) {
        std::vector<std::uint32_t> reached;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const Reach itself{
                .named = {}, .plain = {.all = bit(at), .exclusive = bit(at)}, .direct = bit(at)};
            reach(batch[at], itself, reached);
        }
        while (!order_.empty()) {
            const std::uint32_t holder = order_.pop();
            Reach spread = take_fresh(holder);
            for (const std::uint32_t from : nodes_.get().from[holder]) {
                if (leads_[from] != Lead::none) {
                    reach(from, spread, reached);
                }
            }
            if (const std::optional<std::uint32_t> stored = holders_[holder].stored) {
                spread.direct = 0;
                reach(*stored, spread, reached);
            }
        }
        for (const std::uint32_t holder : reached) {
            gather_roots(holder);
        }
    }

    // Gives each root that is formed in the holder what reached it.
    void gather_roots(std::uint32_t holder) {
        const auto [named, plain, direct] = std::exchange(reach_[holder], {});
        for (const Hold& hold : roots_.get().holds(holders_[holder].formed)) {
            if (!keeps(holders_[holder], hold) || !counts(hold)) {
                continue;
            }
            // A view of what ends with the function is refused where it is stored.
            const bool refused = !hold.reborrowed && !roots_.get().is_lent(hold.root);
            const std::uint64_t kept = refused ? direct : ~std::uint64_t{0};
            add(held_[hold.root.index],
                {.all = named.all & kept,
                 .exclusive = holders_[holder].exclusive ? named.exclusive & kept : 0});
            owned_[hold.root.index] |= hold.reborrowed ? 0 : direct;
            rooted_.push_back(hold.root);
        }
    }

    // Gives the holder what reaches it. What is new to it waits to be spread.
    void reach(std::uint32_t holder, Reach more, std::vector<std::uint32_t>& reached) {
        if (holders_[holder].binding) {
            add(more.named, std::exchange(more.plain, {}));
        }
        if (holders_[holder].shared) {
            more.named.exclusive = 0;
            more.plain.exclusive = 0;
        }
        Reach& known = reach_[holder];
        const Reach added{.named = without(more.named, known.named),
                          .plain = without(more.plain, known.plain),
                          .direct = more.direct & ~known.direct};
        if (added == Reach{}) {
            return;
        }
        if (known == Reach{}) {
            reached.push_back(holder);
        }
        add_reach(known, added);
        if (slot_[holder] == 0) {
            order_.push(holder);
            wait(holder);
        }
        add_reach(fresh_[slot_[holder] - 1], added);
    }

    static constexpr void add_reach(Reach& to, const Reach& more) noexcept {
        add(to.named, more.named);
        add(to.plain, more.plain);
        to.direct |= more.direct;
    }

    // Gives the holder a place in fresh_, which holds nothing yet.
    void wait(std::uint32_t holder) {
        if (free_.empty()) {
            fresh_.emplace_back();
            slot_[holder] = static_cast<std::uint32_t>(fresh_.size());
        } else {
            slot_[holder] = free_.back();
            free_.pop_back();
        }
    }

    // What waits to be spread from the holder, which waits no more.
    [[nodiscard]] Reach take_fresh(std::uint32_t holder) {
        const std::uint32_t slot = std::exchange(slot_[holder], 0);
        free_.push_back(slot);
        return std::exchange(fresh_[slot - 1], {});
    }

    // In order, and one for each point.
    [[nodiscard]] std::vector<Event> events_of(std::span<const std::uint32_t> batch) const {
        std::vector<Event> events;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const Track track = track_in(nodes_.get(), batch[at]);
            for (const Point use : track.uses) {
                events.push_back({.point = use, .uses = bit(at)});
            }
            for (const Point def : track.defs) {
                events.push_back({.point = def, .defs = bit(at)});
            }
        }
        std::ranges::sort(events, {}, [](const Event& event) { return order_of(event.point); });
        std::vector<Event> joined;
        for (const Event& event : events) {
            if (joined.empty() || joined.back().point != event.point) {
                joined.push_back(event);
            } else {
                joined.back().uses |= event.uses;
                joined.back().defs |= event.defs;
            }
        }
        return joined;
    }

    // From the end of the block to its start. What an instruction uses is live at its access, and
    // what it makes is not.
    void match(std::uint32_t block, std::span<const Event> events,
               std::span<const std::uint32_t> batch) {
        std::uint64_t live = liveness_.leaving(block);
        for (const std::size_t at : wanted_in(block) | std::views::reverse) {
            const Access& access = accesses_[at];
            const std::uint32_t place = in_track(access.point).at;
            while (!events.empty() && events.back().point.at > place) {
                live = (live & ~events.back().defs) | events.back().uses;
                events = events.first(events.size() - 1);
            }
            std::uint64_t here = live;
            if (!events.empty() && events.back().point.at == place) {
                here = (live & ~events.back().defs) | events.back().uses;
            }
            block_access(at, here & holding(access), batch);
        }
    }

    // The holders of the batch that block an access of its kind where they are live.
    [[nodiscard]] std::uint64_t holding(const Access& access) const {
        switch (access.kind) {
            case AccessKind::edit:
            case AccessKind::take:
                return held_[access.root.index].all;
            case AccessKind::read:
                return held_[access.root.index].exclusive;
            case AccessKind::end:
                return owned_[access.root.index];
        }
        std::unreachable();
    }

    // The first of the holders that are live there, less the operand that makes the access.
    void block_access(std::size_t at, std::uint64_t live, std::span<const std::uint32_t> batch) {
        const std::optional<TempId> by = accesses_[at].by;
        const std::optional<std::uint32_t> self = by ? of_temp_[by->index] : std::nullopt;
        while (live != 0 && !found_[at]) {
            const std::uint32_t holder = batch[static_cast<std::size_t>(std::countr_zero(live))];
            if (holder != self) {
                found_[at] = holder;
            }
            live &= live - 1;
        }
    }

    std::reference_wrapper<const HolderGraph> nodes_;
    std::span<const Holder> holders_;
    std::span<const CompactOptional<std::uint32_t>> of_temp_;
    std::reference_wrapper<const Roots> roots_;
    std::span<const Access> accesses_;
    std::optional<PathId> overlapping_;
    std::vector<Lead> leads_;   // by holder
    std::vector<Reach> reach_;  // by holder
    // What is not spread yet, of the holders that wait: few of them at a time, so each takes a
    // place while it does. By holder: that place and one, or 0.
    std::vector<std::uint32_t> slot_;
    std::vector<Reach> fresh_;
    std::vector<std::uint32_t> free_;  // the places that none has, each and one
    std::vector<Bits> held_;           // by RootId: the holders of the batch
    // By RootId: the same, named or not, where the root owns what is viewed and no store through a
    // ViewMut is on the way.
    std::vector<std::uint64_t> owned_;
    std::vector<RootId> rooted_;                         // where held_ may not be empty
    std::vector<std::size_t> wanted_;                    // the accesses of a root with a view
    std::vector<std::size_t> first_;                     // by block, and one more: in wanted_
    std::vector<CompactOptional<std::uint32_t>> found_;  // by access
    SpreadOrder order_;  // made once it is known what leads somewhere
    Liveness liveness_;
};

// ----- Where a holder is used next -----

// From where the next use of a track is wanted.
struct Start {
    Point from;
    Track track;
};

// Whether they are the lists of one holder or local, or both empty.
[[nodiscard]] bool is_same(const Track& a, const Track& b) noexcept {
    return a.uses.data() == b.uses.data() && a.uses.size() == b.uses.size() &&
           a.defs.data() == b.defs.data() && a.defs.size() == b.defs.size();
}

// Walks forward from up to kBatch starts at a time, each of them up to the first use or new value
// on each way. The state is kept from batch to batch, as that of Liveness is.
class NextUses {
public:
    NextUses(const flow::Graph& graph, const Edges& edges)
        : graph_{graph}, edges_{edges}, blocks_(edges.successors.size()) {}

    // The first use in the source for each, as the point of its instruction. The starts of one
    // track are beside one another.
    [[nodiscard]] std::vector<std::optional<Point>> run(std::span<const Start> batch) {
        for (const std::uint32_t block : touched_) {
            blocks_[block] = {};
        }
        touched_.clear();
        const std::vector<Group> groups = groups_of(batch);
        for (const Group& group : groups) {
            for (const std::span<const Point> points : {group.track.uses, group.track.defs}) {
                for (const Point point : points) {
                    state_of(point.block).stops |= group.starts;
                }
            }
        }
        std::vector<Next> found;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const auto& [from, track] = batch[at];
            const std::optional<Point> use = first_use(track, from);
            if (use) {
                found.push_back({.use = *use, .starts = bit(at)});
            } else if (!has_def_after(track, from)) {
                leave(from.block, bit(at));
            }
        }
        while (!waiting_.empty()) {
            const std::uint32_t block = waiting_.back();
            waiting_.pop_back();
            leave(block, std::exchange(blocks_[block].fresh, 0));
        }
        for (const Group& group : groups) {
            note_entered(group, found);
        }
        return first_of(std::move(found), batch.size());
    }

private:
    struct State {
        std::uint64_t entered{};
        std::uint64_t fresh{};  // of what entered and goes on, what is not spread yet
        std::uint64_t stops{};  // it is used or made there
        bool touched{};
    };

    struct Group {
        Track track;
        std::uint64_t starts{};
    };

    struct Next {
        Point use;
        std::uint64_t starts{};
    };

    [[nodiscard]] static std::vector<Group> groups_of(std::span<const Start> batch) {
        std::vector<Group> groups;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const Track track = batch[at].track;
            if (groups.empty() || !is_same(groups.back().track, track)) {
                groups.push_back({.track = track});
            }
            groups.back().starts |= bit(at);
        }
        return groups;
    }

    [[nodiscard]] State& state_of(std::uint32_t block) {
        State& state = blocks_[block];
        if (!state.touched) {
            state.touched = true;
            touched_.push_back(block);
        }
        return state;
    }

    void leave(std::uint32_t block, std::uint64_t starts) {
        for (const BlockId next : edges_.get().successors[block]) {
            State& state = state_of(next.index);
            const std::uint64_t added = starts & ~state.entered;
            state.entered |= added;
            const std::uint64_t onward = added & ~state.stops;
            if (onward != 0 && state.fresh == 0) {
                waiting_.push_back(next.index);
            }
            state.fresh |= onward;
        }
    }

    [[nodiscard]] static bool has_def_after(Track track, Point from) {
        const std::span<const Point> defs = in_block(track.defs, from.block);
        return !defs.empty() && defs.back().at > from.at;
    }

    // The next use in the block, with no new value before it.
    [[nodiscard]] static std::optional<Point> first_use(Track track, Point from) {
        const std::span<const Point> uses = in_block(track.uses, from.block);
        const std::span<const Point> defs = in_block(track.defs, from.block);
        const auto use = std::ranges::upper_bound(uses, from.at, {}, &Point::at);
        const auto def = std::ranges::upper_bound(defs, from.at, {}, &Point::at);
        if (use == uses.end() || (def != defs.end() && def->at < use->at)) {
            return std::nullopt;
        }
        return *use;
    }

    // The first use of each block that the starts of the group enter.
    void note_entered(const Group& group, std::vector<Next>& found) const {
        std::optional<std::uint32_t> last;
        for (const Point use : group.track.uses) {
            if (last == use.block) {
                continue;
            }
            last = use.block;
            const std::uint64_t entered = blocks_[use.block].entered & group.starts;
            if (entered == 0) {
                continue;
            }
            if (const std::optional<Point> first =
                    first_use(group.track, {.block = use.block, .at = 0})) {
                found.push_back({.use = *first, .starts = entered});
            }
        }
    }

    [[nodiscard]] std::vector<std::optional<Point>> first_of(std::vector<Next> found,
                                                             std::size_t count) const {
        for (Next& next : found) {
            --next.use.at;  // that of the instruction
        }
        std::ranges::sort(found, {},
                          [this](const Next& next) { return source_order(graph_, next.use); });
        std::vector<std::optional<Point>> first(count);
        std::uint64_t left = ~std::uint64_t{0};
        for (const Next& next : found) {
            std::uint64_t starts = next.starts & left;
            left &= ~starts;
            while (starts != 0) {
                first[static_cast<std::size_t>(std::countr_zero(starts))] = next.use;
                starts &= starts - 1;
            }
        }
        return first;
    }

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;  // by BlockId
    std::vector<std::uint32_t> touched_;
    std::vector<std::uint32_t> waiting_;
};

// ----- What is handed over to what lasts longer -----

// Spreads the owners along the edges between the holders, kBatch at a time. Each has one bit, in
// the order in which they begin.
class Spreading {
public:
    // With the holder of each handover.
    Spreading(const HolderGraph& nodes, const Roots& roots, std::span<const Handover> handovers,
              std::span<const std::optional<std::uint32_t>> handed)
        : holders_{nodes.holders}, roots_{roots}, handovers_{handovers}, known_(holders_.size()),
          fresh_(holders_.size()), found_(handovers.size()) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> leading;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            for (const std::uint32_t from : nodes.from[at]) {
                leading.emplace_back(from, at);
            }
        }
        into_ = {holders_.size(), leading};
        std::vector<std::pair<std::uint32_t, std::size_t>> taking;
        for (std::size_t at = 0; at < handovers.size(); ++at) {
            if (const std::optional<std::uint32_t> holder = handed[at]) {
                taking.emplace_back(*holder, at);
            }
        }
        handed_ = {holders_.size(), taking};
        order_ = SpreadOrder{holders_.size(), [](std::uint32_t) { return true; },
                             [this](std::uint32_t at, const auto& visit) {
                                 std::ranges::for_each(into_[at], visit);
                             }};
    }

    [[nodiscard]] std::vector<Outlived> run() {
        const std::vector<Formed> formed = formed_views();
        std::vector<Formed> batch;
        for (const auto views : formed | std::views::chunk_by([](const Formed& a, const Formed& b) {
                                    return a.owner == b.owner;
                                })) {
            if (owners_.size() == kBatch) {
                spread(batch);
                batch.clear();
            }
            owners_.push_back(views.front().owner);
            std::ranges::copy(views, std::back_inserter(batch));
        }
        spread(batch);
        std::vector<Outlived> outlived;
        for (std::size_t at = 0; at < found_.size(); ++at) {
            if (const std::optional<RootId> owner = found_[at]) {
                outlived.push_back({.handover = at, .owner = *owner});
            }
        }
        return outlived;
    }

private:
    // An owner, and a holder where a view of it is formed.
    struct Formed {
        RootId owner;
        std::uint32_t holder{};
    };

    // Of the owners that end before something that is handed a value, in the order of their begins.
    [[nodiscard]] std::vector<Formed> formed_views() const {
        const bool lasting = std::ranges::any_of(
            handovers_, [](const Handover& handover) { return !handover.into; });
        std::vector<Formed> formed;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            for (const Hold& hold : roots_.get().holds(holders_[at].formed)) {
                // What a parameter or a binding views comes along the edges.
                const bool carried = roots_.get().root(hold.root).kind == RootKind::opaque;
                const bool ends = roots_.get().is_temporary(hold.root) ||
                                  (lasting && !roots_.get().is_lent(hold.root));
                if (ends && !carried && !hold.reborrowed) {
                    formed.push_back({.owner = hold.root, .holder = at});
                }
            }
        }
        std::ranges::sort(formed, {}, [this](const Formed& view) {
            return std::tuple{roots_.get().begins(view.owner), view.owner, view.holder};
        });
        return formed;
    }

    // The temporaries of the batch that end before the binding does.
    [[nodiscard]] std::uint64_t ending_before(LocalId binding) const {
        const auto begins = [this](RootId id) { return roots_.get().begins(id); };
        const auto later =
            std::ranges::upper_bound(owners_, begins(Roots::storage(binding)), {}, begins);
        const auto first = static_cast<std::size_t>(later - owners_.begin());
        return first == kBatch ? 0 : temporaries_ & (~std::uint64_t{0} << first);
    }

    void arrive(std::uint32_t holder, std::uint64_t owners) {
        // What is refused is not held.
        if (holders_[holder].binding) {
            owners &= ~ending_before(std::get<LocalId>(holders_[holder].of));
        }
        const std::uint64_t added = owners & ~known_[holder];
        if (added == 0) {
            return;
        }
        if (known_[holder] == 0) {
            reached_.push_back(holder);
        }
        if (fresh_[holder] == 0) {
            order_.push(holder);
        }
        known_[holder] |= added;
        fresh_[holder] |= added;
    }

    void spread(std::span<const Formed> batch) {
        temporaries_ = 0;
        for (std::size_t at = 0; at < owners_.size(); ++at) {
            temporaries_ |= roots_.get().is_temporary(owners_[at]) ? bit(at) : 0;
        }
        std::size_t owner = 0;
        for (const Formed& view : batch) {
            while (owners_[owner] != view.owner) {
                ++owner;
            }
            arrive(view.holder, bit(owner));
        }
        while (!order_.empty()) {
            const std::uint32_t holder = order_.pop();
            const std::uint64_t owners = std::exchange(fresh_[holder], 0);
            for (const std::uint32_t next : into_[holder]) {
                arrive(next, owners);
            }
        }
        for (const std::uint32_t holder : reached_) {
            hand_over(handed_[holder], std::exchange(known_[holder], 0));
        }
        reached_.clear();
        owners_.clear();
    }

    void hand_over(std::span<const std::size_t> handovers, std::uint64_t owners) {
        for (const std::size_t at : handovers) {
            const std::optional<LocalId> into = handovers_[at].into;
            const std::uint64_t ended = into ? owners & ending_before(*into) : owners;
            if (ended != 0 && !found_[at]) {
                found_[at] = owners_[static_cast<std::size_t>(std::countr_zero(ended))];
            }
        }
    }

    std::span<const Holder> holders_;
    std::reference_wrapper<const Roots> roots_;
    std::span<const Handover> handovers_;
    Rows<std::uint32_t> into_;                  // by holder: those that hold what it does
    Rows<std::size_t> handed_;                  // by holder: where its value is handed over
    std::vector<std::uint64_t> known_;          // by holder: the owners of the batch
    std::vector<std::uint64_t> fresh_;          // by holder: what is not spread yet
    std::vector<std::optional<RootId>> found_;  // by handover
    std::vector<std::uint32_t> reached_;
    SpreadOrder order_;           // made once the edges are
    std::vector<RootId> owners_;  // of the batch, in the order of their begins
    std::uint64_t temporaries_{};
};

}  // namespace

// ----- The holders of a graph -----

Holders::Holders(const flow::Graph& graph, const Roots& roots, const Edges& edges)
    : graph_{graph}, roots_{roots}, edges_{edges} {
    Maker maker{graph, roots, edges};
    nodes_ = maker.take_nodes();
    of_temp_ = maker.take_temps();
    of_stored_ = maker.take_stored();
    tracks_ = maker.take_tracks();
    given_ = maker.take_given();
}

std::optional<std::uint32_t> Holders::holder_of(const Handover& handover) const {
    if (!handover.stored) {
        return of_temp_[handover.value.index];
    }
    const auto found = std::ranges::lower_bound(of_stored_, handover.value, {},
                                                &std::pair<TempId, std::uint32_t>::first);
    return found == of_stored_.end() || found->first != handover.value
               ? std::nullopt
               : std::optional{found->second};
}

std::vector<LiveView> Holders::live_at(std::span<const Access> accesses,
                                       std::optional<PathId> overlapping) const {
    if (nodes_.holders.empty() || accesses.empty()) {
        return {};
    }
    return Matching{nodes_, of_temp_, roots_, edges_, accesses, overlapping}.run();
}

std::vector<Span> Holders::next_uses(std::span<const Access> accesses,
                                     std::span<const LiveView> live) const {
    std::vector<Span> uses(live.size());
    // Those of one track are walked together: all the versions of a local have that of the local.
    const auto track = [this, live](std::size_t at) {
        const std::uint32_t holder = live[at].holder;
        const auto* local = std::get_if<LocalId>(&nodes_.holders[holder].of);
        return local != nullptr ? std::pair{false, local->index} : std::pair{true, holder};
    };
    std::vector<std::size_t> sorted{std::from_range, std::views::iota(std::size_t{0}, live.size())};
    std::ranges::stable_sort(sorted, {}, track);
    NextUses next{graph_, edges_};
    for (const std::span<const std::size_t> batch : sorted | std::views::chunk(kBatch)) {
        const std::vector<std::optional<Point>> found =
            next.run(batch | std::views::transform([&](std::size_t at) {
                         return Start{.from = in_track(accesses[live[at].access].point),
                                      .track = track_of(live[at].holder)};
                     }) |
                     std::ranges::to<std::vector>());
        for (const auto [at, use] : std::views::zip(batch, found)) {
            uses[at] = use ? span_at(graph_, *use) : accesses[live[at].access].span;
        }
    }
    return uses;
}

std::vector<Outlived> Holders::outlived(std::span<const Handover> handovers) const {
    if (nodes_.holders.empty() || handovers.empty()) {
        return {};
    }
    const std::vector<std::optional<std::uint32_t>> handed =
        handovers |
        std::views::transform([this](const Handover& handover) { return holder_of(handover); }) |
        std::ranges::to<std::vector>();
    return Spreading{nodes_, roots_, handovers, handed}.run();
}

// Each holder is given the first of the parameters that reaches it, so it is passed once.
std::vector<Borrowed> Holders::borrowed_from(std::span<const LocalId> parameters,
                                             std::span<const Handover> handovers) const {
    if (parameters.empty() || std::ranges::none_of(handovers, &Handover::returned)) {
        return {};
    }
    const std::size_t count = nodes_.holders.size();
    std::vector<std::pair<std::uint32_t, std::uint32_t>> leading;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> forming;  // by the parameter lent from
    for (std::uint32_t at = 0; at < count; ++at) {
        for (const std::uint32_t from : nodes_.from[at]) {
            leading.emplace_back(from, at);
        }
        for (const Hold& hold : roots_.get().holds(nodes_.holders[at].formed)) {
            if (roots_.get().is_lent(hold.root)) {
                forming.emplace_back(roots_.get().root(hold.root).index, at);
            }
        }
    }
    const Rows<std::uint32_t> into{count, leading};
    const Rows<std::uint32_t> formed{graph_.get().locals.size(), forming};
    std::vector<std::optional<LocalId>> first(count);
    std::vector<std::uint32_t> waiting;
    for (const LocalId parameter : parameters) {
        const auto arrive = [&](std::uint32_t holder) {
            if (!first[holder]) {
                first[holder] = parameter;
                waiting.push_back(holder);
            }
        };
        std::ranges::for_each(formed[parameter.index], arrive);
        if (const std::optional<std::uint32_t> given = given_[parameter.index]) {
            arrive(*given);
        }
        while (!waiting.empty()) {
            const std::uint32_t holder = waiting.back();
            waiting.pop_back();
            std::ranges::for_each(into[holder], arrive);
        }
    }
    std::vector<Borrowed> borrowed;
    for (std::size_t at = 0; at < handovers.size(); ++at) {
        const std::optional<std::uint32_t> holder =
            handovers[at].returned ? holder_of(handovers[at]) : std::nullopt;
        if (const std::optional<LocalId> from = holder ? first[*holder] : std::nullopt) {
            borrowed.push_back({.handover = at, .parameter = *from});
        }
    }
    return borrowed;
}

std::optional<Span> Holders::formed_at(const Handover& handover, RootId owner) const {
    std::vector<bool> passed(nodes_.holders.size());
    std::queue<std::uint32_t> waiting;
    const auto go_on = [&](std::uint32_t holder) {
        if (!passed[holder]) {
            passed[holder] = true;
            waiting.push(holder);
        }
    };
    if (const std::optional<std::uint32_t> holder = holder_of(handover)) {
        go_on(*holder);
    }
    while (!waiting.empty()) {
        const std::uint32_t index = waiting.front();
        const Holder& at = nodes_.holders[index];
        waiting.pop();
        const auto* temp = std::get_if<TempId>(&at.of);
        if (temp != nullptr &&
            std::ranges::contains(roots_.get().holds(at.formed), owner, &Hold::root)) {
            return graph_.get().temps[temp->index].span;
        }
        std::ranges::for_each(nodes_.from[index], go_on);
    }
    return std::nullopt;
}

Track Holders::track_of(std::uint32_t holder) const {
    const auto* local = std::get_if<LocalId>(&nodes_.holders[holder].of);
    return local != nullptr ? track_in(tracks_, *local) : track_in(nodes_, holder);
}

bool Holders::blocked_by(const Holder& holder, const Access& access, bool exclusive) const {
    if (access.kind == AccessKind::read && !(exclusive && holder.exclusive)) {
        return false;
    }
    const bool ends = access.kind == AccessKind::end;
    return std::ranges::any_of(
        roots_.get().holds(holder.formed), [&holder, &access, ends](const Hold& hold) {
            return keeps(holder, hold) && hold.root == access.root && (!ends || !hold.reborrowed);
        });
}

namespace {

// A way from a holder to one whose views it has.
struct Way {
    std::uint32_t at{};
    std::optional<LocalId> binding;  // the first on the way
    bool exclusive{true};
};

// The ways that are still to be followed, the nearest first. Each holder is entered once for each
// of whether a binding is on the way and whether all of it is exclusive.
class Ways {
public:
    // The holders must outlive it.
    explicit Ways(std::span<const Holder> holders)
        : holders_{holders}, passed_(2, std::vector(2, std::vector<bool>(holders.size()))) {}

    // Takes the way on to its holder.
    void go_on(Way way) {
        const Holder& to = holders_[way.at];
        if (to.binding && !way.binding) {
            way.binding = std::get<LocalId>(to.of);
        }
        way.exclusive = way.exclusive && !to.shared;
        std::vector<bool>& known = passed_[way.binding.has_value() ? 1 : 0][way.exclusive ? 1 : 0];
        if (!known[way.at]) {
            known[way.at] = true;
            waiting_.push(way);
        }
    }

    [[nodiscard]] bool empty() const noexcept { return waiting_.empty(); }

    [[nodiscard]] Way take() {
        const Way way = waiting_.front();
        waiting_.pop();
        return way;
    }

private:
    std::span<const Holder> holders_;
    std::vector<std::vector<std::vector<bool>>> passed_;
    std::queue<Way> waiting_;
};

}  // namespace

// The nearest view of the root that the holder has, through a binding.
Evidence Holders::evidence(const Access& access, std::uint32_t holder) const {
    Evidence evidence;
    const bool ends = access.kind == AccessKind::end;
    const std::optional<LocalId> holding =
        nodes_.holders[holder].binding ? std::optional{std::get<LocalId>(nodes_.holders[holder].of)}
                                       : std::nullopt;
    Ways ways{nodes_.holders};
    ways.go_on({.at = holder, .binding = std::nullopt});
    while (!ways.empty() && !evidence.formed) {
        const Way way = ways.take();
        const Holder& at = nodes_.holders[way.at];
        // What outlives an owner need not be named, and what it came through may have ended too.
        const std::optional<LocalId> name = ends ? holding : way.binding;
        if ((name || ends) && blocked_by(at, access, way.exclusive)) {
            evidence.name = name ? graph_.get().locals[name->index].name : std::string_view{};
            evidence.binding = name;
            evidence.formed = graph_.get().temps[std::get<TempId>(at.of).index].span;
        }
        // The holders whose views it has, where they block the end of an owner or another access.
        for (const std::uint32_t from : nodes_.from[way.at]) {
            ways.go_on({.at = from, .binding = way.binding, .exclusive = way.exclusive});
        }
        if (at.stored && !ends) {
            ways.go_on({.at = *at.stored, .binding = way.binding, .exclusive = way.exclusive});
        }
    }
    evidence.last = last_use(holder, access);
    evidence.on_later_pass = evidence.last && evidence.last->end <= access.span.begin;
    return evidence;
}

// The one that ends last in the source, of the uses that a way from the access leads to with no
// new value between. A binding is followed under its name, whatever versions of it meet. The exit
// of the function stands for what the caller does later, and has no place of its own.
std::optional<Span> Holders::last_use(std::uint32_t holder, const Access& access) const {
    const auto* temp = std::get_if<TempId>(&nodes_.holders[holder].of);
    const Track track = track_of(holder);
    const Point from = in_track(access.point);
    // An operand of the access itself, which the call has until it returns.
    std::optional<Span> last;
    if (temp != nullptr && std::ranges::contains(track.uses, from)) {
        last = graph_.get().temps[temp->index].span;
    }
    std::vector<bool> entered(edges_.get().successors.size());
    std::vector<Point> waiting{from};  // the uses after each are wanted
    while (!waiting.empty()) {
        const Point after = waiting.back();
        waiting.pop_back();
        const std::span<const Point> defs = in_block(track.defs, after.block);
        const auto def = std::ranges::upper_bound(defs, after.at, {}, &Point::at);
        const std::span<const Point> uses = in_block(track.uses, after.block);
        for (auto use = std::ranges::upper_bound(uses, after.at, {}, &Point::at);
             use != uses.end() && (def == defs.end() || use->at <= def->at); ++use) {
            if (is_exit(graph_.get().blocks[use->block])) {
                continue;
            }
            const Span at = span_at(graph_, {.block = use->block, .at = use->at - 1});
            if (!last || at.end > last->end) {
                last = at;
            }
        }
        if (def != defs.end()) {
            continue;
        }
        for (const BlockId next : edges_.get().successors[after.block]) {
            if (!entered[next.index]) {
                entered[next.index] = true;
                waiting.push_back({.block = next.index, .at = 0});
            }
        }
    }
    return last;
}

}  // namespace nex::analysis::ownership::detail
