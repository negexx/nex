// Three steps. The scope ends of a statement are put into the order in which its values were made,
// which says what each of them drops, held or not. Then a forward analysis finds which of those
// values, and which of those that a store replaces, are held there: two bits for each value, 64
// values at a time and only over the blocks that a held value reaches. Last, what is empty is left
// out.
#include "analysis/ownership/cleanup.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/events.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/rows.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <queue>
#include <ranges>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership {
namespace {

using detail::Edges;
using detail::ValueEvent;
using flow::BlockId;
using flow::Graph;
using flow::Item;
using flow::LocalId;
using flow::LocalKind;
using flow::TempId;

// ----- The values -----

[[nodiscard]] constexpr bool is_owner(TypeKind kind) noexcept {
    return kind == TypeKind::vec || kind == TypeKind::string || kind == TypeKind::file;
}

// How a value takes part in the plan.
enum class Role : std::uint8_t {
    ignored,    // no cleanup, a loan, or dropped by nobody here: a read parameter, a binding that
                // is lent to read, $ret
    lent,       // an edit parameter, or a binding that is lent to edit: always held, and dropped
                // only where it is stored to
    taken,      // a take parameter: held once it begins
    binding,    // held once it is initialized
    statement,  // the same, for a temporary or a hidden local, which ends with its statement
};

// Whether the item ends with a statement and not with a block or the function.
[[nodiscard]] bool ends_with_statement(const Graph& graph, const Item& item) noexcept {
    const auto* local = std::get_if<LocalId>(&item);
    if (local == nullptr) {
        return true;
    }
    const LocalKind kind = graph.locals[local->index].kind;
    return kind == LocalKind::join || kind == LocalKind::scrutinee;
}

[[nodiscard]] Role role_of(const Graph& graph, LocalId id) noexcept {
    const flow::Local& local = graph.locals[id.index];
    switch (local.kind) {
        case LocalKind::parameter:
        case LocalKind::self:
            if (local.mode == AccessMode::take) {
                return Role::taken;
            }
            return local.mode == AccessMode::edit ? Role::lent : Role::ignored;
        case LocalKind::binding:
            return Role::binding;
        case LocalKind::join:
        case LocalKind::scrutinee:
            return Role::statement;
        case LocalKind::lent:
            return local.mode == AccessMode::edit ? Role::lent : Role::ignored;
        case LocalKind::counter:
        case LocalKind::result:
            return Role::ignored;
    }
    std::unreachable();
}

// The items of a graph by one number each, which is that of their events: the locals, then the
// temporaries, then the fields that have events. A field is no item of the graph, and nothing but
// the plan of its local drops it.
class Items {
public:
    Items(const Graph& graph, CleanupTypes& types)
        : graph_{graph}, roles_(graph.locals.size() + graph.temps.size()) {
        for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
            if (types.needs(graph.locals[at].type)) {
                roles_[at] = role_of(graph, {.index = at});
            }
        }
        for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
            const flow::Temp& temp = graph.temps[at];
            if (temp.owned && types.needs(temp.type)) {
                roles_[graph.locals.size() + at] = Role::statement;
            }
        }
    }

    // Takes the fields that have events. Each takes part as its value does, also one with no
    // cleanup: its value is not dropped as one while it is empty. Only one with cleanup has a
    // symbol here, and is dropped or has a flag.
    void add_fields(std::span<const detail::MovedField> moved, CleanupTypes& types) {
        if (moved.empty()) {
            return;
        }
        of_local_.resize(graph_.get().locals.size());
        // The fields with cleanup of each type, by name. A local may have many fields moved.
        std::map<TypeRef, std::map<std::string_view, names::SymbolId>> named_in;
        for (const detail::MovedField& field : moved) {
            const std::uint32_t local = field.local.index;
            const TypeRef type = graph_.get().locals[local].type;
            const auto [declared, added] = named_in.try_emplace(type);
            if (added) {
                for (const CleanupField& found : types.fields_of(type)) {
                    declared->second.emplace(found.name, found.symbol);
                }
            }
            Flagged named{.item = field.local};
            const auto slot = static_cast<std::uint32_t>(roles_.size());
            if (const auto found = declared->second.find(field.field);
                found != declared->second.end()) {
                named.field = found->second;
                slot_of_.emplace(std::pair{local, found->second.index}, slot);
            }
            const Role role = roles_[local];
            of_local_[local].push_back(slot);
            roles_.push_back(role);
            fields_.push_back(named);
        }
    }

    // The slot of the field of the local, where it has events.
    [[nodiscard]] std::optional<std::uint32_t> field_slot(std::uint32_t local,
                                                          names::SymbolId field) const {
        const auto found = slot_of_.find({local, field.index});
        return found == slot_of_.end() ? std::nullopt : std::optional{found->second};
    }

    [[nodiscard]] std::size_t count() const noexcept { return roles_.size(); }

    // The values come before the fields.
    [[nodiscard]] std::size_t values() const noexcept { return roles_.size() - fields_.size(); }

    // The slots of the fields of the value that have events, by the slot of the value.
    [[nodiscard]] std::span<const std::uint32_t> fields_in(std::size_t slot) const noexcept {
        return slot < of_local_.size() ? std::span<const std::uint32_t>{of_local_[slot]}
                                       : std::span<const std::uint32_t>{};
    }

    [[nodiscard]] Flagged flagged(std::size_t slot) const noexcept {
        return slot < values() ? Flagged{.item = item(slot)} : fields_[slot - values()];
    }

    [[nodiscard]] std::uint32_t slot(const Item& item) const noexcept {
        if (const auto* local = std::get_if<LocalId>(&item)) {
            return local->index;
        }
        const auto* temp = std::get_if<TempId>(&item);
        return static_cast<std::uint32_t>(graph_.get().locals.size()) + temp->index;
    }

    [[nodiscard]] Item item(std::size_t slot) const noexcept {
        const std::size_t locals = graph_.get().locals.size();
        if (slot < locals) {
            return LocalId{.index = static_cast<std::uint32_t>(slot)};
        }
        return TempId{.index = static_cast<std::uint32_t>(slot - locals)};
    }

    [[nodiscard]] Role role(std::size_t slot) const noexcept { return roles_[slot]; }

