#include "nex/build.hpp"

#include "ir/ir.hpp"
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

constexpr std::string_view kUsageLine{
    "usage: nex build [--release] [--emit=ir|asm|llvm-ir] [-o <path>] <path>\n"};
constexpr std::string_view kOutputOption{"-o"};
constexpr std::string_view kReleaseOption{"--release"};
constexpr std::string_view kEmitOption{"--emit="};

// The forms that --emit prints in place of a file: the Nex IR, and the assembly or the LLVM IR.
enum class Emit : std::uint8_t {
    ir,
    assembly,
    llvm_ir,
};

// The value of --emit: the name of a form.
[[nodiscard]] constexpr std::optional<Emit> emit_of(std::string_view text) noexcept {
    if (text == "ir") {
        return Emit::ir;
    }
    if (text == "asm") {
        return Emit::assembly;
    }
    if (text == "llvm-ir") {
        return Emit::llvm_ir;
    }
    return std::nullopt;
}

// The arguments of one build. The paths are views of the arguments that they were parsed from.
struct Request {
    std::string_view path;
    std::optional<std::string_view> output;
    bool release{};
    std::optional<Emit> emit;
};

// Takes the option at args[at] into the request, with the value after it for -o, or gives the
// reason it cannot be taken where it stands, as one sentence. after_file says whether the file came
// first.
[[nodiscard]] std::expected<void, std::string> take_option(std::span<const std::string_view> args,
                                                           std::size_t& at, bool after_file,
                                                           Request& request) {
    const std::string_view argument = args[at];
    if (argument == kOutputOption) {
        if (request.output) {
            return std::unexpected("-o given more than once");
        }
        if (after_file) {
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
        if (after_file) {
            return std::unexpected("--release must come before the file");
        }
        request.release = true;
    } else if (argument.starts_with(kEmitOption)) {
        if (request.emit) {
            return std::unexpected("--emit given more than once");
        }
        if (after_file) {
            return std::unexpected("--emit must come before the file");
        }
        const std::string_view value = argument.substr(kEmitOption.size());
        request.emit = emit_of(value);
        if (!request.emit) {
            return std::unexpected(std::format("invalid value for --emit: '{}'", value));
        }
    } else {
        return std::unexpected(std::format("unknown option '{}'", argument));
    }
    return {};
}

// Parses the arguments after build: at most one --release, one -o with its path and one
// --emit=<form>, in any order, then the file. --emit and -o exclude each other. Any other
// arrangement fails with the reason, as one sentence.
[[nodiscard]] std::expected<Request, std::string>
parse_request(std::span<const std::string_view> args) {
    Request request;
    std::optional<std::string_view> path;
    for (std::size_t at = 0; at < args.size(); ++at) {
        const std::string_view argument = args[at];
        if (argument.starts_with('-')) {
            if (auto taken = take_option(args, at, path.has_value(), request); !taken) {
                return std::unexpected(std::move(taken.error()));
            }
        } else if (path) {
            return std::unexpected("more than one file given");
        } else {
            path = argument;
        }
    }
    if (request.emit && request.output) {
        return std::unexpected("--emit cannot be used with -o");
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

// A run that prints a form and has no error.
[[nodiscard]] CheckRun printed(std::string text) {
    return CheckRun{.status = 0, .out = std::move(text), .err = {}};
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

// The text of a path with the letters of ASCII in lower case: Windows does not look at case.
[[nodiscard]] std::string lowercase_text(const fs::path& path) {
    std::string text = utf8_path_text(path);
    std::ranges::transform(text, text.begin(), [](char letter) {
        return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
    });
    return text;
}

// The file that is written beside an output, under its name with another extension.
struct Companion {
    std::string_view output;  // what the messages call the output
    std::string_view name;    // and the file beside it
    std::string_view extension;
};

constexpr Companion kPdb{.output = "program", .name = "PDB", .extension = ".pdb"};
constexpr Companion kHeader{.output = "library", .name = "header", .extension = ".h"};

// What a build of the module writes beside its output. A program without --release has a PDB, and
// a library with exports has its C header.
[[nodiscard]] std::optional<Companion> companion_of(const ir::Module& module, bool release) {
    if (module.entry) {
        return release ? std::nullopt : std::optional{kPdb};
    }
    return module.exports.empty() ? std::nullopt : std::optional{kHeader};
}

// Why the output, or the file that comes beside it, cannot be written where it would go.
[[nodiscard]] std::optional<std::string> refusal_of(std::span<const fs::path> files,
                                                    const fs::path& output,
                                                    const std::optional<Companion>& companion) {
    if (is_one_of(files, output)) {
        return std::format("the output would replace a source: {}", utf8_path_text(output));
    }
    if (!companion) {
        return std::nullopt;
    }
    if (lowercase_text(output).ends_with(companion->extension)) {
        return std::format("the {} would be its own {}, so name it without {}: {}",
                           companion->output, companion->name, companion->extension,
                           utf8_path_text(output));
    }
    const fs::path beside = fs::path{output}.replace_extension(companion->extension);
    if (is_one_of(files, beside)) {
        return std::format("the {} would replace a source: {}", companion->name,
                           utf8_path_text(beside));
    }
    // The header includes both, so a host that looks in its folder first would not get those of C.
    if (const std::string name = lowercase_text(beside.filename());
        name == "stdint.h" || name == "stddef.h") {
        return std::format("the header would hide one of C: {}", utf8_path_text(beside));
    }
    return std::nullopt;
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
    if (request.emit == Emit::ir) {
        return printed(ir::print(lowered->module));
    }
    if (request.emit) {
        return print_native(
            lowered->module, map,
            {.path_prefix = path_prefix(request.path, checked.loaded.standalone),
             .form = *request.emit == Emit::assembly ? PrintForm::assembly : PrintForm::llvm_ir,
             .release = request.release});
    }
    // The package was read from there, so the path is one.
    const fs::path source = native_path(request.path).value_or(fs::path{});
    const bool executable = lowered->module.entry.has_value();
    std::expected<fs::path, std::string> output =
        output_of(request, source, checked.loaded, executable);
    if (!output) {
        return refused(output.error());
    }
    // Once, so that what is checked is what is written: Windows drops the dots and spaces at the
    // end of a name, and a "." behind it.
    std::error_code error;
    *output = fs::absolute(*output, error);
    if (error) {
        return refused(std::format("the output is no path: {}", error.message()));
    }
    if (const auto reason = refusal_of(checked.loaded.files, *output,
                                       companion_of(lowered->module, request.release))) {
        return refused(*reason);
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
