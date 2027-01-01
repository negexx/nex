#include "nex/link.hpp"

#include "ir/c_header.hpp"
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
// The folder that a PDB names in place of the one that lld-link ran in, which is new each time.
constexpr std::wstring_view kRecordedFolder{LR"(C:\nex)"};
// The folder, in that of the object, where a program and its PDB are linked under their names.
constexpr std::string_view kLinkedFolder{"linked"};
// The first bytes of a PDB.
constexpr std::string_view kPdbStart{"Microsoft C/C++ MSF 7.00\r\n"};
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
// another directory. An empty path, the runtime that a library needs none of, stays empty.
[[nodiscard]] std::expected<LinkJob, std::string> with_absolute_paths(LinkJob job) {
    for (fs::path* const path : {&job.object, &job.runtime, &job.output}) {
        // Some MSVC library versions report an error for an empty path, others return it.
        if (path->empty()) {
            continue;
        }
        std::error_code error;
        fs::path absolute = fs::absolute(*path, error);
        if (error) {
            return Fault(std::format("{}: {}", utf8_path_text(*path), error.message()));
        }
        *path = std::move(absolute);
    }
    return job;
}

// Whether a file is at the path that can be read and starts with these bytes.
[[nodiscard]] bool is_file_with(const fs::path& path, std::string_view start) {
    if (!is_file(path)) {
        return false;
    }
    std::string read(start.size(), '\0');
    std::ifstream file(path, std::ios::binary);
    file.read(read.data(), static_cast<std::streamsize>(read.size()));
    return file.good() && read == start;
}

// Whether nothing is at the path, or a file that starts with these bytes.
[[nodiscard]] bool may_replace(const fs::path& path, std::string_view start) {
    std::error_code ignored;
    return !fs::exists(path, ignored) || is_file_with(path, start);
}

// A new folder that is gone when this is, with the files that it was asked for.
class LinkedFolder {
public:
    explicit LinkedFolder(fs::path path) : path_{std::move(path)} {}

    ~LinkedFolder() {
        std::error_code ignored;
        for (const fs::path& file : files_) {
            fs::remove(file, ignored);
        }
        if (made_) {
            fs::remove(path_, ignored);
        }
    }

    LinkedFolder(const LinkedFolder&) = delete;
    LinkedFolder& operator=(const LinkedFolder&) = delete;
    LinkedFolder(LinkedFolder&&) = delete;
    LinkedFolder& operator=(LinkedFolder&&) = delete;

    [[nodiscard]] bool make() {
        std::error_code ignored;
        made_ = fs::create_directory(path_, ignored);
        return made_;
    }

    [[nodiscard]] fs::path file(const fs::path& name) {
        files_.push_back(path_ / name);
        return files_.back();
    }

private:
    fs::path path_;
    std::vector<fs::path> files_;
    bool made_{};
};