private:
    std::reference_wrapper<const Graph> graph_;
    std::vector<Role> roles_;
    std::vector<Flagged> fields_;  // by slot, after the values
    // By LocalId: the slots of its fields. Empty where the body moves no field.
    std::vector<std::vector<std::uint32_t>> of_local_;
    // By local and field symbol: the slot of each field that has a symbol here.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> slot_of_;
};

// ----- The order of the drops -----

// A drop that may be needed, held or not.
struct Candidate {
    Point point;  // of the scope end that it is before
    std::uint32_t slot{};
};

// Finds what each scope end drops. A hidden local begins before the temporaries that its value is
// made of, so within a statement the scope ends are not in the order in which the values were made.
//
// A run is a row of scope ends of one statement: they follow each other in a block or along an exit
// chain, and their items begin in one block. What a statement makes past a fork begins at the fork,
// with the local that joins the ways, so items that begin in two blocks are in order already.
// Lowering leaves a statement only once all that begins in the block has begun, so its runs are
// entered at the top, and each is walked once.
//
// The binding of a match arm or of a catch begins inside a statement, above the storage of all that
// the statement makes. Where its arm ends it is dropped alone, as the temporaries last to the end
// of the statement. Where the statement is left early they are dropped with it, the last made first
// (reference, Cleanup order), so on an exit chain the binding first drops those made after it.
// Those that no exit through it can have made yet, as they are of a later arm, are not looked at.
class DropOrder {
public:
    DropOrder(const Graph& graph, const std::vector<bool>& reached, const Edges& edges,
              const Items& items)
        : graph_{graph}, edges_{edges}, items_{items}, made_(items.count()), begun_(items.count()),
          latest_in_(graph.blocks.size()), below_(graph.blocks.size()) {
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            if (reached[block]) {
                note_items(block);
            }
        }
        note_unpacked(reached);
        find_latest();
        find_below();
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            if (reached[block]) {
                find_drops(block);
            }
        }
    }

    // By block, then by place in it, then in the order of the drops.
    [[nodiscard]] std::vector<Candidate> candidates() const {
        std::vector<Candidate> all;
        for (const Ending& ending : endings_) {
            for (const std::uint32_t slot : std::span{slots_}.subspan(ending.first, ending.size)) {
                all.push_back({.point = ending.point, .slot = slot});
            }
        }
        std::ranges::stable_sort(all, {}, &Candidate::point);
        return all;
    }

