// A scan lists the edits, the moves and the reads of each root, compares the arguments of each call
// with one another, and lists the loans: the temporaries that wait for the other operands of the
// instruction that takes them. The holders say which of the accesses a live view of a binding
// blocks. For what no binding supplies, a walk back from each instruction that has loans, 64 loans
// at a time, finds the blocks that its loan lasts through, and the edits and moves of its roots
// there. Last, each of these is placed at the operand that contains it.
#include "analysis/ownership/loans.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis/storage.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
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

using flow::Graph;
using flow::Instruction;
using flow::LocalId;
using flow::TempId;

// A temporary, from where it is made to the instruction that takes it with other operands.
struct Loan {
    TempId value;
    Point from;
    Point to;
};

// Two arguments of one call with one root, of which one edits.
struct Clash {
    Span first{};
    Span second{};
    // The second itself where it edits, else the read of the root that it is made of.
    Span access{};
    RootId root;
    Point call;
    bool conservative{};
};

// The field paths of the arguments of one root that are passed already.
struct Passed {
    std::set<PathId> exact;
    std::set<PathId> through;  // each with the paths that it is part of
};

[[nodiscard]] bool overlaps(const Passed& passed, const Paths& paths, PathId path) {
    if (passed.through.contains(path)) {
        return true;
    }
    while (!passed.exact.contains(path)) {
        if (path == PathId{}) {
            return false;
        }
        path = paths.parent(path);
    }
    return true;
}

void note_passed(Passed& passed, const Paths& paths, PathId path) {
    passed.exact.insert(path);
    while (passed.through.insert(path).second && path != PathId{}) {
        path = paths.parent(path);
    }
}

[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t> place(Span at) noexcept {
    return {at.begin, at.end};
}

[[nodiscard]] constexpr bool contains(Span outer, Span inner) noexcept {
    return outer.begin <= inner.begin && inner.end <= outer.end;
}

[[nodiscard]] constexpr bool only_reads(flow::Access access) noexcept {
    return access == flow::Access::copy || access == flow::Access::borrow_read ||
           access == flow::Access::view_read;
}

[[nodiscard]] const Instruction& instruction_at(const Graph& graph, Point point) {
    return graph.blocks[point.block].instructions[point.at];
}

// The operands that the instruction keeps lent while its other operands are evaluated: every
// argument of a call, the base of an index, a range or a write, and the source of a spread.
[[nodiscard]] std::vector<TempId> lent_to(const Instruction& instruction) {
    const auto root_of = [](const flow::Place& place) {
        const auto* temp = std::get_if<TempId>(&place.root);
        return temp != nullptr ? std::vector{*temp} : std::vector<TempId>{};
    };
    if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
        return call->arguments | std::views::transform(&flow::Argument::value) |
               std::ranges::to<std::vector>();
    }
    if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
        return root_of(store->place);
    }
    if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
        return root_of(read->place);
    }
    if (const auto* range = std::get_if<flow::Subview>(&instruction.data)) {
        return {range->base};
    }
    if (const auto* made = std::get_if<flow::Aggregate>(&instruction.data)) {
        // No literal has a view beside another operand: the fields of a struct, the payload of an
        // enum and the elements of an array hold none (NX0208), and a case of Option or Result has
        // one payload.
        return made->parts | std::views::filter(&flow::Part::spread) |
               std::views::transform(&flow::Part::value) | std::ranges::to<std::vector>();
    }
    return {};
}

// ----- The accesses and the loans -----

class Scan {
public:
    Scan(const Graph& graph, Roots& roots, const std::vector<bool>& reached)
        : graph_{graph}, roots_{roots}, rules_{graph}, first_(graph.blocks.size() + 1),
          made_(graph.temps.size()) {
        // What an operand is made by may stand in a later block than what takes it.
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            note_made(block);
        }
        for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
            first_[block] = accesses_.size();
            if (reached[block]) {
                read(block);
            }
        }
        first_.back() = accesses_.size();
    }

    // The edits and the moves, by block, and in order in each.
    [[nodiscard]] std::span<const Access> accesses() const noexcept { return accesses_; }

    // The same, with the reads of the locals and the ends of those that end with a block. The
    // reads and the ends are kept no longer, so it is asked for once.
    [[nodiscard]] std::vector<Access> take_all_accesses() {
        const auto order = [](const Access& access) {
            return std::pair{access.point.block, access.point.at};
        };
        std::vector<Access> all;
        all.reserve(accesses_.size() + reads_.size());
        std::ranges::merge(accesses_, reads_, std::back_inserter(all), {}, order, order);
        std::vector<Access>{}.swap(reads_);
        return all;
    }

    // The place of the first access of the block, which the next block's follows.
    [[nodiscard]] std::size_t first_of(std::uint32_t block) const { return first_[block]; }

    // Those that start later in the source come later, and so the inner ones after the outer.
    [[nodiscard]] std::vector<Loan> loans() const {
        std::vector<Loan> sorted = loans_;
        std::ranges::stable_sort(sorted, {}, [this](const Loan& loan) {
            return graph_.get().temps[loan.value.index].span.begin;
        });
        return sorted;
    }

    [[nodiscard]] std::span<const Clash> clashes() const noexcept { return clashes_; }

    // What is given to a binding, to the result and through a view of what the caller lends, by a
    // call that may store it there too.
    [[nodiscard]] std::span<const Handover> handovers() const noexcept { return handovers_; }

    // Where the handover at that place is.
    [[nodiscard]] Point handed_at(std::size_t at) const { return handed_at_[at]; }

    [[nodiscard]] Point made_at(TempId temp) const { return made_[temp.index]; }

