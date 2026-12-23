// Uses of a value after it was moved (reference, Implicit transfer sites to Take arguments of
// failing calls) and what is not allowed with a value (places.hpp), on one graph. Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace nex::analysis::ownership::detail {

struct Violation {
    DiagnosticCode code;
    Span at{};
    std::string message;
    std::vector<RelatedLocation> related;
    // The edit, move or read itself, where that is reported at the operand around it.
    std::optional<Span> access = std::nullopt;
    // Whether only the rule that a loan is of the whole owner refuses it: the loan and the access
    // split at different fields.
    bool conservative{};
    // Which conflict with a live view it is, or of an NX0202 which view that outlives its owner, by
    // its place among them, until it is explained.
    std::optional<std::size_t> live_view = std::nullopt;
};

struct Findings {
    std::vector<Violation> kept;  // in source order
    std::size_t left_out{};
    std::optional<Span> first_left_out;
    // Where each use that is refused for itself is (NX0208, NX0210, NX0211), in source order,
    // those that are left out included.
    std::vector<Span> refused;
};

// Leaves out what is kept past the limit, and counts it.
inline void keep_first(Findings& findings, std::size_t limit) {
    if (findings.kept.size() <= limit) {
        return;
    }
    findings.left_out += findings.kept.size() - limit;
    const Span cut = findings.kept[limit].at;
    if (!findings.first_left_out || cut.begin < findings.first_left_out->begin) {
        findings.first_left_out = cut;
    }
    findings.kept.erase(findings.kept.begin() + static_cast<std::ptrdiff_t>(limit),
                        findings.kept.end());
}

// What the types say of views, for NX0208. The arguments must outlive it.
class ViewTypes {
public:
    ViewTypes(const TypeTable& types, flow::detail::Modes& modes) noexcept
        : types_{types}, modes_{modes} {}

    // Whether it is a struct that holds a view.
    [[nodiscard]] bool holder(TypeRef type) const {
        return types_.get().get(type).kind == TypeKind::structure && modes_.get().holds_view(type);
    }

    [[nodiscard]] bool array_of_views(TypeRef type) const {
        return types_.get().get(type).kind == TypeKind::array &&
               modes_.get().holds_view(types_.get().argument(type, 0));
    }

private:
    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<flow::detail::Modes> modes_;
};

// The violations of a graph that verifies. Each move is reported once: at the first use that it
// reaches in source order, or at the move itself where a loop brings it back there. A move that is
// not allowed is reported where it is, and moves nothing. Without views nothing is refused for
// them.
//
// At most limit are kept, and none when it is 0: kNoDiagnosticLimit is for the caller to translate.
// Rejected moves and misused values are taken together, in the order of the first bad place. A
// misused value that the limit leaves out counts once, as what it would report is not worked out.
[[nodiscard]] Findings check_moves(const flow::Graph& graph, const names::Resolution& resolution,
                                   std::size_t limit,
                                   std::optional<ViewTypes> views = std::nullopt);

}  // namespace nex::analysis::ownership::detail