private:
    // A scope end and its drops, by their place in slots_.
    struct Ending {
        Point point;
        std::size_t first{};
        std::size_t size{};
    };

    // Orders a temporary by its ID, and a hidden local just after the last temporary that it is
    // initialized from: only one of them is made on any one path.
    [[nodiscard]] static constexpr std::uint64_t made_by(TempId temp, bool joined) noexcept {
        return (2 * (std::uint64_t{temp.index} + 1)) + (joined ? 1 : 0);
    }

    void note_items(std::uint32_t block) {
        for (const flow::Instruction& instruction : graph_.get().blocks[block].instructions) {
            if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
                const std::uint32_t slot = items_.get().slot(begin->item);
                begun_[slot] = block;
                if (const auto* temp = std::get_if<TempId>(&begin->item)) {
                    made_[slot] = made_by(*temp, false);
                }
            } else if (const auto* init = std::get_if<flow::Init>(&instruction.data);
                       init != nullptr && init->value) {
                std::uint64_t& made = made_[init->local.index];
                made = std::max(made, made_by(*init->value, true));
            }
        }
    }

    // The bindings of an Unpack are made where it is: after its source, and before what the arm
    // makes. The source is noted whole only once every block is.
    void note_unpacked(const std::vector<bool>& reached) {
        for (std::uint32_t block = 0; block < graph_.get().blocks.size(); ++block) {
            if (!reached[block]) {
                continue;
            }
            for (const flow::Instruction& instruction : graph_.get().blocks[block].instructions) {
                const auto* unpack = std::get_if<flow::Unpack>(&instruction.data);
                if (unpack == nullptr) {
                    continue;
                }
                for (const flow::Unpacked& part : unpack->parts) {
                    if (part.binding) {
                        made_[part.binding->index] = made_[unpack->source.index];
                    }
                }
            }
        }
    }

    // The scope end at the point; none for any other instruction.
    [[nodiscard]] const flow::EndScope* end_at(Point point) const noexcept {
        const std::vector<flow::Instruction>& instructions =
            graph_.get().blocks[point.block].instructions;
        return point.at < instructions.size()
                   ? std::get_if<flow::EndScope>(&instructions[point.at].data)
                   : nullptr;
    }

    [[nodiscard]] bool in_one_run(const flow::EndScope* first,
                                  const flow::EndScope* second) const noexcept {
        return first != nullptr && second != nullptr &&
               ends_with_statement(graph_.get(), first->item) &&
               ends_with_statement(graph_.get(), second->item) &&
               begun_[items_.get().slot(first->item)] == begun_[items_.get().slot(second->item)];
    }

    // The place after the point: along an exit chain, the start of the next block of it.
    [[nodiscard]] Point after(Point point) const noexcept {
        const flow::Block& block = graph_.get().blocks[point.block];
        if (point.at + 1 == block.instructions.size() && block.chain) {
            if (const auto* jump = std::get_if<flow::Jump>(&block.terminator)) {
                return {.block = jump->target.index, .at = 0};
            }
        }
        return {.block = point.block, .at = point.at + 1};
    }

    // Whether some path comes to the scope end from outside its run.
    [[nodiscard]] bool is_entered(Point point) const noexcept {
        const flow::EndScope* end = end_at(point);
        if (point.at > 0) {
            return !in_one_run(end_at({.block = point.block, .at = point.at - 1}), end);
        }
        const std::span<const BlockId> before = edges_.get().predecessors[point.block];
        return before.empty() || std::ranges::any_of(before, [&](BlockId from) {
                   const flow::Block& block = graph_.get().blocks[from.index];
                   if (!block.chain || block.instructions.empty()) {
                       return true;
                   }
                   const auto last = static_cast<std::uint32_t>(block.instructions.size() - 1);
                   return !in_one_run(end_at({.block = from.index, .at = last}), end);
               });
    }

    // The binding or parameter that the block of an exit chain ends; none for any other block.
    [[nodiscard]] const Item* left_binding(std::uint32_t block) const noexcept {
        const flow::Block& from = graph_.get().blocks[block];
        const flow::EndScope* end = from.chain && from.instructions.size() == 1
                                        ? end_at({.block = block, .at = 0})
                                        : nullptr;
        return end != nullptr && !ends_with_statement(graph_.get(), end->item) ? &end->item
                                                                               : nullptr;
    }

    // Finds the last that may be made and not dropped where each block starts. IDs rise along every
    // path but the way back of a loop, and what a pass makes ends in it, so one walk is enough.
    void find_latest() {
        std::vector<std::uint64_t> latest_out(latest_in_.size());
        flow::detail::Mentions mentions;
        for (const BlockId id : edges_.get().blocks) {
            std::uint64_t latest = 0;
            for (const BlockId from : edges_.get().predecessors[id.index]) {
                latest = std::max(latest, latest_out[from.index]);
            }
            latest_in_[id.index] = latest;
            for (const flow::Instruction& instruction :
                 graph_.get().blocks[id.index].instructions) {
                flow::detail::mentions_into(instruction, mentions);
                if (mentions.defined) {
                    latest = std::max(latest, made_by(*mentions.defined, true));
                }
            }
            if (const Item* binding = left_binding(id.index)) {
                const std::uint32_t slot = items_.get().slot(*binding);
                if (drops_later(slot)) {
                    latest = std::min(latest, made_[slot]);
                }
            }
            latest_out[id.index] = latest;
        }
    }

    // Whether the end of the binding on an exit chain drops what was made after it. A parameter is
    // made before everything, and nothing of a statement is below it.
    [[nodiscard]] bool drops_later(std::uint32_t slot) const noexcept {
        return items_.get().role(slot) == Role::binding && made_[slot] != 0;
    }

    // Finds the run below each binding of an exit chain, past the bindings in between: that of the
    // statement that the binding is in. A block of a chain is after those that lead to it.
    void find_below() {
        for (const BlockId id : edges_.get().blocks | std::views::reverse) {
            if (left_binding(id.index) == nullptr) {
                continue;
            }
            const Point next = after({.block = id.index, .at = 0});
            if (next.block == id.index) {
                continue;
            }
            if (left_binding(next.block) != nullptr) {
                below_[id.index] = below_[next.block];
            } else if (const flow::EndScope* end = end_at(next);
                       end != nullptr && ends_with_statement(graph_.get(), end->item)) {
                below_[id.index] = next;
            }
        }
    }

    // Drops the binding or parameter, and on an exit chain first the temporaries made after it.
    void end_binding(Point point, std::uint32_t slot) {
        const std::size_t first = slots_.size();
        if (const std::optional<Point> below = below_[point.block]; below && drops_later(slot)) {
            const std::vector<std::uint32_t>& run = latest_first(*below);
            const auto made = [this](std::uint32_t other) { return made_[other]; };
            const auto from = std::ranges::lower_bound(run, latest_in_[point.block],
                                                       std::ranges::greater{}, made);
            const auto to =
                std::ranges::lower_bound(run, made_[slot], std::ranges::greater{}, made);
            if (from < to) {
                slots_.append_range(std::ranges::subrange{from, to});
            }
        }
        slots_.push_back(slot);
        endings_.push_back({.point = point, .first = first, .size = slots_.size() - first});
    }

    void find_drops(std::uint32_t block) {
        const auto size =
            static_cast<std::uint32_t>(graph_.get().blocks[block].instructions.size());
        for (Point point{.block = block, .at = 0}; point.at < size; ++point.at) {
            const flow::EndScope* end = end_at(point);
            if (end == nullptr) {
                continue;
            }
            if (ends_with_statement(graph_.get(), end->item)) {
                if (is_entered(point)) {
                    walk_run(point);
                }
                continue;
            }
            // The scope of a lent binding is that of a reference, and whoever lends the value
            // cleans it.
            const std::uint32_t slot = items_.get().slot(end->item);
            const Role role = items_.get().role(slot);
            if (role != Role::ignored && role != Role::lent) {
                end_binding(point, slot);
            }
        }
    }

    // The scope end after the one at the point, where the two are of one run.
    [[nodiscard]] std::optional<Point> next_in_run(Point point) const noexcept {
        const Point next = after(point);
        return in_one_run(end_at(point), end_at(next)) ? std::optional{next} : std::nullopt;
    }

    // The items with cleanup of the run from the point on, the last made first. Sorted once.
    [[nodiscard]] const std::vector<std::uint32_t>& latest_first(Point top) {
        const auto [found, added] = runs_.try_emplace(top);
        std::vector<std::uint32_t>& slots = found->second;
        if (added) {
            for (std::optional<Point> at = top; at; at = next_in_run(*at)) {
                const std::uint32_t slot = items_.get().slot(end_at(*at)->item);
                if (items_.get().role(slot) != Role::ignored) {
                    slots.push_back(slot);
                }
            }
            std::ranges::stable_sort(slots, std::ranges::greater{},
                                     [this](std::uint32_t slot) { return made_[slot]; });
        }
        return slots;
    }

    // Each scope end from the point on drops what was made after its own item and is not dropped by
    // one before it, the last made first, and then its item.
    void walk_run(Point top) {
        std::span<const std::uint32_t> left{latest_first(top)};
        for (std::optional<Point> at = top; at; at = next_in_run(*at)) {
            const std::uint32_t slot = items_.get().slot(end_at(*at)->item);
            const auto stop = std::ranges::find_if(
                left, [&](std::uint32_t other) { return made_[other] < made_[slot]; });
            const auto count = static_cast<std::size_t>(stop - left.begin());
            note_ending(*at, left.first(count));
            left = left.subspan(count);
        }
    }

    // A run that is entered twice has two answers for the scope ends that both walks pass. Each is
    // what was made after one item, as far back as the walk has not dropped it, so the longer of
    // the two holds the other.
    void note_ending(Point point, std::span<const std::uint32_t> drops) {
        if (drops.empty()) {
            return;
        }
        const auto [found, added] = noted_.try_emplace(point, endings_.size());
        const Ending ending{.point = point, .first = slots_.size(), .size = drops.size()};
        if (added) {
            endings_.push_back(ending);
        } else if (endings_[found->second].size < drops.size()) {
            endings_[found->second] = ending;
        } else {
            return;
        }
        slots_.append_range(drops);
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const Edges> edges_;
    std::reference_wrapper<const Items> items_;
    std::vector<std::uint64_t> made_;  // by slot; 0 for what is never made
    // By slot: the block where its storage begins; none for what has no storage of its own.
    std::vector<std::optional<std::uint32_t>> begun_;
    // By BlockId: a bound, in the numbers of made_, of what may be made and not dropped where it
    // starts.
    std::vector<std::uint64_t> latest_in_;
    // By BlockId, of an exit chain: the top of the run below the binding that it ends, if any.
    std::vector<std::optional<Point>> below_;
    std::vector<Ending> endings_;
    std::vector<std::uint32_t> slots_;
    // The scope ends of runs that have drops, by their place in endings_.
    std::map<Point, std::size_t> noted_;
    // The items of each run that was asked for, by the point of its first scope end.
    std::map<Point, std::vector<std::uint32_t>> runs_;
};