// What lld-link reads after its first argument. The object is named without its folder, which is
// the directory of the process, because a library records the name as it is given.
[[nodiscard]] std::vector<std::wstring> options_of(const LinkJob& job, const fs::path& output,
                                                   const fs::path& pdb) {
    std::vector<std::wstring> options{L"/nologo", L"/out:" + output.native(),
                                      L".\\" + job.object.filename().native()};
    if (job.executable) {
        // The C runtime brings its own parts, the entry point among them. /Brepro puts a hash
        // where the time of the link would be; a library has no time in it. The stack is 8 MiB
        // in place of 1 MiB, as large local values are kept on it, above all in a debug build.
        options.append_range(std::array<std::wstring, 7>{
            L"/Brepro", L"/machine:x64", L"/subsystem:console", L"/stack:8388608",
            job.runtime.native(), L"libcmt.lib", L"kernel32.lib"});
    }
    if (!pdb.empty()) {
        // The program names its PDB without a folder. Unused code is left out as without a PDB,
        // and two functions with the same code stay two, so that each has its own lines.
        options.append_range(std::array<std::wstring, 6>{
            L"/debug", L"/pdb:" + pdb.native(), L"/pdbaltpath:%_PDB%",
            L"/pdbsourcepath:" + std::wstring{kRecordedFolder}, L"/opt:ref", L"/opt:noicf"});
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

// Writes the options to the response file, and has lld-link read them as the argument names it, in
// the directory. shown is the output, for the error.
[[nodiscard]] std::expected<void, std::string>
run_linker(const fs::path& linker, const LinkJob& job, std::span<const std::wstring> options,
           const fs::path& response, const fs::path& argument, const std::string& shown) {
    if (const auto written = write_response(response, options); !written) {
        return Fault(std::format("{} cannot be written: its folder takes no file: {}", shown,
                                 written.error().message()));
    }
    std::vector<std::wstring> arguments;
    if (!job.executable) {
        arguments.emplace_back(L"/lib");
    }
    arguments.push_back(L"@" + argument.native());
    const std::expected<Ended, std::string> ended =
        run_process(linker, arguments, job.object.parent_path(), kOptionVariables);
    if (!ended) {
        return Fault(ended.error());
    }
    if (ended->status != 0) {
        return Fault(std::format("{} does not link (status {}):\n{}{}", shown, ended->status,
                                 ended->output, help_for(ended->output)));
    }
    return {};
}

// A program and its PDB. A PDB records the command line and the folder of the linker, so both are
// linked in the folder of the object under names that are the same in every build, and then copied
// to the folder of the output.
[[nodiscard]] std::expected<std::string, std::string>
link_with_pdb(const fs::path& linker, const LinkJob& job, const std::string& name) {
    const std::string shown = utf8_path_text(job.output);
    const fs::path pdb = fs::path{job.output}.replace_extension(".pdb");
    if (!may_replace(pdb, kPdbStart)) {
        return Fault(std::format("{} is no PDB and is not replaced", utf8_path_text(pdb)));
    }
    const fs::path folder = job.object.parent_path();
    LinkedFolder linked{folder / kLinkedFolder};
    if (!linked.make()) {
        return Fault(std::format("{} cannot be written: no folder to link in", shown));
    }
    const fs::path program_name = job.output.filename();
    const fs::path pdb_name = pdb.filename();
    const fs::path linked_program = linked.file(program_name);
    const fs::path linked_pdb = linked.file(pdb_name);
    const fs::path here = fs::path{"."} / kLinkedFolder;
    const TemporaryFile response{folder / "link.rsp"};
    if (auto done = run_linker(linker, job, options_of(job, here / program_name, here / pdb_name),
                               response.path(), response.path().filename(), shown);
        !done) {
        return Fault(done.error());
    }
    const fs::path out = job.output.parent_path();
    const TemporaryFile staged_program{out / (name + ".tmp")};
    const TemporaryFile staged_pdb{out / (name + ".pdbtmp")};
    std::error_code error;
    fs::copy_file(linked_program, staged_program.path(), error);
    if (!error) {
        fs::copy_file(linked_pdb, staged_pdb.path(), error);
    }
    if (error) {
        return Fault(std::format("{} cannot be written: {}", shown, error.message()));
    }
    return replace_together({.staged_output = staged_program.path(),
                             .output = job.output,
                             .staged_companion = staged_pdb.path(),
                             .companion = pdb,
                             .aside = out / (name + ".old"),
                             .kind = "PDB"},
                            file_actions());
}

// Puts a linked library in its place, with its header, which is written here.
[[nodiscard]] std::expected<std::string, std::string>
place_with_header(const fs::path& staged_library, const fs::path& library, std::string_view text,
                  const fs::path& header, const std::string& name) {
    const fs::path folder = library.parent_path();
    const TemporaryFile staged_header{folder / (name + ".htmp")};
    std::ofstream file(staged_header.path(), std::ios::binary);
    file << text;
    file.close();
    if (file.fail()) {
        return Fault(std::format("{} cannot be written", utf8_path_text(header)));
    }
    return replace_together({.staged_output = staged_library,
                             .output = library,
                             .staged_companion = staged_header.path(),
                             .companion = header,
                             .aside = folder / (name + ".old"),
                             .kind = "header"},
                            file_actions());
}

}  // namespace

FileActions file_actions() {
    return {.rename =
                [](const fs::path& from, const fs::path& to) {
                    std::error_code error;
                    fs::rename(from, to, error);
                    return error;
                },
            .remove =
                [](const fs::path& file) {
                    std::error_code error;
                    fs::remove(file, error);
                    return error;
                }};
}

std::expected<std::string, std::string> replace_together(const Replacement& files,
                                                         const FileActions& actions) {
    const auto unwritten = [](const fs::path& file, const std::error_code& error) {
        return std::format("{} cannot be written: {}", utf8_path_text(file), error.message());
    };
    std::error_code error;
    const bool had_companion = fs::exists(files.companion, error);
    if (had_companion) {
        error = actions.rename(files.companion, files.aside);
        if (error) {
            return Fault(unwritten(files.companion, error));
        }
    }
    error = actions.rename(files.staged_companion, files.companion);
    const bool placed = !error;
    if (placed) {
        error = actions.rename(files.staged_output, files.output);
    }
    if (!error) {
        if (actions.remove(files.aside)) {
            return std::format("{} holds the earlier {} and could not be removed",
                               utf8_path_text(files.aside), files.kind);
        }
        return std::string{};
    }
    std::string reason = unwritten(placed ? files.output : files.companion, error);
    // The earlier companion takes the place of the new one, which is otherwise removed.
    if (had_companion) {
        if (actions.rename(files.aside, files.companion)) {
            reason +=
                std::format("; the earlier {} is in {}", files.kind, utf8_path_text(files.aside));
        }
    } else if (placed && actions.remove(files.companion)) {
        reason +=
            std::format("; the new {} stays at {}", files.kind, utf8_path_text(files.companion));
    }
    return Fault(std::move(reason));
}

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

std::expected<void, std::string> link(const LinkJob& job, std::string* warning) {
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
    const fs::path header = fs::path{full->output}.replace_extension(".h");
    if (full->header && !may_replace(header, ir::kCHeaderMarker)) {
        return Fault(std::format("{} is no header of nex build and is not replaced",
                                 utf8_path_text(header)));
    }
    const auto warn = [warning](std::string said) {
        if (warning != nullptr) {
            *warning = std::move(said);
        }
    };
    std::random_device random;
    const std::string name = std::format("nex-{:08x}{:08x}", random(), random());
    if (full->executable && full->lines) {
        return link_with_pdb(*linker, *full, name).transform(warn);
    }
    // Both are in the folder of the output, so that the second is on its volume and a rename puts
    // it in place whole.
    const fs::path folder = full->output.parent_path();
    const TemporaryFile response{folder / (name + ".rsp")};
    const TemporaryFile output{folder / (name + ".tmp")};
    const std::string shown = utf8_path_text(full->output);
    if (auto done = run_linker(*linker, *full, options_of(*full, output.path(), {}),
                               response.path(), response.path(), shown);
        !done) {
        return done;
    }
    if (full->header) {
        return place_with_header(output.path(), full->output, *full->header, header, name)
            .transform(warn);
    }
    std::error_code error;
    fs::rename(output.path(), full->output, error);
    if (error) {
        return Fault(std::format("{} cannot be written: {}", shown, error.message()));
    }
    if (!full->executable && is_file_with(header, ir::kCHeaderMarker)) {
        warn(std::format("{} is of an earlier build and is kept: the library has no exports now",
                         utf8_path_text(header)));
    }
    return {};
}

}  // namespace nex
