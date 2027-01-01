#include "analysis/ownership/versions.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/liveness.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/syntax.hpp"
#include "support/compact_optional.hpp"
#include "support/rows.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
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
            // A lent binding is a view of what is matched, whatever its payload is.
            followed_[at] = local.kind == LocalKind::lent ||
                            (local.kind != LocalKind::counter && local.kind != LocalKind::result &&
                             roots.has_view(local.type));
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

    // Whether it holds no view, and an element of a view, or what one leads to, is lent by it. A
    // lent binding counts as such a view.
    [[nodiscard]] bool is_borrowed_of_view(TempId temp) const {
        const Source source = roots_.get().source(temp);
        return !holds_views(temp) && roots_.get().held(temp).lends != HoldSet{} &&
               (source.through.has_value() || source.of_lent);
    }

    // The lent binding that the instruction stores to, whole or in part. That writes through its
    // reference, so it is a use of the binding and gives it no new value.
    [[nodiscard]] std::optional<LocalId> written_through(const Instruction& instruction) const {
        const auto* store = std::get_if<flow::Store>(&instruction.data);
        const auto* id = store != nullptr ? std::get_if<LocalId>(&store->place.root) : nullptr;
        return id != nullptr && local(*id).kind == LocalKind::lent ? std::optional{*id}
                                                                   : std::nullopt;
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
        if (store == nullptr || written_through(instruction)) {
            return std::nullopt;
        }
        // Another local that may hold views has no field, so this replaces its value.
        const std::optional<LocalId> stored = followed(store->place.root);
        return stored ? std::optional{Change{.local = *stored, .value = store->value}}
                      : std::nullopt;
    }

    // The bindings of an Unpack that may hold views. Each is given what the source holds.
    [[nodiscard]] std::vector<LocalId> bound_by(const flow::Unpack& unpack) const {
        std::vector<LocalId> bound;
        for (const flow::Unpacked& part : unpack.parts) {
            if (part.binding && followed_[part.binding->index]) {
                bound.push_back(*part.binding);
            }
        }
        return bound;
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
            if (const std::optional<LocalId> written = written_through(instruction)) {
                noted.uses.emplace_back(written->index, point);
            }
            if (const std::optional<Change> change = change_of(instruction)) {
                noted.changed.emplace_back(change->local.index, BlockId{.index = block});
                noted.defs.emplace_back(change->local.index, point);
            }
            if (const auto* unpack = std::get_if<flow::Unpack>(&instruction.data)) {
                for (const LocalId bound : bound_by(*unpack)) {
                    noted.changed.emplace_back(bound.index, BlockId{.index = block});
                    noted.defs.emplace_back(bound.index, point);
                }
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
                    return (liveness.entering(block.index) & bit_of(at)) != 0;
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
            if (const std::optional<LocalId> written = written_through(instruction)) {
                read_from(*written, point);
            }
            if (const std::optional<Change> change = change_of(instruction)) {
                apply(*change, point, std::holds_alternative<flow::Store>(instruction.data));
            }
            store(instruction, point);
            if (const auto* unpack = std::get_if<flow::Unpack>(&instruction.data)) {
                apply(*unpack, point);
            }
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
    std::optional<std::uint32_t> read_from(const flow::Root& root, Point point) {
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
        if (change.value && local(change.local).kind == LocalKind::lent) {
            link(into, lend(*change.value, local(change.local).mode == AccessMode::edit));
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

    // What a lent binding has of what is matched: a View of what the loan of its payload is
    // borrowed of, or a ViewMut. It is apart from the loan, which as an operand is no view.
    std::uint32_t lend(TempId payload, bool exclusive) {
        const std::uint32_t lent = add(flow::Root{payload});
        holders_[lent].shared = !exclusive;
        holders_[lent].exclusive = exclusive;
        holders_[lent].formed = roots_.get().held(payload).lends;
        return lent;
    }

    // A binding has a version of its own, which has what the source holds.
    void apply(const flow::Unpack& unpack, Point point) {
        const std::optional<std::uint32_t> source = current_[unpack.source.index];
        for (const LocalId bound : bound_by(unpack)) {
            const std::uint32_t into = add(flow::Root{bound});
            if (source) {
                link(into, *source);
            }
            defined_.emplace_back(into, point);
            set_current(bound, into);
        }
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
            std::ranges::sort(uses_[at]);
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

}  // namespace

Versions versions_of(const flow::Graph& graph, const Roots& roots, const Edges& edges) {
    Maker maker{graph, roots, edges};
    return {.nodes = maker.take_nodes(),
            .of_temp = maker.take_temps(),
            .of_stored = maker.take_stored(),
            .tracks = maker.take_tracks(),
            .given = maker.take_given()};
}

}  // namespace nex::analysis::ownership::detail