// ----- What is held -----

enum class Effect : std::uint8_t { fills, empties };

// What one point does to one value, and the question that is asked just before it.
struct Step {
    Point point;
    Effect effect{};
    std::optional<std::uint32_t> question = std::nullopt;
};

using Steps = std::span<const Step>;  // of one value, in block order

// Answers whether values are held. The state is kept from batch to batch, and only what a batch
// wrote is cleared.
class HeldAnalysis {
public:
    explicit HeldAnalysis(const Edges& edges) : edges_{edges}, blocks_(edges.successors.size()) {}

    // At most detail::kBatch values; answers has a place for each question.
    void run(std::span<const Steps> batch, std::span<Held> answers) {
        std::vector<std::uint32_t> written;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const std::uint64_t bit = detail::bit_of(at);
            for (const Step& step : batch[at]) {
                // The last step of the block decides what leaves it.
                State& state = blocks_[step.point.block];
                state.decided |= bit;
                state.fills = step.effect == Effect::fills ? state.fills | bit : state.fills & ~bit;
                written.push_back(step.point.block);
            }
        }
        find_held(written);
        find_empty();
        for (std::size_t at = 0; at < batch.size(); ++at) {
            answer(batch[at], detail::bit_of(at), answers);
        }
        for (const std::uint32_t block : written) {
            blocks_[block] = {};
        }
        for (const std::uint32_t block : entered_) {
            blocks_[block] = {};
        }
        entered_.clear();
    }

