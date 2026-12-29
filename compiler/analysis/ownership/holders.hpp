// What holds a view at each point of a graph, and which accesses to an owner a live view of it
// blocks (reference, Uses of a view, Borrow lifetime and last use, Whole-owner conflicts, and Edit
// exclusivity). Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/compact_optional.hpp"
#include "support/rows.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

enum class AccessKind : std::uint8_t { edit, take, read, end };

// One access to one root: an edit, at the call, the store or the initializer that makes it, a move,
// a read, or the end of the block that it is declared in.
struct Access {
    Point point;
    RootId root;
    AccessKind kind{};
    Span span{};
    CompactOptional<flow::TempId> by = std::nullopt;  // the operand that edits
    PathId path{};                                    // the fields of the root that are accessed
};

// Where a value is used and where it is made or replaced as a whole, each in the order of the
// blocks and in each. In these points the first instruction of a block is 1, and 0 is the start of
// the block.
struct Track {
    std::span<const Point> uses;
    std::span<const Point> defs;
};

// The point of a track for that of an instruction or a terminator.
[[nodiscard]] constexpr Point in_track(Point point) noexcept {
    return {.block = point.block, .at = point.at + 1};
}

[[nodiscard]] inline bool is_exit(const flow::Block& block) noexcept {
    return std::holds_alternative<flow::ReturnTerminator>(block.terminator);
}

// The points that are in the block, of points in order.
[[nodiscard]] inline std::span<const Point> in_block(std::span<const Point> points,
                                                     std::uint32_t block) {
    const auto found = std::ranges::equal_range(points, block, {}, &Point::block);
    return {found.begin(), found.end()};
}

// What may hold views: a temporary, a local that passes the value of an expression on, or one
// version of a binding. A temporary is one too where it is no view and only borrows what a view
// leads to, as an element of the view: it has the views that lead there. A binding has a new
// version where it is given a value, where versions of it meet, and where an element that a ViewMut
// in it leads to is given a view: that one has what the version before it holds too. What the
// caller has of the views that were stored so has versions as a binding does. Where a ViewMut
// binding is replaced by what is made of its old value, the temporaries on the way have holders of
// their own for the new version, which release the binding.
struct Holder {
    flow::Root of;   // for what the caller has, the local after the last
    bool binding{};  // it has a name in the source, and is a parameter or a binding
    // It is a View, a str, an Option or a Result of one, or a borrow to read, so it holds nothing
    // exclusively.
    bool shared{};
    bool exclusive{};  // what is formed there is a ViewMut, or an Option or a Result of one
    HoldSet formed;    // the storage that a view is formed of there
    // One more holder whose views it has, whose value is stored through a ViewMut in the binding,
    // or by a call. What ends before the place that it is stored in is refused at the store, and a
    // view of it is not held here.
    CompactOptional<std::uint32_t> stored = std::nullopt;
    // The binding of a ViewMut that is given a value made through the one it held. That one is gone
    // then, so the new version does not hold this root where it is formed here.
    CompactOptional<RootId> released = std::nullopt;
};

// The holders of a graph, and their lists, by their places. A list of its own for each would be
// most of what a large function takes.
struct HolderGraph {
    std::vector<Holder> holders;
    Rows<std::uint32_t> from;  // the holders whose views it has too
    Rows<Point> uses;
    Rows<Point> defs;
};

[[nodiscard]] inline Track track_in(const HolderGraph& nodes, std::uint32_t holder) noexcept {
    return {.uses = nodes.uses[holder], .defs = nodes.defs[holder]};
}

// Those of the locals, by LocalId, with one more for what the caller has.
struct LocalTracks {
    Rows<Point> uses;
    Rows<Point> defs;
};

[[nodiscard]] inline Track track_in(const LocalTracks& tracks, flow::LocalId local) noexcept {
    return {.uses = tracks.uses[local.index], .defs = tracks.defs[local.index]};
}

// Whether the holder has the root of the hold, which is one of what is formed there.
[[nodiscard]] inline bool keeps(const Holder& holder, const Hold& hold) noexcept {
    return hold.root != holder.released;
}

// An access, and a holder that is live there and has a view of its root, by their places.
struct LiveView {
    std::uint32_t access{};  // no graph has more accesses than it has places
    std::uint32_t holder{};
};

