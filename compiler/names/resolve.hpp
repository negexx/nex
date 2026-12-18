// Name resolution of a package (slice 4 spec, Check stages 3 to 7).
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>

namespace nex::names {

// Stages 3 to 7 of the spec. The trees of the package must be parses of files of map with no
// diagnostic. max_diagnostics as for parse: kNoDiagnosticLimit keeps all; when some are left out,
// one NX0105 note (severity note, "N further errors were not reported", "1 further error was not
// reported") at the first one left out ends the list.
[[nodiscard]] Resolution resolve(const SourceMap& map, const Package& package,
                                 std::size_t max_diagnostics = kDefaultMaxDiagnostics);

}  // namespace nex::names
