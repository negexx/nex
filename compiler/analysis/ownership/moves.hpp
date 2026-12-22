// Uses of a value after it was moved (reference, Implicit transfer sites to Take arguments of
// failing calls) and moves that are not allowed (places.hpp), on one graph. Internal to
// nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace nex::analysis::ownership::detail {

struct Violation {
    DiagnosticCode code;
    Span at{};
    std::string message;
    std::vector<RelatedLocation> related;
};

struct Findings {
    std::vector<Violation> kept;  // in source order
    std::size_t left_out{};
    std::optional<Span> first_left_out;
};

// The violations of a graph that verifies. Each move is reported once: at the first use that it
// reaches in source order, or at the move itself where a loop brings it back there. A move that is
// not allowed is reported where it is, and moves nothing.
//
// At most limit are kept, and none when it is 0: kNoDiagnosticLimit is for the caller to translate.
// Rejected moves and misused values are taken together, in the order of the first bad place. A
// misused value that the limit leaves out counts once, as what it would report is not worked out.
[[nodiscard]] Findings check_moves(const flow::Graph& graph, const names::Resolution& resolution,
                                   std::size_t limit);

}  // namespace nex::analysis::ownership::detail
