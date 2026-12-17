// The manifest, nex.toml: a strict subset of TOML with the [package] table and the keys name and
// source. Whatever it accepts means the same in TOML.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <expected>
#include <string>

namespace nex::names {

struct Manifest {
    std::string name;
    std::string source{"src"};
};

// Reads the manifest text of file (its path is the map's path for file). Every problem is one
// NX0003: at the line's span (line start to the byte before its LF or CR LF) or PathOnly at the
// file's path when name is missing. The first problem in line order is the one reported.
[[nodiscard]] std::expected<Manifest, Diagnostic> read_manifest(const SourceMap& map, FileId file);

}  // namespace nex::names