private:
    void note_made(std::uint32_t block) {
        Point point{.block = block, .at = 0};
        for (const Instruction& instruction : graph_.get().blocks[block].instructions) {
            if (const auto made = flow::detail::mentions_of(instruction).defined) {
                made_[made->index] = point;
            }
            ++point.at;
        }
    }

    void read(std::uint32_t block) {
        Point point{.block = block, .at = 0};
        for (const Instruction& instruction : graph_.get().blocks[block].instructions) {
            for (const TempId lent : lent_to(instruction)) {
                lend(lent, point);
            }
            note_access(instruction, point);
            ++point.at;
        }
    }

    // What the temporary holds, less what a named view supplies.
    template <class Visit> void each_hold(TempId temp, Visit visit) const {
        const Held held = roots_.get().held(temp);
        for (const HoldSet set : {held.views, held.lends}) {
            for (const Hold& hold : roots_.get().holds(set)) {
                if (!hold.named) {
                    visit(hold);
                }
            }
        }
    }

    // In one block, only a loan that something is done under counts.
    void lend(TempId temp, Point to) {
        const Point from = made_[temp.index];
        const Held held = roots_.get().held(temp);
        const bool lends = held.views != HoldSet{} || held.lends != HoldSet{};
        const bool idle = from.block == to.block && (accesses_.size() == first_[to.block] ||
                                                     accesses_.back().point.at <= from.at);
        if (lends && !idle) {
            loans_.push_back({.value = temp, .from = from, .to = to});
        }
    }

    void note_access(const Instruction& instruction, Point point) {
        if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            compare(*call, point);
            for (const flow::Argument& argument : call->arguments) {
                if (argument.mode == flow::ArgumentMode::edit) {
                    edit(argument.value, point, span_of(argument.value));
                }
                if (roots_.get().storing(argument.value).source) {
                    handovers_.push_back({.value = argument.value, .stored = true});
                    handed_at_.push_back(point);
                }
            }
        } else if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
            if (const auto* temp = std::get_if<TempId>(&store->place.root)) {
                edit(*temp, point, instruction.span);
                hand_over(store->value, std::nullopt, point);
            } else {
                const LocalId local = std::get<LocalId>(store->place.root);
                accesses_.push_back({.point = point,
                                     .root = Roots::storage(local),
                                     .kind = AccessKind::edit,
                                     .span = instruction.span,
                                     .path = roots_.get().path_of(store->place)});
                hand_over(store->value, local, point);
            }
        } else if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
            // Where the function is left, only its result goes on, which is judged as it is given.
            // So is what outlives a temporary, one that a match gives included.
            const auto* local = std::get_if<LocalId>(&end->item);
            if (local != nullptr && !is_passing(graph_.get().locals[local->index].kind) &&
                !graph_.get().blocks[point.block].chain) {
                reads_.push_back({.point = point,
                                  .root = Roots::storage(*local),
                                  .kind = AccessKind::end,
                                  .span = instruction.span});
            }
        } else if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            note_read(*read, instruction.span, point);
        } else if (const auto* init = std::get_if<flow::Init>(&instruction.data);
                   init != nullptr && init->value &&
                   !is_passing(graph_.get().locals[init->local.index].kind)) {
            form(*init->value, point);
            const bool returned =
                graph_.get().locals[init->local.index].kind == flow::LocalKind::result;
            hand_over(*init->value, returned ? std::nullopt : std::optional{init->local}, point,
                      returned);
        }
    }

    void hand_over(TempId value, std::optional<LocalId> into, Point point, bool returned = false) {
        if (roots_.get().held(value).views != HoldSet{}) {
            handovers_.push_back({.value = value, .into = into, .returned = returned});
            handed_at_.push_back(point);
        }
    }

    // A read of a range of a ViewMut is one of the binding that the ViewMut is in, at its name. The
    // range is a ViewMut too, which borrows that binding to edit whatever is done with it.
    void note_range_read(const flow::Read& read, TempId range, Point point) {
        const Instruction& made = instruction_at(graph_, made_at(range));
        if (!only_reads(read.access) || !std::holds_alternative<flow::Subview>(made.data) ||
            roots_.get().kind_of(graph_.get().temps[range.index].type) != TypeKind::view_mut) {
            return;
        }
        for (const Hold& hold : roots_.get().holds(roots_.get().held(range).lends)) {
            if (!hold.named) {
                reads_.push_back({.point = point,
                                  .root = hold.root,
                                  .kind = AccessKind::read,
                                  .span = hold.formed,
                                  .path = hold.path});
            }
        }
    }

    // Any other read of a temporary is of what was read, or borrowed to edit, as it was made.
    void note_read(const flow::Read& read, Span span, Point point) {
        if (const auto* temp = std::get_if<TempId>(&read.place.root)) {
            note_range_read(read, *temp, point);
            return;
        }
        const auto* local = std::get_if<LocalId>(&read.place.root);
        if (local == nullptr) {
            return;
        }
        switch (read.access) {
            case flow::Access::copy:
            case flow::Access::borrow_read:
            case flow::Access::view_read:
                reads_.push_back({.point = point,
                                  .root = Roots::storage(*local),
                                  .kind = AccessKind::read,
                                  .span = span,
                                  .path = roots_.get().path_of(read.place)});
                break;
            case flow::Access::move:
                // What is refused where it stands moves nothing.
                if (read.place.projections.empty() && !rules_.rejected(read, span)) {
                    accesses_.push_back({.point = point,
                                         .root = Roots::storage(*local),
                                         .kind = AccessKind::take,
                                         .span = span});
                }
                break;
            case flow::Access::borrow_edit:
            case flow::Access::view_edit:
                // The edit is made by what takes it. Where that is a range which is only read, so
                // is the read.
            case flow::Access::transfer_open:
            case flow::Access::access_open:
                break;
        }
    }

    // A binding or a result that is given a ViewMut of an owner edits it, where the ViewMut is
    // formed. One that a call gives was formed for the call, which is the edit.
    void form(TempId value, Point point) {
        if (roots_.get().kind_of(graph_.get().temps[value.index].type) != TypeKind::view_mut) {
            return;
        }
        for (const Hold& hold : roots_.get().holds(roots_.get().held(value).views)) {
            if (!hold.named && !hold.edited) {
                accesses_.push_back({.point = point,
                                     .root = hold.root,
                                     .kind = AccessKind::edit,
                                     .span = hold.formed,
                                     .by = value,
                                     .path = hold.path});
            }
        }
    }

    void edit(TempId temp, Point point, Span span) {
        each_hold(temp, [this, temp, point, span](const Hold& hold) {
            accesses_.push_back({.point = point,
                                 .root = hold.root,
                                 .kind = AccessKind::edit,
                                 .span = span,
                                 .by = temp,
                                 .path = hold.path});
        });
    }

    // Finds the first argument before each one that it conflicts with.
    void compare(const flow::CallInstr& call, Point point) {
        if (call.arguments.size() < 2 || std::ranges::none_of(call.arguments, edits)) {
            return;
        }
        std::map<RootId, Before> before;
        for (const flow::Argument& argument : call.arguments) {
            if (const std::optional<Clash> clash = clash_of(argument, before, point)) {
                clashes_.push_back(*clash);
            }
            note_before(argument, before);
        }
    }

    // What the arguments of one root before another one hold of it.
    struct Before {
        std::optional<TempId> any;
        std::optional<TempId> editing;
        Passed all;
        Passed edited;
    };

    [[nodiscard]] static bool edits(const flow::Argument& argument) noexcept {
        return argument.mode == flow::ArgumentMode::edit;
    }

    [[nodiscard]] std::optional<Clash> clash_of(const flow::Argument& argument,
                                                const std::map<RootId, Before>& before,
                                                Point point) const {
        const Paths& paths = roots_.get().paths();
        std::optional<Clash> clash;
        each_hold(argument.value, [&](const Hold& hold) {
            const auto known = before.find(hold.root);
            if (known == before.end()) {
                return;
            }
            const auto& other = edits(argument) ? known->second.any : known->second.editing;
            if (!other) {
                return;
            }
            // Conservative only if it splits from each of those that it may conflict with. The
            // whole root splits from nothing.
            const bool apart = hold.path != PathId{} &&
                               !overlaps(edits(argument) ? known->second.all : known->second.edited,
                                         paths, hold.path);
            if (clash) {
                clash->conservative = clash->conservative && apart;
                return;
            }
            clash = Clash{.first = span_of(*other),
                          .second = span_of(argument.value),
                          .access = edits(argument) ? span_of(argument.value) : hold.formed,
                          .root = hold.root,
                          .call = point,
                          .conservative = apart};
        });
        return clash;
    }

    void note_before(const flow::Argument& argument, std::map<RootId, Before>& before) const {
        each_hold(argument.value, [&](const Hold& hold) {
            Before& known = before[hold.root];
            known.any = known.any.value_or(argument.value);
            if (edits(argument)) {
                known.editing = known.editing.value_or(argument.value);
            }
            if (roots_.get().classify() == Classify::yes) {
                note_passed(known.all, roots_.get().paths(), hold.path);
                if (edits(argument)) {
                    note_passed(known.edited, roots_.get().paths(), hold.path);
                }
            }
        });
    }

    [[nodiscard]] Span span_of(TempId temp) const { return graph_.get().temps[temp.index].span; }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<Roots> roots_;
    MoveRules rules_;
    std::vector<Access> accesses_;
    std::vector<Access> reads_;  // and the ends
    std::vector<Handover> handovers_;
    std::vector<Point> handed_at_;    // by handover
    std::vector<std::size_t> first_;  // by block, and one more: the place of its first access
    std::vector<Loan> loans_;
    std::vector<Clash> clashes_;
    std::vector<Point> made_;  // by TempId: where it is made
};

