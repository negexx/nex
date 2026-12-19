// The printed forms of a resolved package (slice 4 spec, Printed forms): the public interface and
// the dependency graph. Both are text for people and tests, and neither is a stable format yet.
#pragma once

#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <string>

namespace nex::names {

// Both require a resolution with no error diagnostic. Each line of the text ends with LF, the
// last one too.

// Each module by path, then its public items in source order, their public members, and each impl
// of a public interface for a public type.
[[nodiscard]] std::string render_interface(const SourceMap& map, const Package& package,
                                           const Resolution& resolution);

// One line for each module by path, with the modules it imports, sorted and without repeats.
[[nodiscard]] std::string render_dependencies(const Package& package, const Resolution& resolution);

}  // namespace nex::names
