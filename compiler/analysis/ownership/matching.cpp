#include "analysis/ownership/matching.hpp"

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/liveness.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/spread_order.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/compact_optional.hpp"
#include "support/rows.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::LocalId;
using flow::TempId;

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
            const Reach itself{.named = {},
                               .plain = {.all = bit_of(at), .exclusive = bit_of(at)},
                               .direct = bit_of(at)};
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
                events.push_back({.point = use, .uses = bit_of(at)});
            }
            for (const Point def : track.defs) {
                events.push_back({.point = def, .defs = bit_of(at)});
            }
        }
        std::ranges::sort(events, {}, &Event::point);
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

}  // namespace

std::vector<LiveView> match_views(const HolderGraph& nodes,
                                  std::span<const CompactOptional<std::uint32_t>> of_temp,
                                  const Roots& roots, const Edges& edges,
                                  std::span<const Access> accesses,
                                  std::optional<PathId> overlapping) {
    return Matching{nodes, of_temp, roots, edges, accesses, overlapping}.run();
}

}  // namespace nex::analysis::ownership::detail
