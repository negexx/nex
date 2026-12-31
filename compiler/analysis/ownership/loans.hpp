// What is edited, moved or read while something lends or views it: a call, a write, an index or a
// spread of the same statement, or a view that a binding holds and that is used later (reference,
// Evaluation order, Edit exclusivity, and Whole-owner conflicts; ADR 0017; ADR 0019), on one graph.
// And views that outlive what they view (reference, A view must not outlive its owner, and
// Temporary owners). Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

// The conflicts of a graph that verifies. One access has at most one: NX0201 for an edit or a move
// that a live view of a named binding blocks, else NX0203 for a move inside an operand, else NX0202
// for a view that outlives what it views, else NX0205 for a returned view of another parameter than
// the origin, else NX0209 for a read that a live ViewMut blocks, else NX0204 for any other edit or
// take argument or field. The NX0203 or NX0204 of the accesses of one
// root in one operand are one, at the operand. Nothing is refused for itself.
//
// An NX0202 is at a return, a default, a binding or a store of the view, whose access is the value,
// or the store. For an owner that ends with its block it is at the next use of one view of it. An
// NX0205 is at a return, as an NX0202 is, and not where that return has an NX0202.
class Loans {
public:
    // The arguments must outlive it. The facts are those of the graph.
    Loans(const flow::Graph& graph, const Analysis& analysis, const names::Resolution& resolution,
          const GraphFacts& facts, Classify classify, FieldMoves fields);

    // Its parts refer to one another.
    Loans(const Loans&) = delete;
    Loans& operator=(const Loans&) = delete;
    Loans(Loans&&) = delete;
    Loans& operator=(Loans&&) = delete;
    ~Loans() = default;

    // All of them, in source order. An NX0201, an NX0202, an NX0205 and an NX0209 say no more than
    // where they are.
    [[nodiscard]] std::vector<Violation> conflicts();

    // Drops each NX0202 whose value has a use of the same owner among the uses of what was moved.
    void drop_moved(std::vector<Violation>& violations, std::span<const Span> moved) const;

    // Says of an NX0201, an NX0202, an NX0205 or an NX0209 what is viewed, by what, from where and
    // until where. This is linear in the graph, so it is for the violations that are kept. Changes
    // no other.
    void explain(Violation& violation) const;

private:
    // An access that a live view blocks, and the holder of the view.
    struct Blocked {
        Access access;
        std::uint32_t holder{};
    };

    // A view that outlives its owner: where it is handed over, or the end of the owner's block. Or
    // a returned view, and as the owner a parameter that is not its origin.
    struct Late {
        RootId owner;
        std::variant<Handover, Blocked> at;  // the handover, or the block that ended
    };

    // Whether the signature of the graph says `from static`.
    [[nodiscard]] bool says_static() const noexcept;
    // The local that a report names as the owner; none for a temporary.
    [[nodiscard]] std::optional<flow::LocalId> owner_of(RootId root) const;
    void explain_late(Violation& violation, const Late& late) const;
    void explain_other(Violation& violation, const Late& late) const;

    // A return of a view of a parameter or a receiver that is not the origin of the result.
    struct Other {
        Borrowed borrowed;
        bool conservative{};  // each such parameter that it has a view of could be the origin
    };

    // In order, without the returns that are refused as they give what ends too early.
    [[nodiscard]] std::vector<Other> others_of(std::span<const Handover> handovers,
                                               std::span<const Outlived> outlived) const;

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Analysis> analysis_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::optional<flow::LocalId> origin_;  // the parameter that the result is borrowed from
    std::reference_wrapper<const GraphFacts> facts_;
    FieldMoves fields_;
    Roots roots_;
    Holders holders_;
    // What live_view of a violation is a place in: of an NX0202 and an NX0205 the second.
    std::vector<Blocked> blocked_;
    std::vector<Late> late_;
};

}  // namespace nex::analysis::ownership::detail