private:
    // One bit for each value of the batch.
    struct State {
        std::uint64_t decided{};  // the block has a step of the value
        std::uint64_t fills{};    // the last of which leaves it held
        std::uint64_t held{};     // it may be held where the block starts
        std::uint64_t empty{};    // it may be, and it may be empty there too
        std::uint64_t fresh{};    // of the one that is being spread, what is not spread yet
    };

    void wait(std::uint32_t block, std::uint64_t added) {
        State& state = blocks_[block];
        if (state.fresh == 0) {
            waiting_.push(edges_.get().order[block]);
        }
        state.fresh |= added;
    }

    // The next block with something to spread, in order, so that it waits for what is before it and
    // is mostly visited once.
    [[nodiscard]] std::uint32_t next_waiting() {
        const std::uint32_t block = edges_.get().blocks[waiting_.top()].index;
        waiting_.pop();
        return block;
    }

    // Each value crosses each edge once.
    void spread_held(std::uint32_t from, std::uint64_t held) {
        if (held == 0) {
            return;
        }
        for (const BlockId next : edges_.get().successors[from]) {
            State& state = blocks_[next.index];
            const std::uint64_t added = held & ~state.held;
            if (added == 0) {
                continue;
            }
            if (state.held == 0) {
                entered_.push_back(next.index);
            }
            state.held |= added;
            wait(next.index, added);
        }
    }

    void find_held(std::span<const std::uint32_t> written) {
        for (const std::uint32_t block : written) {
            spread_held(block, blocks_[block].fills);
        }
        while (!waiting_.empty()) {
            const std::uint32_t block = next_waiting();
            State& state = blocks_[block];
            spread_held(block, std::exchange(state.fresh, 0) & ~state.decided);
        }
    }

    // Where a value may be held, whether it may be empty as well: on an edge from a block that
    // leaves it empty, and from there on. Everything is empty where the function is entered.
    void find_empty() {
        for (const std::uint32_t block : entered_) {
            std::uint64_t empty = block == 0 ? ~std::uint64_t{0} : 0;
            for (const BlockId from : edges_.get().predecessors[block]) {
                const State& before = blocks_[from.index];
                empty |= (before.decided & ~before.fills) | (~before.decided & ~before.held);
            }
            add_empty(block, empty);
        }
        while (!waiting_.empty()) {
            const std::uint32_t block = next_waiting();
            State& state = blocks_[block];
            const std::uint64_t empty = std::exchange(state.fresh, 0) & ~state.decided;
            if (empty == 0) {
                continue;
            }
            for (const BlockId next : edges_.get().successors[block]) {
                add_empty(next.index, empty);
            }
        }
    }

    void add_empty(std::uint32_t block, std::uint64_t empty) {
        State& state = blocks_[block];
        const std::uint64_t added = empty & state.held & ~state.empty;
        if (added != 0) {
            state.empty |= added;
            wait(block, added);
        }
    }

    void answer(Steps steps, std::uint64_t bit, std::span<Held> answers) const {
        Held now = Held::empty;
        std::optional<std::uint32_t> block;
        for (const Step& step : steps) {
            if (block != step.point.block) {
                block = step.point.block;
                const State& state = blocks_[*block];
                if ((state.held & bit) == 0) {
                    now = Held::empty;
                } else {
                    now = (state.empty & bit) == 0 ? Held::held : Held::maybe;
                }
            }
            if (step.question) {
                answers[*step.question] = now;
            }
            now = step.effect == Effect::fills ? Held::held : Held::empty;
        }
    }

    std::reference_wrapper<const Edges> edges_;
    std::vector<State> blocks_;           // by BlockId
    std::vector<std::uint32_t> entered_;  // the blocks where held is not 0
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> waiting_;
};

