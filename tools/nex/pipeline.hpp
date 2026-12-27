// The stages that every command runs on a package before its own work: reading it
// (package_load.hpp), parsing it, resolving its names (nex_names) and checking its types and its
// ownership (nex_analysis). A stage runs only when the one before it reported no error.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "nex/check.hpp"
#include "nex/package_load.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string_view>

namespace nex {

// A package with no error, and what each stage found out about it. The later members are valid only
// with the earlier ones, so the four live and die together.
struct Checked {
    LoadedPackage loaded;
    names::Package package;
    names::Resolution resolution;
    analysis::Analysis analysis;  // its diagnostics hold no error
};

struct PipelineOptions {
    // The most diagnostics to report (0: all): lexical and syntax diagnostics per file, and those
    // of each later stage for the whole package.
    std::size_t max_errors{kDefaultMaxDiagnostics};
    bool json{};            // a failed check is the JSON document, and not text
    bool keep_constants{};  // fills Analysis::constants, which only lowering reads
};

// Checks the package that the path names: a directory is a package, and anything else is one file
// on its own. A file larger than limit bytes gets NX0002 and is not read. The error is the finished
// run of a package that is not to be used further: its diagnostics with their status, or
// kInternalStatus. The result is on the heap, so that a pointer or view into it stays valid when
// the owner is moved.
[[nodiscard]] std::expected<std::unique_ptr<Checked>, CheckRun>
check_path(std::string_view path, const PipelineOptions& options, std::uintmax_t limit);

// What check_path does after it reads the package.
[[nodiscard]] std::expected<std::unique_ptr<Checked>, CheckRun>
check_loaded(LoadedPackage loaded, const PipelineOptions& options);

// The status and the streams of a run that ends with these diagnostics: the JSON document on
// standard output, or the text on standard error. The status is 1 when one of them is an error.
[[nodiscard]] CheckRun finish(const SourceMap& map, std::span<const Diagnostic> diagnostics,
                              bool json);

// A run that a fault of this compiler ended, and not one of the package.
[[nodiscard]] CheckRun internal_error(std::string_view problem);

}  // namespace nex
