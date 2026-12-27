#include "nex/pipeline.hpp"

#include "analysis/analysis.hpp"
#include "analysis/ownership/ownership.hpp"
#include "frontend/parser.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "nex/check.hpp"
#include "nex/native_path.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The exit status for a diagnostic with severity error.
constexpr int kDiagnosticStatus = 1;

// The package that the path names: a directory is a package, and anything else is one file on its
// own, so that a path that does not exist is NX0001.
[[nodiscard]] LoadedPackage load_path(std::string_view path, std::uintmax_t limit) {
    if (const std::expected<fs::path, std::error_code> native = native_path(path)) {
        std::error_code error;
        if (fs::is_directory(*native, error)) {
            return load_directory(path, *native, limit);
        }
    }
    return load_file(path, limit);
}

// What parsing every module of a package gave: the trees, and the lexical and syntax diagnostics in
// module order.
struct ParsedPackage {
    std::vector<names::ParsedModule> modules;
    std::vector<Diagnostic> diagnostics;
};

// Parses every module: at most max_errors diagnostics of each file and then the parser's note, each
// file in ascending order of offset.
[[nodiscard]] ParsedPackage parse_modules(const LoadedPackage& package, std::size_t max_errors) {
    ParsedPackage all;
    all.modules.reserve(package.modules.size());
    for (const LoadedModule& loaded : package.modules) {
        std::expected<ParseResult, SourceError> parsed =
            parse(package.map, loaded.file, max_errors);
        // Cannot happen: parse fails only for a stale or invalid FileId, and the map holds this
        // one.
        if (!parsed) {
            all.diagnostics.push_back(cannot_read(loaded.path, to_string(parsed.error())));
            continue;
        }
        std::ranges::move(parsed->diagnostics, std::back_inserter(all.diagnostics));
        all.modules.push_back(
            names::ParsedModule{.path = loaded.path, .tree = std::move(parsed->tree)});
    }
    return all;
}

[[nodiscard]] constexpr bool has_error(std::span<const Diagnostic> diagnostics) noexcept {
    return std::ranges::any_of(diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

}  // namespace

CheckRun finish(const SourceMap& map, std::span<const Diagnostic> diagnostics, bool json) {
    CheckRun run{.status = has_error(diagnostics) ? kDiagnosticStatus : 0, .out = {}, .err = {}};
    if (json) {
        run.out = render_json(map, diagnostics);
    } else {
        run.err = render_text(map, diagnostics);
    }
    return run;
}

CheckRun internal_error(std::string_view problem) {
    return CheckRun{.status = kInternalStatus,
                    .out = {},
                    .err = std::format("nex: internal error: {}\n", problem)};
}

std::expected<std::unique_ptr<Checked>, CheckRun> check_loaded(LoadedPackage loaded,
                                                               const PipelineOptions& options) {
    // Every stage reads the results of the earlier ones where they stay, inside the Checked.
    auto checked = std::make_unique<Checked>();
    checked->loaded = std::move(loaded);
    const LoadedPackage& source = checked->loaded;
    if (!source.diagnostics.empty()) {
        return std::unexpected(finish(source.map, source.diagnostics, options.json));
    }
    ParsedPackage parsed = parse_modules(source, options.max_errors);
    if (!parsed.diagnostics.empty()) {
        return std::unexpected(finish(source.map, parsed.diagnostics, options.json));
    }
    checked->package = names::make_package(std::move(parsed.modules), source.standalone);
    checked->resolution = names::resolve(source.map, checked->package, options.max_errors);
    if (has_error(checked->resolution.diagnostics)) {
        return std::unexpected(finish(source.map, checked->resolution.diagnostics, options.json));
    }
    analysis::Options analysis_options;
    analysis_options.max_diagnostics = options.max_errors;
    analysis_options.keep_constants = options.keep_constants;
    checked->analysis =
        analysis::analyze(source.map, checked->package, checked->resolution, analysis_options);
    if (has_error(checked->analysis.diagnostics)) {
        return std::unexpected(finish(source.map, checked->analysis.diagnostics, options.json));
    }
    const std::expected<std::vector<Diagnostic>, std::string> owned = analysis::ownership::check(
        source.map, checked->package, checked->resolution, checked->analysis, options.max_errors);
    if (!owned) {
        return std::unexpected(internal_error(owned.error()));
    }
    if (has_error(*owned)) {
        return std::unexpected(finish(source.map, *owned, options.json));
    }
    return checked;
}

std::expected<std::unique_ptr<Checked>, CheckRun>
check_path(std::string_view path, const PipelineOptions& options, std::uintmax_t limit) {
    return check_loaded(load_path(path, limit), options);
}

}  // namespace nex