// What the event does to a value of the role; none for a use alone. A field is asked for only where
// its value is held, so where the storage of that begins it counts as held: it is empty after a
// move of it, and not on the ways where its value was never made.
[[nodiscard]] constexpr std::optional<Effect> effect_of(const ValueEvent& event, Role role,
                                                        bool field) noexcept {
    if (event.initialises || (event.begins && (field || role == Role::taken))) {
        return Effect::fills;
    }
    if (event.moves || event.begins || event.ends) {
        return Effect::empties;
    }
    return std::nullopt;
}

[[nodiscard]] bool is_store(const Graph& graph, Point point) noexcept {
    const std::vector<flow::Instruction>& instructions = graph.blocks[point.block].instructions;
    return point.at < instructions.size() &&
           std::holds_alternative<flow::Store>(instructions[point.at].data);
}

// Where a value is asked for: before each drop, by its place among the candidates, and after those
// before each store to the whole of it and for each field at a drop or a store of its value.
struct Questions {
    Rows<Step> steps;  // by slot
    std::vector<Candidate> others;
};

[[nodiscard]] Questions questions_of(const Graph& graph, const Items& items,
                                     const Rows<ValueEvent>& events,
                                     std::span<const Candidate> drops) {
    std::vector<std::pair<std::uint32_t, Step>> found;
    std::vector<Candidate> others;
    found.reserve(drops.size());
    const auto ask = [&](Step& step, std::uint32_t slot) {
        step.question = static_cast<std::uint32_t>(drops.size() + others.size());
        others.push_back({.point = step.point, .slot = slot});
    };
    // A drop comes before what its scope end does.
    for (std::uint32_t at = 0; at < drops.size(); ++at) {
        found.emplace_back(
            drops[at].slot,
            Step{.point = drops[at].point, .effect = Effect::empties, .question = at});
        for (const std::uint32_t field : items.fields_in(drops[at].slot)) {
            if (items.role(field) != Role::ignored) {
                Step step{.point = drops[at].point, .effect = Effect::empties};
                ask(step, field);
                found.emplace_back(field, step);
            }
        }
    }
    for (std::uint32_t slot = 0; slot < items.count(); ++slot) {
        const Role role = items.role(slot);
        if (role == Role::ignored) {
            continue;
        }
        for (const ValueEvent& event : events[slot]) {
            const std::optional<Effect> effect = effect_of(event, role, slot >= items.values());
            if (!effect) {
                continue;
            }
            Step step{.point = event.point, .effect = *effect};
            if (event.initialises && is_store(graph, event.point)) {
                ask(step, slot);
            }
            found.emplace_back(slot, step);
        }
    }
    Questions questions{.steps = {items.count(), found}, .others = std::move(others)};
    for (std::size_t slot = 0; slot < items.count(); ++slot) {
        std::ranges::stable_sort(questions.steps[slot], {}, &Step::point);
    }
    return questions;
}

// The answer to each question.
[[nodiscard]] std::vector<Held> answers_to(const Questions& questions, const Items& items,
                                           const Edges& edges, std::size_t drops) {
    std::vector<Held> answers(drops + questions.others.size(), Held::empty);
    HeldAnalysis analysis{edges};
    std::vector<Steps> batch;
    const auto run = [&] {
        analysis.run(batch, answers);
        batch.clear();
    };
    for (std::size_t slot = 0; slot < items.count(); ++slot) {
        const Steps steps = questions.steps[slot];
        const bool asked =
            std::ranges::any_of(steps, [](const Step& step) { return step.question.has_value(); });
        if (!asked) {
            continue;
        }
        if (items.role(slot) == Role::lent) {
            // Nothing can be moved out of it, so it is held at each store.
            for (const Step& step : steps) {
                if (step.question) {
                    answers[*step.question] = Held::held;
                }
            }
            continue;
        }
        batch.push_back(steps);
        if (batch.size() == detail::kBatch) {
            run();
        }
    }
    run();
    return answers;
}

}  // namespace

// ----- Types -----

CleanupTypes::CleanupTypes(const names::Resolution& resolution, const Analysis& analysis)
    : analysis_{analysis} {
    for (std::uint32_t index = 0; index < resolution.symbols.size(); ++index) {
        const names::Symbol& symbol = resolution.symbols[index];
        if (!symbol.parent) {
            continue;
        }
        if (symbol.kind == names::SymbolKind::field) {
            if (const std::optional<TypeRef>& type = analysis.declared[index]) {
                members_[*symbol.parent].push_back(*type);
                fields_[*symbol.parent].emplace_back(
                    CleanupField{.symbol = {.index = index}, .name = symbol.name}, *type);
            }
        } else if (symbol.kind == names::SymbolKind::enum_case) {
            if (const auto payload = analysis.payloads.find({.index = index});
                payload != analysis.payloads.end()) {
                members_[*symbol.parent].append_range(payload->second);
            }
        }
    }
}

