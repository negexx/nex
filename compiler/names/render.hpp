// The printed forms of a resolved package (slice 4 spec, Printed forms): the public interface and
// the dependency graph. Both are text for people and tests, and neither is a stable format yet.
#pragma once

#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace nex::names {

// The parameter that a returned view is borrowed from: the receiver where self is set.
struct PrintedOrigin {
    std::uint32_t parameter{};  // in the order written
    bool self{};
    bool static_data{};  // a view of static data, which borrows from nothing
};

// The origin of the signature at a site of a module (a function or an interface signature), or
// nullopt where there is none to print. Names are resolved before origins are known, so the caller
// gives it.
using OriginOf = std::function<std::optional<PrintedOrigin>(ModuleId, SymbolSite)>;

// Both require a resolution with no error diagnostic. Each line of the text ends with LF, the
// last one too.

// Each module by path, then its public items in source order, their public members, and each impl
// of a public interface for a public type. With `origin_of` each signature prints the origin it
// gives, inferred ones included; without it, the written `from`.
[[nodiscard]] std::string render_interface(const SourceMap& map, const Package& package,
                                           const Resolution& resolution,
                                           const OriginOf& origin_of = {});

// One line for each module by path, with the modules it imports or relies on for an impl, sorted
// and without repeats. impl_edges holds (from, to) pairs, which only the type checker knows.
[[nodiscard]] std::string
render_dependencies(const Package& package, const Resolution& resolution,
                    std::span<const std::pair<ModuleId, ModuleId>> impl_edges = {});

}  // namespace nex::names
