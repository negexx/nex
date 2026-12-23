// The ownership rules of the reference, checked on the control-flow graphs of a package (slice 8).
#pragma once

#include "analysis/analysis.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace nex::analysis::ownership {

// The ownership errors of every body, in module path order, then source order. A callee is read
// through its signature only. At most max_diagnostics errors are kept (kNoDiagnosticLimit: all),
// and a note at the first one left out ends the list when there are more. The analysis must be one
// of this package with no error diagnostic. One graph is held at a time.
//
// Unexpected is what flow::fault_of says of a graph that does not verify: an internal error, and
// no fault of the program.
[[nodiscard]] std::expected<std::vector<Diagnostic>, std::string>
check(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
      const Analysis& analysis, std::size_t max_diagnostics);

// The errors that check gives without a limit, and how many of them only a rule that is stricter
// than the program needs causes, by cause.
struct Rejections {
    std::vector<Diagnostic> diagnostics;
    // A loan is of the whole owner, and it and the access split at different fields. This counts
    // too few: views of two fields that are united have only the path that both are part of, so an
    // access to a third field is not seen to split from them.
    std::size_t disjoint_fields{};
    // A returned view is of a parameter that is not the origin, though `from` could name each such
    // parameter that it is of (NX0205).
    std::size_t several_origins{};
};

// As check, for the same arguments. Telling the causes apart takes work that check leaves out.
[[nodiscard]] std::expected<Rejections, std::string>
count_rejections(const SourceMap& map, const names::Package& package,
                 const names::Resolution& resolution, const Analysis& analysis);

}  // namespace nex::analysis::ownership