std::vector<TypeRef> CleanupTypes::held_by(TypeRef type) const {
    const TypeTable& types = analysis_.get().types;
    const TypeData& data = types.get(type);
    switch (data.kind) {
        case TypeKind::array:
        case TypeKind::option:
        case TypeKind::result:
            return types.arguments(type);
        case TypeKind::structure:
        case TypeKind::enumeration:
            break;
        default:
            return {};
    }
    std::vector<TypeRef> parts;
    if (!data.symbol) {
        return parts;
    }
    if (const auto members = members_.find(*data.symbol); members != members_.end()) {
        parts = members->second;
    }
    // A member that is a parameter of the declaration is what the instance has for it.
    for (std::size_t at = 0; at < types.arity(type); ++at) {
        if (analysis_.get().storage.parameters.contains(std::pair{*data.symbol, at})) {
            parts.push_back(types.argument(type, at));
        }
    }
    return parts;
}

std::vector<CleanupField> CleanupTypes::fields_of(TypeRef type) {
    const TypeTable& types = analysis_.get().types;
    std::vector<CleanupField> found;
    const TypeData& data = types.get(type);
    if (data.kind != TypeKind::structure || !data.symbol) {
        return found;
    }
    if (const auto fields = fields_.find(*data.symbol); fields != fields_.end()) {
        for (const auto& [field, declared] : fields->second) {
            if (types.arity(type) > 0 || needs(declared)) {
                found.push_back(field);
            }
        }
    }
    return found;
}

// A walk in depth over what the type holds, with its own stack, as that of CleanupMemo in the IR.
// No type of an accepted package holds itself by value, so one that is met again while it is open
// adds nothing.
bool CleanupTypes::needs(TypeRef type) {
    struct Open {
        TypeRef type;
        std::vector<TypeRef> parts;
        std::size_t next{};
    };

    std::vector<Open> open;
    std::set<TypeRef> entered;
    // The answer where it is at hand; else the type is opened.
    const auto ask = [&](TypeRef asked) {
        if (const auto known = answers_.find(asked); known != answers_.end()) {
            return known->second;
        }
        if (is_owner(analysis_.get().types.get(asked).kind) ||
            std::ranges::binary_search(analysis_.get().with_drop_block, asked)) {
            answers_.emplace(asked, true);
            return true;
        }
        if (entered.insert(asked).second) {
            open.push_back({.type = asked, .parts = held_by(asked)});
        }
        return false;
    };
    bool found = ask(type);
    while (!found && !open.empty()) {
        Open& top = open.back();
        if (top.next == top.parts.size()) {
            answers_.emplace(top.type, false);
            open.pop_back();
        } else {
            const TypeRef part = top.parts[top.next++];
            found = ask(part);
        }
    }
    // Every open type holds the one that was found.
    for (const Open& holder : open) {
        answers_.emplace(holder.type, true);
    }
    return found;
}

// ----- The plan -----

std::span<const PlannedDrop> CleanupPlan::before(Point point) const noexcept {
    const auto found = std::ranges::lower_bound(endings_, point, {}, &Ending::point);
    if (found == endings_.end() || found->point != point) {
        return {};
    }
    return std::span{drops_}.subspan(found->first, found->size);
}

Held CleanupPlan::old_value(Point point) const noexcept {
    const auto found = std::ranges::lower_bound(stores_, point, {}, &std::pair<Point, Held>::first);
    return found == stores_.end() || found->first != point ? Held::empty : found->second;
}

std::optional<std::span<const PlannedDrop>>
CleanupPlan::replaced_fields(Point point) const noexcept {
    const auto found = std::ranges::lower_bound(replaced_, point, {}, &Ending::point);
    if (found == replaced_.end() || found->point != point) {
        return std::nullopt;
    }
    return std::span{drops_}.subspan(found->first, found->size);
}

namespace {

// What is known at the scope ends and the stores. There may be an answer for each field and each
// store, so they are sorted once and searched.
class Answers {
public:
    using Asked = std::pair<std::pair<Point, std::uint32_t>, Held>;

    // One answer for each question.
    Answers(std::span<const Candidate> questions, std::span<const Held> answers) {
        all_.reserve(questions.size());
        for (const auto& [asked, held] : std::views::zip(questions, answers)) {
            all_.push_back({{asked.point, asked.slot}, held});
        }
        std::ranges::sort(all_, {}, &Asked::first);
    }

    [[nodiscard]] Held of(Point point, std::uint32_t slot) const {
        const auto found =
            std::ranges::lower_bound(all_, std::pair{point, slot}, {}, &Asked::first);
        assert(found != all_.end() && (found->first == std::pair{point, slot}));
        return found->second;
    }

    [[nodiscard]] std::span<const Asked> all() const noexcept { return all_; }

private:
    std::vector<Asked> all_;
};

}  // namespace

namespace detail {

// Writes the plan from the answers. What it is given must outlive it.
class PlanBuilder {
public:
    PlanBuilder(const Graph& graph, CleanupTypes& types, const Items& items, const Answers& answers)
        : graph_{graph}, types_{types}, items_{items}, answers_{answers}, flagged_(items.count()) {}