// ----- What each loan covers -----

// Finds the innermost loan that each access is under. The state is kept from batch to batch, and
// only what a batch wrote is cleared. Each loan of a batch has one bit.
class Cover {
public:
    static constexpr std::size_t kBatch = 64;

    Cover(const Edges& edges, const Scan& scan, const Roots& roots)
        : edges_{edges}, scan_{scan}, roots_{roots}, blocks_(edges.successors.size()),
          lent_(roots.count()), under_(scan.accesses().size()),
          overlapped_(scan.accesses().size()) {}

    // At most kBatch loans, none of which starts before one of an earlier batch.
    void run(std::span<const Loan> batch) {
        for (std::size_t at = 0; at < batch.size(); ++at) {
            state_of(batch[at].from.block).starts |= bit(at);
            state_of(batch[at].to.block).ends |= bit(at);
        }
        for (std::size_t at = 0; at < batch.size(); ++at) {
            if (batch[at].from.block != batch[at].to.block) {
                spread(batch[at].to.block, bit(at));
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

    // By the place of the access.
    [[nodiscard]] std::span<const std::optional<Loan>> found() const noexcept { return under_; }

    // Whether some loan that the access of a field is under is of a path that does not split from
    // it.
    [[nodiscard]] bool overlapped(std::size_t at) const { return overlapped_[at]; }

private:
    struct State {
        std::uint64_t starts{};  // the loan is made in the block
        std::uint64_t ends{};    // what it is for is in the block
        std::uint64_t passed{};  // the loan goes on past the end of the block
        std::uint64_t fresh{};   // of these, the ones that are not spread yet
    };

    [[nodiscard]] static constexpr std::uint64_t bit(std::size_t at) noexcept {
        return std::uint64_t{1} << at;
    }

    [[nodiscard]] State& state_of(std::uint32_t block) {
        State& state = blocks_[block];
        if ((state.starts | state.ends | state.passed) == 0) {
            touched_.push_back(block);
        }
        return state;
    }

    // Each loan crosses each edge once, and none goes back past where it is made.
    void spread(std::uint32_t to, std::uint64_t loans) {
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

    // Notes the loans of each root, and gives the roots. Loans that share a set visit it once.
    [[nodiscard]] std::vector<RootId> lend(std::span<const Loan> batch) {
        std::map<HoldSet, std::uint64_t> sets;
        for (std::size_t at = 0; at < batch.size(); ++at) {
            const Held held = roots_.get().held(batch[at].value);
            sets[held.views] |= bit(at);
            sets[held.lends] |= bit(at);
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

    // Of the instructions of the block, those from the first to before the second are under some
    // loan.
    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    range_of(const State& state, std::span<const Loan> batch) {
        std::uint32_t from = std::numeric_limits<std::uint32_t>::max();
        std::uint32_t to = 0;
        if (((state.passed | state.ends) & ~state.starts) != 0) {
            from = 0;
        }
        if (state.passed != 0) {
            to = std::numeric_limits<std::uint32_t>::max();
        }
        for (std::size_t at = 0; at < batch.size(); ++at) {
            if ((state.starts & bit(at)) != 0) {
                from = std::min(from, batch[at].from.at + 1);
            }
            if ((state.ends & bit(at)) != 0) {
                to = std::max(to, batch[at].to.at);
            }
        }
        return {from, to};
    }

    void match(std::uint32_t block, std::span<const Loan> batch) {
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
                const std::size_t place =
                    first + static_cast<std::size_t>(access - accesses.begin());
                under_[place] = batch[*loan];
                if (access->path != PathId{} && !overlapped_[place]) {
                    overlapped_[place] = overlaps_any(loans, state, *access, batch);
                }
            }
        }
    }

    // Whether one of the loans that the access is under is of a path that does not split from its.
    [[nodiscard]] bool overlaps_any(std::uint64_t loans, const State& state, const Access& access,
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
            loans &= bit(*loan) - 1;
        }
        return false;
    }

    // The last of the loans that the instruction at that place in the block is under.
    [[nodiscard]] static std::optional<std::size_t> innermost(std::uint64_t loans,
                                                              const State& state, std::uint32_t at,
                                                              std::span<const Loan> batch) {
        while (loans != 0) {
            const auto last = static_cast<std::size_t>(std::bit_width(loans)) - 1;
            const bool made = (state.starts & bit(last)) == 0 || batch[last].from.at < at;
            const bool lasts = (state.passed & bit(last)) != 0 || at < batch[last].to.at;
            if (made && lasts) {
                return last;
            }
            loans &= ~bit(last);
        }
        return std::nullopt;
    }

    std::reference_wrapper<const Edges> edges_;
    std::reference_wrapper<const Scan> scan_;
    std::reference_wrapper<const Roots> roots_;
    std::vector<State> blocks_;           // by BlockId
    std::vector<std::uint32_t> touched_;  // the blocks whose state is not empty
    std::vector<std::uint64_t> lent_;     // by RootId: the loans of the batch that hold it
    std::vector<std::optional<Loan>> under_;
    std::vector<bool> overlapped_;  // by the place of the access
    std::priority_queue<std::uint32_t> waiting_;
};

// ----- Where each conflict is reported -----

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
    std::ranges::sort(operands, {}, place);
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

// An access and the loan that it is under.
struct Nested {
    Access access;
    Loan loan;
    Span operand{};
    bool conservative{};
};

// By the instructions that the loans are for, whose operands are then listed once.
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
    std::ranges::stable_sort(nested, {}, [](const Nested& conflict) {
        return std::pair{conflict.loan.to.block, conflict.loan.to.at};
    });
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

// ----- What is reported -----

[[nodiscard]] std::string name_of(const Graph& graph, const Roots& roots, RootId id) {
    const Root root = roots.root(id);
    if (root.kind == RootKind::local && !graph.locals[root.index].name.empty()) {
        return std::format("`{}`", graph.locals[root.index].name);
    }
    return "this value";
}

// Of two reports of one access, the one with the lower rank stays (ADR 0019).
[[nodiscard]] int rank_of(DiagnosticCode code) {
    constexpr std::array kOrder{
        analysis::detail::kViewedOwner,      analysis::detail::kUseAfterMove,
        analysis::detail::kOutlivedOwner,    analysis::detail::kOtherOrigin,
        analysis::detail::kReadUnderViewMut, analysis::detail::kConflictingAccess};
    return static_cast<int>(std::ranges::find(kOrder, code) - kOrder.begin());
}

class Reports {
public:
    Reports(const Graph& graph, const names::Resolution& resolution, const Roots& roots)
        : graph_{graph}, resolution_{resolution}, roots_{roots} {}

    // An access that a live view blocks, by its place among them.
    void add(const Access& blocked, std::size_t at, bool conservative) {
        found_.push_back({.violation = {.code = blocked.kind == AccessKind::read
                                                    ? analysis::detail::kReadUnderViewMut
                                                    : analysis::detail::kViewedOwner,
                                        .at = blocked.span,
                                        .message = {},
                                        .related = {},
                                        .conservative = conservative,
                                        .live_view = at},
                          .root = blocked.root});
    }

    // A view that outlives its owner, by its place among them.
    void add_late(Span span, Span access, RootId owner, std::size_t at) {
        found_.push_back({.violation = {.code = analysis::detail::kOutlivedOwner,
                                        .at = span,
                                        .message = {},
                                        .related = {},
                                        .access = access,
                                        .live_view = at},
                          .root = owner});
    }

    // A returned view of another parameter than the origin, by its place among those.
    void add_other(Span span, Span access, RootId owner, std::size_t at, bool conservative) {
        found_.push_back({.violation = {.code = analysis::detail::kOtherOrigin,
                                        .at = span,
                                        .message = {},
                                        .related = {},
                                        .access = access,
                                        .conservative = conservative,
                                        .live_view = at},
                          .root = owner});
    }

    void add(const Clash& clash) {
        found_.push_back(
            {.violation = {.code = analysis::detail::kConflictingAccess,
                           .at = clash.second,
                           .message = std::format("two arguments of {} use {}, and one of them may "
                                                  "change it",
                                                  callee_at(clash.call).value_or("a call"),
                                                  name_of(graph_, roots_, clash.root)),
                           .related = {{.span = clash.first,
                                        .message = "the other argument is here"}},
                           .access = clash.access,
                           .conservative = clash.conservative},
             .root = clash.root});
    }

    void add(const Nested& nested) {
        const Access& access = nested.access;
        const std::optional<std::string> callee = callee_at(nested.loan.to);
        // A take argument itself is one of two arguments of the call, and a field is judged as an
        // argument is (ADR 0019). A move inside an operand is a use of a value that is gone when
        // the instruction needs it.
        const bool takes_operands = callee || std::holds_alternative<flow::Aggregate>(
                                                  instruction_at(graph_, nested.loan.to).data);
        const bool argument = takes_operands && place(nested.operand) == place(access.span);
        const bool takes = access.kind == AccessKind::take;
        const std::string_view done = takes ? "moved" : "edited";
        Violation violation{
            .code = takes && !argument ? analysis::detail::kUseAfterMove
                                       : analysis::detail::kConflictingAccess,
            .at = nested.operand,
            .message = std::format("{} is {} while it is lent",
                                   name_of(graph_, roots_, access.root), done),
            .related = {{.span = graph_.get().temps[nested.loan.value.index].span,
                         .message = callee ? std::format("lent here, to {}", *callee)
                                           : std::string{"lent here"}}},
            .access = access.span,
            .conservative = nested.conservative};
        if (place(nested.operand) != place(access.span)) {
            violation.related.push_back(
                {.span = access.span, .message = std::format("{} here", done)});
        }
        found_.push_back({.violation = std::move(violation), .root = access.root});
    }

    // In source order, one for each access, the first in rank and then the first that was added,
    // and one for the accesses of one root that are reported alike. What stands for several is
    // conservative only if each of them is.
    [[nodiscard]] std::vector<Violation> take() {
        std::ranges::stable_sort(
            found_, {}, [](const Report& report) { return rank_of(report.violation.code); });
        keep_one_for_each([](const Report& report) {
            return place(report.violation.access.value_or(report.violation.at));
        });
        drop_old_values();
        keep_one_for_each([](const Report& report) {
            return std::tuple{report.violation.at.begin, report.violation.at.end,
                              report.violation.code, report.root};
        });
        std::vector<Violation> violations;
        std::ranges::move(found_ | std::views::transform(&Report::violation),
                          std::back_inserter(violations));
        return violations;
    }

private:
    struct Report {
        Violation violation;
        RootId root;
    };

    template <class Key> void keep_one_for_each(Key key) {
        std::ranges::stable_sort(found_, {}, key);
        for (const auto group :
             found_ | std::views::chunk_by(
                          [&key](const Report& a, const Report& b) { return key(a) == key(b); })) {
            group.front().violation.conservative = std::ranges::all_of(
                group, [](const Report& report) { return report.violation.conservative; });
        }
        const auto repeated = std::ranges::unique(found_, {}, key);
        found_.erase(repeated.begin(), repeated.end());
    }

    // A compound assignment reads the old value and writes the new one, which is one access. Its
    // place starts where the assignment does, as that of no other read does.
    void drop_old_values() {
        std::set<std::uint32_t> edits;
        for (const Report& report : found_) {
            if (report.violation.code == analysis::detail::kViewedOwner) {
                edits.insert(report.violation.at.begin);
            }
        }
        std::erase_if(found_, [&edits](const Report& report) {
            return report.violation.code == analysis::detail::kReadUnderViewMut &&
                   edits.contains(report.violation.at.begin);
        });
    }

    // The name of what is called there; none for another instruction.
    [[nodiscard]] std::optional<std::string> callee_at(Point point) const {
        const auto* call = std::get_if<flow::CallInstr>(&instruction_at(graph_, point).data);
        if (call == nullptr) {
            return std::nullopt;
        }
        const flow::Callee& callee = graph_.get().callees[call->callee.index];
        return std::format(
            "`{}`", callee.symbol
                        ? std::string_view{names::symbol(resolution_.get(), *callee.symbol).name}
                        : callee.name);
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const Roots> roots_;
    std::vector<Report> found_;
};

// ----- Which live views are of other fields -----

// By the place of the live view: whether each view that blocks its access is of a path that splits
// from that of the access. The accesses of one path are asked about together, so this takes one
// more run of the holders for each distinct field path that is refused: the counter is quadratic
// in the number of those. Without Classify::yes every path is the whole root, and nothing is run.
[[nodiscard]] std::vector<bool> apart_from_views(const Holders& holders,
                                                 std::span<const Access> accesses,
                                                 std::span<const LiveView> live) {
    std::map<PathId, std::vector<std::size_t>> by_path;
    for (std::size_t at = 0; at < live.size(); ++at) {
        const PathId path = accesses[live[at].access].path;
        if (path != PathId{}) {
            by_path[path].push_back(at);
        }
    }
    std::vector<bool> apart(live.size());
    for (const auto& [path, places] : by_path) {
        const std::vector<Access> asked =
            places |
            std::views::transform([&](std::size_t at) { return accesses[live[at].access]; }) |
            std::ranges::to<std::vector>();
        for (const std::size_t at : places) {
            apart[at] = true;
        }
        for (const LiveView& view : holders.live_at(asked, path)) {
            apart[places[view.access]] = false;
        }
    }
    return apart;
}

// ----- What outlives its owner -----

// The end of an owner's block, and the next use of a view of it.
struct Ended {
    LiveView view;
    RootId owner;
    Span end{};
    Span use{};
};

// The parts of the source where something is refused. Two of them are apart, or one is in the
// other.
class Parts {
public:
    explicit Parts(std::vector<Span> parts) : parts_{std::move(parts)} {
        std::ranges::sort(parts_, {}, &Span::begin);
        std::uint32_t last = 0;
        for (const Span part : parts_) {
            last = std::max(last, part.end);
            ends_.push_back(last);
        }
    }

    [[nodiscard]] bool contain(Span at) const {
        const auto after = std::ranges::upper_bound(parts_, at.begin, {}, &Span::begin);
        const auto before = static_cast<std::size_t>(after - parts_.begin());
        return before != 0 && ends_[before - 1] >= at.end;
    }

private:
    std::vector<Span> parts_;
    std::vector<std::uint32_t> ends_;  // the last end of a part up to each
};

// A return that uses what ended is where it is reported (reference, A view must not outlive its
// owner). Else the next use is, once for the owner, and a return after its block is not.
void keep_one_for_each_owner(const Graph& graph, const Scan& scan, std::vector<Outlived>& handed,
                             std::vector<Ended>& ended) {
    const auto span_of = [&](const Outlived& late) {
        return span_at(graph, scan.handed_at(late.handover));
    };
    const Parts lasting{handed | std::views::filter([&scan](const Outlived& late) {
                            return !scan.handovers()[late.handover].into;
                        }) |
                        std::views::transform(span_of) | std::ranges::to<std::vector>()};
    std::erase_if(ended, [&lasting](const Ended& end) { return lasting.contain(end.use); });
    std::map<RootId, Span> scopes;
    for (const Ended& end : ended) {
        scopes.emplace(end.owner, Span{.file = end.end.file,
                                       .begin = graph.locals[end.owner.index].span.begin,
                                       .end = end.end.end});
    }
    std::erase_if(handed, [&](const Outlived& late) {
        const auto scope = scopes.find(late.owner);
        return scope != scopes.end() && !contains(scope->second, span_of(late));
    });
}

// The parameter that the result is borrowed from; none for a result that is static data only.
[[nodiscard]] std::optional<LocalId> origin_of(const Graph& graph, const Analysis& analysis) {
    if (!graph.symbol) {
        return std::nullopt;
    }
    const auto found = analysis.origins.find(*graph.symbol);
    if (found == analysis.origins.end()) {
        return std::nullopt;
    }
    // self is the first of the parameters of a graph, and is not counted by an origin.
    const auto& [parameter, self] = found->second;
    const bool method = graph.locals[graph.parameters.front().index].kind == flow::LocalKind::self;
    return graph.parameters[self ? 0 : parameter + (method ? 1 : 0)];
}

}  // namespace

Loans::Loans(const Graph& graph, const Analysis& analysis, const names::Resolution& resolution,
             Classify classify)
    : graph_{graph}, analysis_{analysis}, resolution_{resolution},
      origin_{origin_of(graph, analysis)}, reached_{flow::reachable(graph)},
      edges_{edges_of(graph, reached_)}, roots_{graph, analysis, edges_, classify},
      holders_{graph, roots_, edges_} {}

std::vector<Loans::Other> Loans::others_of(std::span<const Handover> handovers,
                                           std::span<const Outlived> outlived) const {
    std::vector<LocalId> parameters;
    std::ranges::copy_if(
        graph_.get().parameters, std::back_inserter(parameters), [this](LocalId parameter) {
            return parameter != origin_ && roots_.is_lent(Roots::storage(parameter));
        });
    std::vector<Other> others;
    for (const Borrowed& borrowed : holders_.borrowed_from(parameters, handovers)) {
        if (!std::ranges::binary_search(outlived, borrowed.handover, {}, &Outlived::handover)) {
            others.push_back({.borrowed = borrowed, .conservative = false});
        }
    }
    if (others.empty() || roots_.classify() == Classify::no) {
        return others;
    }
    // What `from` could not name either is wrong whatever the signature says.
    analysis::detail::StorageFacts storage{analysis_};
    std::erase_if(parameters, [this, &storage](LocalId parameter) {
        return storage.may_lend(graph_.get().locals[parameter.index].type);
    });
    const std::vector<Borrowed> never = holders_.borrowed_from(parameters, handovers);
    for (Other& other : others) {
        other.conservative =
            !std::ranges::binary_search(never, other.borrowed.handover, {}, &Borrowed::handover);
    }
    return others;
}

std::vector<Violation> Loans::conflicts() {
    Scan scan{graph_, roots_, reached_};
    Reports reports{graph_, resolution_, roots_};
    blocked_.clear();
    late_.clear();
    const std::vector<Access> accesses = scan.take_all_accesses();
    std::vector<LiveView> live = holders_.live_at(accesses);
    const auto ends = std::ranges::stable_partition(live, [&accesses](const LiveView& view) {
        return accesses[view.access].kind != AccessKind::end;
    });
    const std::span<const LiveView> blocking{live.begin(), ends.begin()};
    const std::vector<bool> apart = apart_from_views(holders_, accesses, blocking);
    for (const auto [view, conservative] : std::views::zip(blocking, apart)) {
        reports.add(accesses[view.access], blocked_.size(), conservative);
        blocked_.push_back({.access = accesses[view.access], .holder = view.holder});
    }

    std::vector<Outlived> handed = holders_.outlived(scan.handovers());
    for (const Other& other : others_of(scan.handovers(), handed)) {
        const Handover& handover = scan.handovers()[other.borrowed.handover];
        const RootId owner = Roots::storage(other.borrowed.parameter);
        reports.add_other(span_at(graph_, scan.handed_at(other.borrowed.handover)),
                          graph_.get().temps[handover.value.index].span, owner, late_.size(),
                          other.conservative);
        late_.push_back({.owner = owner, .handover = handover});
    }
    std::vector<Ended> ended;
    for (const auto [view, use] : std::views::zip(ends, holders_.next_uses(accesses, ends))) {
        const Access& end = accesses[view.access];
        ended.push_back({.view = view, .owner = end.root, .end = end.span, .use = use});
    }
    keep_one_for_each_owner(graph_, scan, handed, ended);
    for (const Outlived& late : handed) {
        const Handover& handover = scan.handovers()[late.handover];
        const Point point = scan.handed_at(late.handover);
        const Span at = span_at(graph_, point);
        const bool stored = std::holds_alternative<flow::Store>(instruction_at(graph_, point).data);
        reports.add_late(at, stored ? at : graph_.get().temps[handover.value.index].span,
                         late.owner, late_.size());
        late_.push_back({.owner = late.owner, .handover = handover});
    }
    for (const Ended& end : ended) {
        reports.add_late(end.use, end.use, end.owner, late_.size());
        late_.push_back(
            {.owner = end.owner,
             .end = Blocked{.access = accesses[end.view.access], .holder = end.view.holder}});
    }

    for (const Clash& clash : scan.clashes()) {
        reports.add(clash);
    }
    const std::vector<Loan> loans = scan.loans();
    if (!loans.empty() && !scan.accesses().empty()) {
        Cover cover{edges_, scan, roots_};
        for (std::span<const Loan> left{loans}; !left.empty();) {
            const std::size_t size = std::min(left.size(), Cover::kBatch);
            cover.run(left.first(size));
            left = left.subspan(size);
        }
        for (const Nested& nested : nested_in(graph_, scan, cover)) {
            reports.add(nested);
        }
    }
    return reports.take();
}

std::optional<LocalId> Loans::owner_of(RootId root) const {
    const Root owner = roots_.root(root);
    return roots_.is_temporary(root) ? std::nullopt : std::optional{LocalId{.index = owner.index}};
}

void Loans::drop_moved(std::vector<Violation>& violations, std::span<const Span> moved) const {
    const auto is_late = [](const Violation& violation) {
        return violation.code == analysis::detail::kOutlivedOwner;
    };
    if (moved.empty() || std::ranges::none_of(violations, is_late)) {
        return;
    }
    const std::set<std::pair<std::uint32_t, std::uint32_t>> uses{
        std::from_range, moved | std::views::transform(place)};
    // Where each local is read by one of them.
    std::set<std::pair<LocalId, std::uint32_t>> begins;
    for (const flow::BlockId block : edges_.blocks) {
        for (const Instruction& instruction : graph_.get().blocks[block.index].instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            const auto* local = read != nullptr ? std::get_if<LocalId>(&read->place.root) : nullptr;
            if (local != nullptr && uses.contains(place(instruction.span))) {
                begins.emplace(*local, instruction.span.begin);
            }
        }
    }
    std::erase_if(violations, [&](const Violation& violation) {
        if (!is_late(violation)) {
            return false;
        }
        const Late& late = late_[*violation.live_view];
        const std::optional<LocalId> owner = owner_of(late.owner);
        if (!owner || !late.handover) {
            return false;
        }
        const Span value = graph_.get().temps[late.handover->value.index].span;
        const auto use = begins.lower_bound({*owner, value.begin});
        return use != begins.end() && use->first == *owner && use->second < value.end;
    });
}

// Where the owner is declared or made, and where the view of it is formed.
void Loans::explain_late(Violation& violation, const Late& late) const {
    const std::optional<LocalId> owner = owner_of(late.owner);
    const std::string_view name =
        owner ? graph_.get().locals[owner->index].name : std::string_view{};
    std::optional<Span> formed;
    if (late.end) {
        const Evidence evidence = holders_.evidence(late.end->access, late.end->holder);
        formed = evidence.formed;
        violation.message = std::format(
            "{} holds a view of `{}`, which ended with its block",
            evidence.name.empty() ? "this value" : std::format("`{}`", evidence.name), name);
    } else if (const std::optional<Handover>& handover = late.handover) {
        // What is late without the end of a block is handed over.
        formed = holders_.formed_at(*handover, late.owner);
        if (const std::optional<LocalId> into = handover->into) {
            violation.message =
                std::format("`{}` is given a view of a temporary, which ends with its statement",
                            graph_.get().locals[into->index].name);
        } else if (!owner) {
            violation.message = "a view of a temporary outlives the function";
        } else {
            violation.message = std::format("a view of `{}` outlives the function", name);
        }
    }
    if (owner) {
        violation.related.push_back({.span = graph_.get().locals[owner->index].span,
                                     .message = std::format("`{}` is declared here", name)});
    } else {
        const Root root = roots_.root(late.owner);
        violation.related.push_back({.span = root.kind == RootKind::temporary
                                                 ? graph_.get().temps[root.index].span
                                                 : graph_.get().locals[root.index].span,
                                     .message = "the temporary is made here"});
    }
    if (formed) {
        violation.related.push_back({.span = *formed, .message = "the view starts here"});
    }
    violation.live_view.reset();
}

// Which parameter the view is of and which it may be of, and where the view is formed, unless the
// caller formed it.
void Loans::explain_other(Violation& violation, const Late& late) const {
    const auto named = [this](LocalId local) { return graph_.get().locals[local.index].name; };
    const LocalId lent{.index = roots_.root(late.owner).index};
    violation.message =
        origin_ ? std::format("the result holds a view of `{}`, but its origin is `{}`",
                              named(lent), named(*origin_))
                : std::format("the result holds a view of `{}`, but the signature gives it no "
                              "origin",
                              named(lent));
    violation.related.push_back({.span = graph_.get().locals[lent.index].span,
                                 .message = std::format("`{}` is declared here", named(lent))});
    const std::optional<Span> formed =
        late.handover ? holders_.formed_at(*late.handover, late.owner) : std::nullopt;
    if (formed) {
        violation.related.push_back({.span = *formed, .message = "the view starts here"});
    }
    violation.live_view.reset();
}

void Loans::explain(Violation& violation) const {
    if (!violation.live_view) {
        return;
    }
    if (violation.code == analysis::detail::kOutlivedOwner) {
        explain_late(violation, late_[*violation.live_view]);
        return;
    }
    if (violation.code == analysis::detail::kOtherOrigin) {
        explain_other(violation, late_[*violation.live_view]);
        return;
    }
    const Blocked& blocked = blocked_[*violation.live_view];
    const Evidence evidence = holders_.evidence(blocked.access, blocked.holder);
    const std::string owner = name_of(graph_, roots_, blocked.access.root);
    if (blocked.access.kind == AccessKind::read) {
        violation.message = std::format("{} is read while `{}` holds an exclusive view of it",
                                        owner, evidence.name);
    } else {
        violation.message = std::format(
            "{} is {} while `{}` holds a view of it", owner,
            blocked.access.kind == AccessKind::take ? "moved" : "edited", evidence.name);
    }
    if (evidence.formed) {
        violation.related.push_back({.span = *evidence.formed, .message = "the view starts here"});
    }
    if (evidence.last) {
        violation.related.push_back(
            {.span = *evidence.last,
             .message =
                 std::format("`{}` is last used here{}", evidence.name,
                             evidence.on_later_pass ? ", on a later pass of the loop" : "")});
    } else if (evidence.binding) {
        const flow::Local& lent = graph_.get().locals[evidence.binding->index];
        violation.related.push_back(
            {.span = lent.span,
             .message =
                 std::format("the caller still has what `{}` views after the return", lent.name)});
    }
    violation.live_view.reset();
}

}  // namespace nex::analysis::ownership::detail
