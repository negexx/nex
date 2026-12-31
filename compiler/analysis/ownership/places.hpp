// What may not be moved: a part of a value, and what the function does not own (reference,
// Implicit transfer sites, Partial moves, and Bounds-checked indexing and get; ADR 0017). And what
// may not hold a view in a body (ADR 0019). Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nex::analysis::ownership::detail {

// What the checker and the cleanup of a body know of moving a field out of its value (ADR 0055).
// Both take it from field_moves_of, so that they cannot disagree. It has no default on purpose.
struct FieldMoves {
    // Whether a field move is allowed, and has a state of its own. Only tests set it, until the
    // cleanup of such a state exists.
    bool tracked;
    // The types of the structs with a drop block, out of which no field moves.
    std::span<const TypeRef> with_drop_block;
};

// Those of the compiler. No struct has a drop block yet.
[[nodiscard]] constexpr FieldMoves field_moves_of(const Analysis& /*analysis*/) noexcept {
    return {.tracked = false, .with_drop_block = {}};
}

// A field of a local that is moved out of it. The name is that of the field, which is all that the
// graph says of one whose type is open.
struct MovedField {
    flow::LocalId local;
    std::string_view field;
};

// The rules for the moves of one graph, which verifies and must outlive them. Made in one pass.
class MoveRules {
public:
    MoveRules(const flow::Graph& graph, FieldMoves fields);

    // What the read breaks, reported at the span, when it moves what may not be moved.
    [[nodiscard]] std::optional<Violation> rejected(const flow::Read& read, Span at) const;

    // The field that the read moves out of a local that owns its value, where that is allowed and
    // fields have a state of their own. Such a move is not rejected, and leaves the local held.
    [[nodiscard]] std::optional<MovedField> field_move(const flow::Read& read) const;

    [[nodiscard]] bool tracks_fields() const noexcept { return fields_.tracked; }

private:
    // The field that the read moves out of a local that owns its value, drop block or not.
    [[nodiscard]] std::optional<MovedField> owned_field(const flow::Read& read) const;
    [[nodiscard]] bool has_drop_block(flow::LocalId local) const;
    [[nodiscard]] bool is_loan(const flow::Root& root) const;
    // Whether it is a parameter, or self, that the caller lends.
    [[nodiscard]] bool is_lent(const flow::Root& root) const;
    // The code for the whole of what a loan borrows.
    [[nodiscard]] DiagnosticCode code_of_loan(flow::Root root) const;

    std::reference_wrapper<const flow::Graph> graph_;
    FieldMoves fields_;
    // By TempId: the place that a loan borrows. None for a subview, and for what is no loan.
    std::vector<std::optional<std::reference_wrapper<const flow::Place>>> borrowed_;
};

// The arrays of views that are not static data, in the blocks that are reached (NX0208), each where
// it is made. Made in one pass.
[[nodiscard]] std::vector<Violation> held_views(const flow::Graph& graph, ViewTypes views,
                                                const std::vector<bool>& reached);

}  // namespace nex::analysis::ownership::detail