// What a report says of a live view.
struct Evidence {
    std::string_view name;                 // of the binding that supplies it
    std::optional<Span> formed;            // where the view starts
    std::optional<flow::LocalId> binding;  // that one
    // Its last use after the access. None where only the caller has the view later.
    std::optional<Span> last;
    bool on_later_pass{};  // which only a loop leads to
};

// A value that is given to a binding, or to what lasts longer than the function: its result, or a
// place that the caller lends.
struct Handover {
    flow::TempId value;
    std::optional<flow::LocalId> into = std::nullopt;  // the binding
    bool returned{};                                   // it is the result of the function
    bool stored{};  // it is an argument that the call may store, with what it lends too
};

// A handover, by its place, and an owner of which its value holds a view and that ends first.
struct Outlived {
    std::size_t handover{};
    RootId owner;
};

// A handover, by its place, and the first of the parameters asked about whose data its value has a
// view of.
struct Borrowed {
    std::size_t handover{};
    flow::LocalId parameter;
};

// The holders of one graph, which verifies. Made in one walk down the dominator tree, with the
// versions of a binding that meet only where it is live. What each holds is found from the edges
// between them when it is asked for, for 64 at a time, and is not kept.
class Holders {
public:
    // The arguments must outlive it.
    Holders(const flow::Graph& graph, const Roots& roots, const Edges& edges);

    // The accesses that a view blocks which a named binding supplies: each edit, move and end, and
    // each read under a ViewMut. An end is blocked by a view that nothing names too, as by the
    // value of a catch. Each has one holder, a version of a binding before any other. The
    // accesses are in the order of the blocks and in each, and so is the result. With a path, only
    // the views count whose path does not split from it.
    [[nodiscard]] std::vector<LiveView>
    live_at(std::span<const Access> accesses,
            std::optional<PathId> overlapping = std::nullopt) const;

    // For each live view, where its holder is used next: the first place in the source that a way
    // from the access leads to with no other use and no new value between.
    [[nodiscard]] std::vector<Span> next_uses(std::span<const Access> accesses,
                                              std::span<const LiveView> live) const;

    // The handovers of what ends too early, with one owner for each: a temporary that began after
    // the binding, and for what lasts longer than the function whatever the function owns or was
    // given to keep. A binding does not hold a temporary that is refused there.
    [[nodiscard]] std::vector<Outlived> outlived(std::span<const Handover> handovers) const;

    // The handovers to the result with a view of what one of the parameters lends or views. A view
    // that is stored through a ViewMut is from then on what that one views, and no other
    // parameter's. Linear in the holders, whatever the number of the parameters.
    [[nodiscard]] std::vector<Borrowed> borrowed_from(std::span<const flow::LocalId> parameters,
                                                      std::span<const Handover> handovers) const;

    // For one that live_at gives. Linear in the graph, so only for what is reported.
    [[nodiscard]] Evidence evidence(const Access& access, std::uint32_t holder) const;

    // Where the view of the owner that is handed over is formed, if a temporary on the way to the
    // value, or the value itself, forms one. Linear in the graph too.
    [[nodiscard]] std::optional<Span> formed_at(const Handover& handover, RootId owner) const;

private:
    // The holder of what is handed over, if that has views.
    [[nodiscard]] std::optional<std::uint32_t> holder_of(const Handover& handover) const;
    // Where the holder is used and made; of a binding, all its versions.
    [[nodiscard]] Track track_of(std::uint32_t holder) const;
    // Whether what the holder forms has a view that blocks the access. A read is blocked only where
    // all of the way to the holder is exclusive.
    [[nodiscard]] bool blocked_by(const Holder& holder, const Access& access, bool exclusive) const;
    [[nodiscard]] std::optional<Span> last_use(std::uint32_t holder, const Access& access) const;

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Roots> roots_;
    std::reference_wrapper<const Edges> edges_;
    HolderGraph nodes_;
    std::vector<CompactOptional<std::uint32_t>> of_temp_;  // by TempId: its holder
    // Of each argument that its call may store: the holder of what is stored, by TempId.
    std::vector<std::pair<flow::TempId, std::uint32_t>> of_stored_;
    LocalTracks tracks_;
    // By LocalId: the version that a parameter starts with, if it may hold views.
    std::vector<std::optional<std::uint32_t>> given_;
};

}  // namespace nex::analysis::ownership::detail
