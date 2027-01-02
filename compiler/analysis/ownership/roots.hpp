// What each temporary of a graph lends or views: the storage of a local, that of a temporary, or
// what a view binding was given (reference, Forming a view, and Edit exclusivity). Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis/storage.hpp"
#include "support/compact_optional.hpp"
#include "support/rows.hpp"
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
    bool exclusive{};  // it is borrowed to edit, or viewed by a ViewMut
    bool named{};      // a view that a parameter or a binding holds supplies it
    // The root is only what holds a ViewMut, or a lent binding, and does not own what is viewed.
    bool reborrowed{};
    bool edited{};  // a call that was given it to edit gave the ViewMut, and is its edit
    Span formed{};  // where it was first borrowed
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

// Where the views of a read, a range or the result of a call come from.
struct Source {
    HoldSet formed;  // the storage that a view is formed of there
    // Whether they are also those of what it reads or is a range of, or of the origin argument.
    // That of a lent binding, or of a part of one, always has those of the binding.
    bool carried{};
    // The view that leads to the place, where that is inside an element of one.
    CompactOptional<flow::TempId> through = std::nullopt;
    // Whether the place is in a lent binding, whose scrutinee it keeps lent.
    bool of_lent{};
};

// What a call may store of one of its arguments, or in it: after the call, each edit argument that
// is a ViewMut of views may hold what every other read or edit argument holds or lends. That
// follows from the signature alone.
struct Storing {
    bool target{};     // another argument may be stored in it
    bool exclusive{};  // of a target: its elements hold a ViewMut, so one may be stored
    bool source{};     // it may be stored in another argument
    bool edits{};      // of a source: the call is given it to edit, so may store a ViewMut of it
    HoldSet formed;    // of a source: the storage that a view of it is formed of there
};

// Whether the local holds the value of an expression for its statement, and has no name.
[[nodiscard]] constexpr bool is_passing(flow::LocalKind kind) noexcept {
    return kind == flow::LocalKind::join || kind == flow::LocalKind::scrutinee;
}

[[nodiscard]] constexpr bool is_shared_view(TypeKind kind) noexcept {
    return kind == TypeKind::view || kind == TypeKind::str;
}

// The roots of one graph, which verifies. Made in one pass over the blocks that are reached, in the
// order of the edges, so that what goes into the value of a match or a catch comes before its use.
// The temporaries of a chain of ranges, or of calls, share their sets. One chain does not: where
// calls that nothing names each take the ViewMut of the one before and give another, each result
// holds the temporary that its argument is in too. So these sets are quadratic in the depth of the
// nesting, which the parser limits to 256.
class Roots {
public:
    // The graph and the analysis must outlive it.
    Roots(const flow::Graph& graph, const Analysis& analysis, const Edges& edges,
          Classify classify);

    [[nodiscard]] Held held(flow::TempId temp) const { return held_[temp.index]; }

    // Of a temporary that a read, a range or a call makes.
    [[nodiscard]] Source source(flow::TempId temp) const { return sources_[temp.index]; }

    // Of an argument of a call.
    [[nodiscard]] Storing storing(flow::TempId argument) const {
        const auto found = storing_.find(argument);
        return found == storing_.end() ? Storing{} : found->second;
    }

    // Valid until a set is made, and so for as long as it is asked for from outside.
    [[nodiscard]] std::span<const Hold> holds(HoldSet set) const { return sets_[set.index]; }

    [[nodiscard]] const Paths& paths() const noexcept { return paths_; }

    [[nodiscard]] Classify classify() const noexcept { return classify_; }

    // The fields that the place starts with, where they are told apart.
    [[nodiscard]] PathId path_of(const flow::Place& place) {
        return classify_ == Classify::yes ? paths_.of(place.projections) : PathId{};
    }

    [[nodiscard]] TypeKind kind_of(TypeRef type) const;
    // That of what an Option or a Result holds, at any depth, or of any other type itself.
    [[nodiscard]] TypeKind unwrapped_kind_of(TypeRef type) const;
    // Whether a value of the type may hold a view.
    [[nodiscard]] bool has_view(TypeRef type) const;
    // Whether it is a ViewMut, or an Option of one at any depth, whose storage owns nothing that
    // can be viewed. The error of a Result may.
    [[nodiscard]] bool only_holds_view_mut(TypeRef type) const;

    [[nodiscard]] Root root(RootId id) const noexcept;
    [[nodiscard]] static RootId storage(flow::LocalId local) noexcept;
    // Every root is below it.
    [[nodiscard]] std::size_t count() const noexcept;

    // Whether it is storage that ends with its statement.
    [[nodiscard]] bool is_temporary(RootId id) const;
    // Whether it is storage that the caller lends, which outlives the call. That of a lent binding
    // is not: a view of it is one of the scrutinee too, which says so.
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
    // The storage that a view is formed of which a callee borrows from the argument. None where the
    // type of the argument has no storage, so that no view can be of it.
    [[nodiscard]] std::optional<HoldSet> lent_by(flow::TempId argument);
    // Whether it is a Result, or an Option or a Result of one at any depth, whose error may have
    // storage.
    [[nodiscard]] bool error_may_lend(TypeRef type);
    // Whether it is a ViewMut of views.
    [[nodiscard]] bool takes_views(const flow::Argument& argument) const;
    // Whether an element of the ViewMut is a ViewMut, or an Option, a Result or a view of one.
    [[nodiscard]] bool has_view_mut_elements(TypeRef type) const;
    // Notes what the call may store.
    void note_stores(const flow::CallInstr& call);
    // What the result of the call holds, from the argument that the signature borrows it from.
    [[nodiscard]] Held call(const flow::CallInstr& call, flow::TempId result);
    // The storage that the place is in.
    [[nodiscard]] HoldSet storage_at(const flow::Place& place, bool exclusive, Span at);
    // What the views at the place view.
    [[nodiscard]] HoldSet views_at(const flow::Place& place, bool exclusive, Span at);

    [[nodiscard]] HoldSet add(Hold hold);
    // The one that was added to sets_ last.
    [[nodiscard]] HoldSet last_set() const noexcept;
    // The same, each with that mark.
    [[nodiscard]] HoldSet marked(HoldSet set, bool Hold::* mark);
    [[nodiscard]] HoldSet unite(std::vector<HoldSet> sets);

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Analysis> analysis_;
    analysis::detail::StorageFacts facts_;
    Rows<Hold> sets_;                           // by HoldSet
    std::vector<Held> held_;                    // by TempId
    std::vector<Source> sources_;               // by TempId
    std::vector<bool> static_;                  // by TempId: the value of a named constant
    std::vector<std::vector<HoldSet>> joined_;  // by LocalId of a join or scrutinee: what goes in
    std::vector<std::uint32_t> begins_;         // by RootId
    std::map<flow::TempId, Storing> storing_;   // by argument, of the calls that may store
    Classify classify_;
    Paths paths_;
};

}  // namespace nex::analysis::ownership::detail
