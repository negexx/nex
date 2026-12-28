#include "nex/build.hpp"

#include "lower/lower.hpp"
#include "nex/backend.hpp"
#include "nex/check.hpp"
#include "nex/native_path.hpp"
#include "nex/package_load.hpp"
#include "nex/pipeline.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The exit status for what is about the command and not about the source.
constexpr int kUsageStatus = 2;

constexpr std::string_view kUsageLine{"usage: nex build [--release] [-o <path>] <path>\n"};
constexpr std::string_view kOutputOption{"-o"};
constexpr std::string_view kReleaseOption{"--release"};

// The arguments of one build. The paths are views of the arguments that they were parsed from.
struct Request {
    std::string_view path;
    std::optional<std::string_view> output;
    bool release{};
};

// Parses the arguments after build: at most one --release and one -o with its path, in any order,
// then the file. Any other arrangement fails with the reason, as one sentence.
[[nodiscard]] std::expected<Request, std::string>
parse_request(std::span<const std::string_view> args) {
    Request request;
    std::optional<std::string_view> path;
    for (std::size_t at = 0; at < args.size(); ++at) {
        const std::string_view argument = args[at];
        if (argument == kOutputOption) {
            if (request.output) {
                return std::unexpected("-o given more than once");
            }
            if (path) {
                return std::unexpected("-o must come before the file");
            }
            ++at;
            if (at == args.size() || args[at].empty()) {
                return std::unexpected("missing value for -o");
            }
            request.output = args[at];
        } else if (argument == kReleaseOption) {
            if (request.release) {
                return std::unexpected("--release given more than once");
            }
            if (path) {
                return std::unexpected("--release must come before the file");
            }
            request.release = true;
        } else if (argument.starts_with('-')) {
            return std::unexpected(std::format("unknown option '{}'", argument));
        } else if (path) {
            return std::unexpected("more than one file given");
        } else {
            path = argument;
        }
    }
    if (!path) {
        return std::unexpected("missing file");
    }
    request.path = *path;
    return request;
}

[[nodiscard]] CheckRun refused(std::string_view reason) {
    return CheckRun{.status = kUsageStatus, .out = {}, .err = std::format("nex: {}\n", reason)};
}

// The name of the directory that the path leads to, also for "." and "pkg/". Empty for the root of
// a drive.
[[nodiscard]] fs::path directory_name(const fs::path& directory) {
    std::error_code error;
    const fs::path full = fs::absolute(directory, error).lexically_normal();
    return full.has_filename() ? full.filename() : full.parent_path().filename();
}

// Where the output goes, or why that cannot be told.
[[nodiscard]] std::expected<fs::path, std::string> output_of(const Request& request,
                                                             const fs::path& source,
                                                             const LoadedPackage& package,
                                                             bool executable) {
    if (request.output) {
        return native_path(*request.output).transform_error([](const std::error_code& error) {
            return std::format("the path after -o is none: {}", error.message());
        });
    }
    fs::path name{package.name};
    if (name.empty()) {
        name = package.standalone ? source.stem() : directory_name(source);
    }
    if (name.empty()) {
        return std::unexpected("the package has no name: say with -o where the output goes");
    }
    name += executable ? ".exe" : ".lib";
    return name;
}

// Whether the path leads to one of the files, however it is spelled.
[[nodiscard]] bool is_one_of(std::span<const fs::path> files, const fs::path& path) {
    std::error_code ignored;
    return fs::exists(path, ignored) && std::ranges::any_of(files, [&](const fs::path& file) {
               return fs::equivalent(file, path, ignored);
           });
}

// What stands before the paths inside the package in those of its sources: the directory of the
// package, or that of a file on its own.
[[nodiscard]] std::string path_prefix(std::string_view path, bool standalone) {
    if (!standalone) {
        return path_inside(path, "");
    }
    const std::string_view file = without_drive(path);
    // With no separator, npos + 1 is 0.
    const std::string_view name = file.substr(file.find_last_of("/\\") + 1);
    return std::string{path.substr(0, path.size() - name.size())};
}

[[nodiscard]] CheckRun build(const Request& request, std::uintmax_t limit) {
    PipelineOptions options;
    options.keep_constants = true;
    const std::expected<std::unique_ptr<Checked>, CheckRun> result =
        check_path(request.path, options, limit);
    if (!result) {
        return result.error();
    }
    const Checked& checked = **result;
    const SourceMap& map = checked.loaded.map;
    const std::expected<lower::Lowered, std::string> lowered =
        lower::lower(map, checked.package, checked.resolution, checked.analysis,
                     {.max_diagnostics = options.max_errors, .for_build = true});
    if (!lowered) {
        return internal_error(lowered.error());
    }
    if (!lowered->diagnostics.empty()) {
        return finish(map, lowered->diagnostics, false);
    }
    // The package was read from there, so the path is one.
    const fs::path source = native_path(request.path).value_or(fs::path{});
    std::expected<fs::path, std::string> output =
        output_of(request, source, checked.loaded, lowered->module.entry.has_value());
    if (!output) {
        return refused(output.error());
    }
    if (is_one_of(checked.loaded.files, *output)) {
        return refused(
            std::format("the output would replace a source: {}", utf8_path_text(*output)));
    }
    return build_native(lowered->module, map,
                        {.path_prefix = path_prefix(request.path, checked.loaded.standalone),
                         .output = std::move(*output),
                         .release = request.release});
}

}  // namespace

CheckRun run_build(std::span<const std::string_view> args, std::uintmax_t limit) {
    if (!backend_available()) {
        return refused("build needs the native backend: configure nex with the CMake preset "
                       "clang-cl-native, which sets NEX_ENABLE_LLVM=ON");
    }
    const std::expected<Request, std::string> request = parse_request(args.subspan(1));
    if (!request) {
        CheckRun run = refused(request.error());
        run.err += kUsageLine;
        return run;
    }
    return build(*request, limit);
}

}  // namespace nex
