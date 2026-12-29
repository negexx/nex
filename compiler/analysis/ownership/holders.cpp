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

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/handovers.hpp"
#include "analysis/ownership/matching.hpp"
#include "analysis/ownership/next_uses.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/versions.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/rows.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <queue>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::BlockId;
using flow::LocalId;
using flow::TempId;

}  // namespace

// ----- The holders of a graph -----

Holders::Holders(const flow::Graph& graph, const Roots& roots, const Edges& edges)
    : graph_{graph}, roots_{roots}, edges_{edges} {
    Versions made = versions_of(graph, roots, edges);
    nodes_ = std::move(made.nodes);
    of_temp_ = std::move(made.of_temp);
    of_stored_ = std::move(made.of_stored);
    tracks_ = std::move(made.tracks);
    given_ = std::move(made.given);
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
    return match_views(nodes_, of_temp_, roots_, edges_, accesses, overlapping);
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
    return spread_owners(nodes_, roots_, handovers, handed);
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