    // A drop before a scope end, in order.
    void add_drop(const Candidate& drop, Held held) {
        if (held == Held::empty) {
            return;
        }
        if (plan_.endings_.empty() || plan_.endings_.back().point != drop.point) {
            plan_.endings_.push_back({.point = drop.point, .first = plan_.drops_.size()});
        }
        const std::size_t before = plan_.drops_.size();
        if (in_parts(drop.point, drop.slot)) {
            add_fields(drop.point, drop.slot, held);
        } else {
            plan_.drops_.push_back({.item = items_.get().item(drop.slot), .held = held});
            note(drop.slot, held);
        }
        plan_.endings_.back().size += plan_.drops_.size() - before;
    }

    // What the store at the point replaces, if there is one.
    void add_store(Point point, std::uint32_t slot, Held held) {
        if (!is_store(graph_, point)) {
            return;
        }
        const std::size_t first = plan_.drops_.size();
        if (slot < items_.get().values() ? replace_whole(point, slot, held)
                                         : replace_field(point, slot, held)) {
            plan_.replaced_.push_back(
                {.point = point, .first = first, .size = plan_.drops_.size() - first});
        }
    }

    [[nodiscard]] CleanupPlan take() {
        for (std::size_t slot = 0; slot < flagged_.size(); ++slot) {
            if (flagged_[slot]) {
                plan_.flagged_.push_back(items_.get().flagged(slot));
            }
        }
        return std::move(plan_);
    }

private:
    void note(std::size_t slot, Held held) {
        flagged_[slot] = flagged_[slot] || held == Held::maybe;
    }

    // Whether a field of the value may be empty at the point, so that it is not dropped as one.
    [[nodiscard]] bool in_parts(Point point, std::uint32_t slot) const {
        return std::ranges::any_of(items_.get().fields_in(slot), [&](std::uint32_t field) {
            return items_.get().role(field) != Role::ignored &&
                   answers_.get().of(point, field) != Held::held;
        });
    }

    // The fields that are still held, the last declared first.
    void add_fields(Point point, std::uint32_t slot, Held whole) {
        const TypeRef type = graph_.get().locals[slot].type;
        for (const CleanupField& field : types_.get().fields_of(type) | std::views::reverse) {
            Held held = Held::held;
            if (const std::optional<std::uint32_t> tracked =
                    items_.get().field_slot(slot, field.symbol)) {
                held = answers_.get().of(point, *tracked);
                note(*tracked, held);
            }
            if (held != Held::empty) {
                plan_.drops_.push_back(
                    {.item = items_.get().item(slot),
                     .held = whole,
                     .field = PlannedField{.symbol = field.symbol, .held = held}});
                note(slot, whole);
            }
        }
    }

    // Each says whether the store drops what it replaces field by field.
    [[nodiscard]] bool replace_whole(Point point, std::uint32_t slot, Held held) {
        plan_.stores_.emplace_back(point, held);
        if (held == Held::empty) {
            return false;
        }
        if (!in_parts(point, slot)) {
            note(slot, held);
            return false;
        }
        add_fields(point, slot, held);
        return true;
    }

    // A store to the field: its value is held, else the store would be refused.
    [[nodiscard]] bool replace_field(Point point, std::uint32_t slot, Held held) {
        const auto& store =
            std::get<flow::Store>(graph_.get().blocks[point.block].instructions[point.at].data);
        const auto [item, field] = items_.get().flagged(slot);
        if (store.place.projections.empty() || held == Held::held || !field) {
            return false;
        }
        if (held == Held::maybe) {
            plan_.drops_.push_back({.item = item,
                                    .held = Held::held,
                                    .field = PlannedField{.symbol = *field, .held = held}});
            note(slot, held);
        }
        return true;
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<CleanupTypes> types_;
    std::reference_wrapper<const Items> items_;
    std::reference_wrapper<const Answers> answers_;
    CleanupPlan plan_;
    std::vector<bool> flagged_;  // by slot
};

}  // namespace detail

CleanupPlan plan_cleanup(const Graph& graph, CleanupTypes& types, detail::FieldMoves fields) {
    Items items{graph, types};
    const auto values = std::views::iota(std::size_t{0}, items.count());
    if (std::ranges::none_of(
            values, [&items](std::size_t slot) { return items.role(slot) != Role::ignored; })) {
        return {};
    }
    const std::vector<bool> reached = flow::reachable(graph);
    const Edges edges = detail::edges_of(graph, reached);
    const std::vector<Candidate> drops = DropOrder{graph, reached, edges, items}.candidates();
    const detail::ValueEvents events{graph, reached, fields, std::nullopt};
    items.add_fields(events.fields(), types);
    const Questions questions = questions_of(graph, items, events.all(), drops);
    const std::vector<Held> held = answers_to(questions, items, edges, drops.size());

    // The answers for the drops come first, then those for the fields and the stores.
    const Answers answers{questions.others, std::span{held}.subspan(drops.size())};
    detail::PlanBuilder builder{graph, types, items, answers};
    for (const auto& [drop, answer] : std::views::zip(drops, held)) {
        builder.add_drop(drop, answer);
    }
    for (const auto& [asked, answer] : answers.all()) {
        builder.add_store(asked.first, asked.second, answer);
    }
    return builder.take();
}

}  // namespace nex::analysis::ownership
