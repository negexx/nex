#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax_codes.hpp"
#include "ir/ir.hpp"
#include "llvm/native.hpp"
#include "nex/backend.hpp"
#include "nex/check.hpp"
#include "nex/link.hpp"
#include "nex/native_path.hpp"
#include "nex/pipeline.hpp"
#include "nex/process.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The status of a build that the package or the system stops.
constexpr int kFailedStatus = 1;

// A library records the name of the object, so it is the same for every package.
constexpr std::string_view kObjectName{"package.obj"};
constexpr std::string_view kRuntimeName{"nex_rt.lib"};

// The first ones up to the limit of a run, with the note of the other stages where some are left
// out.
[[nodiscard]] std::vector<Diagnostic> limited(std::vector<Diagnostic> found) {
    if (found.size() <= kDefaultMaxDiagnostics) {
        return found;
    }
    const std::size_t more = found.size() - kDefaultMaxDiagnostics;
    Diagnostic note{.code = kErrorsNotReported,
                    .severity = Severity::note,
                    .message = more == 1 ? std::string{"1 further error was not reported"}
                                         : std::format("{} further errors were not reported", more),
                    .primary = found[kDefaultMaxDiagnostics].primary,
                    .related = {},
                    .help = std::nullopt};
    found.erase(found.begin() + static_cast<std::ptrdiff_t>(kDefaultMaxDiagnostics), found.end());
    found.push_back(std::move(note));
    return found;
}

// Removes the folder with all that is in it, and tells whether it is gone. The library may throw
// where there is no memory, also when it gives its errors back.
bool remove_folder(const fs::path& folder) noexcept {
    try {
        std::error_code error;
        fs::remove_all(folder, error);
        return !error;
    } catch (const std::exception&) {
        return false;
    }
}

// A folder that is gone with all that is in it when this is.
class TemporaryFolder {
public:
    explicit TemporaryFolder(fs::path path) : path_{std::move(path)} {}

    // A folder that stays among the temporary files does no harm.
    ~TemporaryFolder() { remove_folder(path_); }

    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;
    TemporaryFolder(TemporaryFolder&&) = delete;
    TemporaryFolder& operator=(TemporaryFolder&&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

// Makes a new empty folder among the temporary files of the user. One that is already there is not
// taken, as it could hold files that the linker would read.
[[nodiscard]] std::expected<fs::path, std::string> make_folder() {
    std::error_code error;
    const fs::path parent = fs::temp_directory_path(error);
    if (error) {
        return std::unexpected("no temporary folder: " + error.message());
    }
    std::random_device random;
    fs::path folder = parent / std::format("nex-{:08x}{:08x}", random(), random());
    if (!fs::create_directory(folder, error)) {
        return std::unexpected(std::format("{} cannot be made: {}", utf8_path_text(folder),
                                           error ? error.message() : "it is there already"));
    }
    return folder;
}

[[nodiscard]] std::expected<void, std::string> write_object(const fs::path& path,
                                                            std::span<const std::byte> object) {
    std::string bytes(object.size(), '\0');
    std::ranges::copy(object, std::as_writable_bytes(std::span{bytes}).begin());
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    file.close();
    if (file.fail()) {
        return std::unexpected(utf8_path_text(path) + " cannot be written");
    }
    return {};
}

[[nodiscard]] std::expected<void, std::string>
link_object(std::span<const std::byte> object, const fs::path& output, bool executable) {
    std::expected<fs::path, std::string> made = make_folder();
    if (!made) {
        return std::unexpected(std::move(made.error()));
    }
    const TemporaryFolder folder{std::move(*made)};
    const LinkJob job{.object = folder.path() / kObjectName,
                      .runtime = program_folder() / kRuntimeName,
                      .output = output,
                      .executable = executable};
    return write_object(job.object, object).and_then([&job] { return link(job); });
}

// A run that something outside the package ended. What the linker wrote ends in a line feed, and
// other reasons do not.
[[nodiscard]] CheckRun failed(std::string_view reason) {
    const std::string_view line = reason.substr(0, reason.find_last_not_of("\r\n") + 1);
    return CheckRun{.status = kFailedStatus, .out = {}, .err = std::format("nex: {}\n", line)};
}

}  // namespace

bool backend_available() noexcept { return true; }

CheckRun build_native(const ir::Module& module, const SourceMap& map, const NativeJob& job) {
    if (std::vector<Diagnostic> found = native::unsupported(module); !found.empty()) {
        return finish(map, limited(std::move(found)), false);
    }
    const bool executable = module.entry.has_value();
    const auto object = native::emit(module, map,
                                     {.profile = native::Profile::debug,
                                      .form = native::Form::object,
                                      .entry = executable,
                                      .path_prefix = job.path_prefix,
                                      .probes = {}});
    if (!object) {
        return internal_error(object.error());
    }
    if (const auto linked = link_object(*object, job.output, executable); !linked) {
        return failed(linked.error());
    }
    return {};
}

}  // namespace nex
