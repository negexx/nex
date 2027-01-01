// What a checker of one graph finds, and what the checkers share to say it. Internal to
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
#include <string_view>
#include <vector>

namespace nex::analysis::ownership::detail {

struct Violation {
    DiagnosticCode code;
    Span at{};
    std::string message;
    std::vector<RelatedLocation> related;
    // The edit, move or read itself, where that is reported at the operand around it.
    std::optional<Span> access = std::nullopt;
    // Whether only the rule that a loan is of the whole owner refuses it, as the loan and the
    // access split at different fields, or, for an NX0205, only the rule that a result has one
    // origin.
    bool conservative{};
    // Which conflict with a live view it is, or of an NX0202 or an NX0205 which returned or late
    // view, by its place among them, until it is explained.
    std::optional<std::size_t> live_view = std::nullopt;
    // Of an NX0210 or NX0211 for a field, an element or a borrowed value: the move that is refused,
    // whose place `replace` could take the value out of. It is of the graph, so it lasts only as
    // long as that.
    const flow::Read* replaceable = nullptr;
    std::optional<std::string> help = std::nullopt;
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

// Counts a violation that there is no room for, and keeps the place of the first. It is not
// keep_first: that cuts a sorted list and takes the first place that is cut, while this is told one
// place at a time, and where two begin together it keeps the one that it is told first.
inline void leave_out(Findings& findings, Span at) {
    ++findings.left_out;
    if (!findings.first_left_out || at.begin < findings.first_left_out->begin) {
        findings.first_left_out = at;
    }
}

// The name of what a call calls, as the source has it.
[[nodiscard]] inline std::string_view callee_name(const flow::Callee& callee,
                                                  const names::Resolution& resolution) {
    return callee.symbol ? std::string_view{names::symbol(resolution, *callee.symbol).name}
                         : callee.name;
}

// What the types say of views, for NX0208. The arguments must outlive it.
class ViewTypes {
public:
    ViewTypes(const TypeTable& types, flow::detail::Modes& modes) noexcept
        : types_{types}, modes_{modes} {}

    [[nodiscard]] bool holds_view(TypeRef type) const { return modes_.get().holds_view(type); }

    [[nodiscard]] bool array_of_views(TypeRef type) const {
        return types_.get().get(type).kind == TypeKind::array &&
               modes_.get().holds_view(types_.get().argument(type, 0));
    }

private:
    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<flow::detail::Modes> modes_;
};

}  // namespace nex::analysis::ownership::detail
