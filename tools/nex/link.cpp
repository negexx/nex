#include "nex/link.hpp"

#include "nex/native_path.hpp"
#include "nex/process.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

using Fault = std::unexpected<std::string>;

constexpr std::string_view kLinkerName{"lld-link.exe"};
constexpr std::wstring_view kLinkerVariable{L"NEX_LINKER"};
// What lld-link reads besides its arguments and LIB. Options from there could change the output.
constexpr std::array<std::wstring_view, 3> kOptionVariables{L"LINK", L"_LINK_", L"LLD_REPRODUCE"};

[[nodiscard]] bool is_file(const fs::path& path) {
    std::error_code ignored;
    return fs::is_regular_file(path, ignored);
}

// A file that is gone when this is, also where it was never made.
class TemporaryFile {
public:
    explicit TemporaryFile(fs::path path) : path_{std::move(path)} {}

    ~TemporaryFile() {
        std::error_code ignored;
        fs::remove(path_, ignored);
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    TemporaryFile(TemporaryFile&&) = delete;
    TemporaryFile& operator=(TemporaryFile&&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

// A job whose paths are absolute, so that none of them reads as an option and all of them hold in
// another directory.
[[nodiscard]] std::expected<LinkJob, std::string> with_absolute_paths(LinkJob job) {
    for (fs::path* const path : {&job.object, &job.runtime, &job.output}) {
        std::error_code error;
        fs::path absolute = fs::absolute(*path, error);
        if (error) {
            return Fault(std::format("{}: {}", utf8_path_text(*path), error.message()));
        }
        *path = std::move(absolute);
    }
    return job;
}

// What lld-link reads after its first argument. The object is named without its folder, which is
// the directory of the process, because a library records the name as it is given.
[[nodiscard]] std::vector<std::wstring> options_of(const LinkJob& job, const fs::path& output) {
    std::vector<std::wstring> options{L"/nologo", L"/out:" + output.native(),
                                      L".\\" + job.object.filename().native()};
    if (job.executable) {
        // The C runtime brings its own parts, the entry point among them. /Brepro puts a hash
        // where the time of the link would be; a library has no time in it.
        options.append_range(
            std::array<std::wstring, 6>{L"/Brepro", L"/machine:x64", L"/subsystem:console",
                                        job.runtime.native(), L"libcmt.lib", L"kernel32.lib"});
    }
    return options;
}

// In UTF-16 with a byte order mark, which LLVM reads as such. So a path goes there as Windows has
// it, whatever the code page is. The error is the reason that the C library gives.
[[nodiscard]] std::expected<void, std::error_code>
write_response(const fs::path& path, std::span<const std::wstring> options) {
    std::wstring text{L'\uFEFF'};
    for (const std::wstring& option : options) {
        text += quote_argument(option);
        text += L'\n';
    }
    std::string bytes(text.size() * sizeof(wchar_t), '\0');
    std::ranges::copy(std::as_bytes(std::span{text}),
                      std::as_writable_bytes(std::span{bytes}).begin());
    errno = 0;
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    file.flush();
    if (const int code = errno; file.fail() && code != 0) {
        return std::unexpected(std::error_code{code, std::generic_category()});
    }
    file.close();
    if (file.fail()) {
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    return {};
}

// What a linker that does not find the system's libraries leaves out.
[[nodiscard]] std::string_view help_for(std::string_view output) {
    constexpr std::array<std::string_view, 4> kLibraries{
        "could not open 'libcmt.lib'", "could not open 'libvcruntime.lib'",
        "could not open 'libucrt.lib'", "could not open 'kernel32.lib'"};
    const bool is_missing = std::ranges::any_of(
        kLibraries, [output](std::string_view library) { return output.contains(library); });
    return is_missing ? "a program needs the x64 libraries of the Visual Studio C++ tools and of "
                        "the Windows SDK: install both, and set LIB to their folders or unset it"
                      : "";
}

}  // namespace

std::expected<fs::path, std::string> find_linker() {
    if (const auto named = environment_variable(std::wstring{kLinkerVariable})) {
        std::error_code error;
        fs::path linker = fs::absolute(fs::path{*named}, error);
        if (error || !is_file(linker)) {
            return Fault("NEX_LINKER names no file: " + utf8_path_text(*named));
        }
        return linker;
    }
    std::vector<fs::path> folders{program_folder()};
    const std::wstring path = environment_variable(L"PATH").value_or(L"");
    for (const auto entry : path | std::views::split(L';')) {
        std::wstring_view folder{entry};
        if (folder.size() >= 2 && folder.starts_with(L'"') && folder.ends_with(L'"')) {
            folder = folder.substr(1, folder.size() - 2);
        }
        folders.emplace_back(folder);
    }
    for (const fs::path& folder : folders) {
        // Any other would lead to the current directory, where a package from elsewhere could
        // hold a program of this name.
        if (folder.is_absolute() && is_file(folder / kLinkerName)) {
            return folder / kLinkerName;
        }
    }
    return Fault(std::format("{} was not found: set NEX_LINKER to its path, or put it beside nex "
                             "or in a folder of PATH",
                             kLinkerName));
}

std::expected<void, std::string> link(const LinkJob& job) {
    const std::expected<fs::path, std::string> linker = find_linker();
    if (!linker) {
        return Fault(linker.error());
    }
    const std::expected<LinkJob, std::string> full = with_absolute_paths(job);
    if (!full) {
        return Fault(full.error());
    }
    if (full->executable && !is_file(full->runtime)) {
        return Fault("the runtime library was not found: " + utf8_path_text(full->runtime));
    }
    // Both are in the folder of the output, so that the second is on its volume and a rename puts
    // it in place whole.
    std::random_device random;
    const std::string name = std::format("nex-{:08x}{:08x}", random(), random());
    const fs::path folder = full->output.parent_path();
    const TemporaryFile response{folder / (name + ".rsp")};
    const TemporaryFile output{folder / (name + ".tmp")};
    const std::string shown = utf8_path_text(full->output);
    if (const auto written = write_response(response.path(), options_of(*full, output.path()));
        !written) {
        return Fault(std::format("{} cannot be written: its folder takes no file: {}", shown,
                                 written.error().message()));
    }
    std::vector<std::wstring> arguments;
    if (!full->executable) {
        arguments.emplace_back(L"/lib");
    }
    arguments.push_back(L"@" + response.path().native());
    const std::expected<Ended, std::string> ended =
        run_process(*linker, arguments, full->object.parent_path(), kOptionVariables);
    if (!ended) {
        return Fault(ended.error());
    }
    if (ended->status != 0) {
        return Fault(std::format("{} does not link (status {}):\n{}{}", shown, ended->status,
                                 ended->output, help_for(ended->output)));
    }
    std::error_code error;
    fs::rename(output.path(), full->output, error);
    if (error) {
        return Fault(std::format("{} cannot be written: {}", shown, error.message()));
    }
    return {};
}

}  // namespace nex
