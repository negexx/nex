// What each temporary of a graph lends or views: the storage of a local, that of a temporary, or
// what a view binding was given (reference, Forming a view, and Edit exclusivity). Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

// local: the storage of a local. temporary: that of a temporary. opaque: what the views in a
// parameter or a binding view. For a parameter that is the answer, and for a binding holders.hpp
// works it out.
enum class RootKind : std::uint8_t { local, temporary, opaque };

struct RootId {
    std::uint32_t index{};

    friend auto operator<=>(const RootId&, const RootId&) = default;
};

struct Root {
    RootKind kind{};
    std::uint32_t index{};  // of the temporary, or of the local
};

// Whether the conservative rejections are told apart, which only the counter pays for. Without it
// every path is the whole root, and nothing is conservative.
enum class Classify : bool { no, yes };

// The fields that lead from a root to what is borrowed of it, for the counter of conservative
// rejections: the conflicts themselves are of whole roots.
struct PathId {
    std::uint32_t index{};  // 0 is the whole root

    friend auto operator<=>(const PathId&, const PathId&) = default;
};

// The field paths of one graph, as a tree from the whole root. A path ends before the first
// projection that is no field.
class Paths {
public:
    [[nodiscard]] PathId of(std::span<const flow::Projection> projections);
    // The path of which each is part.
    [[nodiscard]] PathId common(PathId a, PathId b) const;
    // Whether they split at different fields, so that neither is part of the other.
    [[nodiscard]] bool disjoint(PathId a, PathId b) const;

    // Itself for the whole root.
    [[nodiscard]] PathId parent(PathId id) const { return nodes_[id.index].parent; }

private:
    struct Node {
        PathId parent;
        std::uint32_t depth{};
    };

    // The path of that many fields that is part of it.
    [[nodiscard]] PathId cut(PathId id, std::uint32_t depth) const;

    std::vector<Node> nodes_{1};
    // By the path before and the name of the field.
    std::map<std::pair<PathId, std::string_view>, PathId> children_;
};

// One root that a temporary holds.
struct Hold {
    RootId root;
    // Of holds that are united, the path of which each is part.
    PathId path{};
    bool exclusive{};   // it is borrowed to edit, or viewed by a ViewMut
    bool named{};       // a view that a parameter or a binding holds supplies it
    bool reborrowed{};  // the root is only what holds a ViewMut, and does not own what is viewed
    Span formed{};      // where it was first borrowed
};

// A set of holds, in the order of their roots and with each root once.
struct HoldSet {
    std::uint32_t index{};  // 0 is the empty set

    friend auto operator<=>(const HoldSet&, const HoldSet&) = default;
};

// What a temporary views goes with its value, as into a binding. What it lends is only borrowed for
// the statement: an owner that is passed, or the binding of a ViewMut that is passed or indexed.
struct Held {
    HoldSet views;
    HoldSet lends;
};

// Where the views of a read or a range come from.
struct Source {
    HoldSet formed;  // the storage that a view is formed of there
    bool carried{};  // whether they are also those of what it reads, or is a range of
    // The view that leads to the place, where that is inside an element of one.
    std::optional<flow::TempId> through = std::nullopt;
};

// Whether the local holds the value of an expression for its statement, and has no name.
[[nodiscard]] constexpr bool is_passing(flow::LocalKind kind) noexcept {
    return kind == flow::LocalKind::join || kind == flow::LocalKind::scrutinee;
}

[[nodiscard]] constexpr bool is_shared_view(TypeKind kind) noexcept {
    return kind == TypeKind::view || kind == TypeKind::str;
}

// Whether it is a struct with a view in it.
[[nodiscard]] bool is_view_holder(const Analysis& analysis, TypeRef type);

// The roots of one graph, which verifies. Made in one pass over the blocks that are reached, in the
// order of the edges, so that what goes into the value of a match or a catch comes before its use.
// The temporaries of a chain of ranges share their sets. The result of a call holds nothing yet.
class Roots {
public:
    // The graph and the analysis must outlive it.
    Roots(const flow::Graph& graph, const Analysis& analysis, const Edges& edges,
          Classify classify);

    [[nodiscard]] Held held(flow::TempId temp) const { return held_[temp.index]; }

    // Of a temporary that a read or a range makes.
    [[nodiscard]] Source source(flow::TempId temp) const { return sources_[temp.index]; }

    [[nodiscard]] std::span<const Hold> holds(HoldSet set) const { return sets_[set.index]; }

    [[nodiscard]] const Paths& paths() const noexcept { return paths_; }

    [[nodiscard]] Classify classify() const noexcept { return classify_; }

    // The fields that the place starts with, where they are told apart.
    [[nodiscard]] PathId path_of(const flow::Place& place) {
        return classify_ == Classify::yes ? paths_.of(place.projections) : PathId{};
    }

    [[nodiscard]] TypeKind kind_of(TypeRef type) const;
    // Whether a value of the type may hold a view.
    [[nodiscard]] bool has_view(TypeRef type) const;

    [[nodiscard]] Root root(RootId id) const noexcept;
    [[nodiscard]] static RootId storage(flow::LocalId local) noexcept;
    // Every root is below it.
    [[nodiscard]] std::size_t count() const noexcept;

    // What the views in a take parameter view, which cannot be returned. Empty for another local.
    [[nodiscard]] HoldSet given(flow::LocalId local) const { return given_[local.index]; }

    // Whether it is storage that ends with its statement.
    [[nodiscard]] bool is_temporary(RootId id) const;
    // Whether it is storage that the caller lends, which outlives the call.
    [[nodiscard]] bool is_lent(RootId id) const;

    // Of two whose scopes hold one point, the one with the higher number begins later and ends
    // first. 0 is before the body.
    [[nodiscard]] std::uint32_t begins(RootId id) const { return begins_[id.index]; }

private:
    // The kind of the type of what is at the place, where the graph and the declarations say it.
    [[nodiscard]] std::optional<TypeKind> kind_at(const flow::Place& place) const;
    // The temporary that the place is an element of, where that is a view.
    [[nodiscard]] std::optional<flow::TempId> viewed_by(const flow::Place& place) const;

    [[nodiscard]] RootId storage(flow::TempId temp) const noexcept;
    [[nodiscard]] RootId viewed(flow::LocalId local) const noexcept;

    void note(const flow::Instruction& instruction);
    void note_begin(const flow::Instruction& instruction, std::uint32_t at);
    [[nodiscard]] Held read(const flow::Read& read, Span at);
    [[nodiscard]] Held range(const flow::Subview& range, Span at);
    // The storage that the place is in.
    [[nodiscard]] HoldSet storage_at(const flow::Place& place, bool exclusive, Span at);
    // What the views at the place view.
    [[nodiscard]] HoldSet views_at(const flow::Place& place, bool exclusive, Span at);

    [[nodiscard]] HoldSet add(Hold hold);
    [[nodiscard]] HoldSet unite(std::vector<HoldSet> sets);

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Analysis> analysis_;
    std::vector<std::vector<Hold>> sets_;       // by HoldSet
    std::vector<Held> held_;                    // by TempId
    std::vector<Source> sources_;               // by TempId
    std::vector<std::vector<HoldSet>> joined_;  // by LocalId of a join or scrutinee: what goes in
    std::vector<HoldSet> given_;                // by LocalId
    std::vector<std::uint32_t> begins_;         // by RootId
    Classify classify_;
    Paths paths_;
};

}  // namespace nex::analysis::ownership::detail
