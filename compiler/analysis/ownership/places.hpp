// What may not be moved: a part of a value, and what the function does not own (reference,
// Implicit transfer sites, Partial moves, and Bounds-checked indexing and get; ADR 0017). And what
// may not hold a view in a body (reference, View holders stay local; ADR 0019). Internal to
// nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/moves.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace nex::analysis::ownership::detail {

// The rules for the moves of one graph, which verifies and must outlive them. Made in one pass.
class MoveRules {
public:
    explicit MoveRules(const flow::Graph& graph);

    // What the read breaks, reported at the span, when it moves what may not be moved.
    [[nodiscard]] std::optional<Violation> rejected(const flow::Read& read, Span at) const;

private:
    [[nodiscard]] bool is_loan(const flow::Root& root) const;
    // Whether it is a parameter, or self, that the caller lends.
    [[nodiscard]] bool is_lent(const flow::Root& root) const;
    // The code for the whole of what a loan borrows.
    [[nodiscard]] DiagnosticCode code_of_loan(flow::Root root) const;

    std::reference_wrapper<const flow::Graph> graph_;
    // By TempId: the place that a loan borrows. None for a subview, and for what is no loan.
    std::vector<std::optional<std::reference_wrapper<const flow::Place>>> borrowed_;
};

// What the blocks that are reached do with views that they may not (NX0208): an array of views that
// is not static data, and a view holder that is bound other than from its struct literal, assigned,
// stored in another value or passed. Each is reported once, where the value that is used was made,
// and an assignment where it stands. Made in one pass.
[[nodiscard]] std::vector<Violation> held_views(const flow::Graph& graph, ViewTypes views,
                                                const std::vector<bool>& reached);

}  // namespace nex::analysis::ownership::detail
