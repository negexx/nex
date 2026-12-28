#include "nex/package_load.hpp"

#include "names/identifier.hpp"
#include "nex/native_path.hpp"
#include "nex/package_root.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iosfwd>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The end of the name of a source file.
constexpr std::string_view kSourceExtension{".nex"};

// Whether an entry with this name is read as a source file: the name ends in ".nex" and the entry
// is a regular file, or a link whose target is gone, or what it is cannot be told. Reading either
// of the last two reports why.
[[nodiscard]] bool is_source_entry(const fs::directory_entry& entry, std::string_view relative,
                                   bool link) {
    if (!relative.ends_with(kSourceExtension)) {
        return false;
    }
    // A link to a file is a source file, and so is one that leads nowhere or cannot be followed,
    // which reading reports. A link to a directory is skipped.
    if (link) {
        const std::expected<fs::file_type, std::error_code> type = type_behind_link(entry.path());
        return !type || *type == fs::file_type::regular || *type == fs::file_type::not_found;
    }
    std::error_code error;
    const fs::file_status status = entry.status(error);
    if (status.type() == fs::file_type::not_found) {
        return fs::exists(entry.symlink_status(error));
    }
    return error || status.type() == fs::file_type::regular;
}

// The source files under root, in byte order of their paths from it, or the reason the walk failed.
// The walk goes into no link to a directory: no symbolic link and no junction.
[[nodiscard]] std::expected<std::vector<SourceEntry>, std::error_code>
sources_under(const fs::path& root) {
    std::vector<SourceEntry> sources;
    std::error_code error;
    // The iterator advances with increment, because ++ throws.
    for (fs::recursive_directory_iterator entry{root, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error)) {
        std::string relative = utf8_path_text(entry->path().lexically_relative(root));
        // Only a directory and a file named like a source file matter, so nothing is asked about
        // the rest, and no failure to ask can end the walk.
        std::error_code unknown;
        if (!relative.ends_with(kSourceExtension) && !entry->is_directory(unknown) && !unknown) {
            continue;
        }
        // A regular file is no link, which the library mostly knows from the listing, so only the
        // rest are asked about: a call for every file of a package costs a quarter of a run.
        const bool plain = entry->symlink_status(unknown).type() == fs::file_type::regular;
        const std::expected<bool, std::error_code> link =
            plain ? std::expected<bool, std::error_code>{false} : is_link(entry->path());
        if (!link) {
            return std::unexpected(link.error());
        }
        // The MSVC library goes into no link by itself. libstdc++ on Windows goes into a junction.
        if (*link) {
            entry.disable_recursion_pending();
        }
        if (is_source_entry(*entry, relative, *link)) {
            sources.push_back(SourceEntry{.relative = std::move(relative), .file = entry->path()});
        }
    }
    if (error) {
        return std::unexpected(error);
    }
    return in_path_order(std::move(sources));
}

// What is made of one source file before it is added to the package: its path as a diagnostic shows
// it, its module path (none when the name is no module path, and then the file is not read), and
// its text or why there is none (which says nothing for a file with no module path).
struct Fetched {
    std::string path;
    std::optional<std::string> module;
    std::expected<std::string, Diagnostic> text;
    std::uintmax_t reserved{};  // bytes held until it is taken
};

// The source files of a package, handed over in the order of the list whatever order they are read
// in. With no reader thread a file is read when it is asked for. With reader threads, they read
// ahead of the caller, at most files_in_flight files ahead, and holding at most bytes_in_flight
// bytes for files that the caller has not taken, besides the file that it waits for: a reader
// reserves the measured size of a file before it reads it, and waits for room unless the file is
// the next one to be taken. So the caller's file is always read, and none of this can wait for
// itself. What a read throws is kept and thrown again where the caller takes that file.
class Reads {
public:
    Reads(std::span<const SourceEntry> sources, std::string_view root_path, std::uintmax_t limit,
          const LoadPolicy& policy)
        : sources_{sources}, root_path_{root_path}, limit_{limit}, policy_{policy} {
        if (sources.size() < policy.parallel_from) {
            return;
        }
        // Never more readers or slots than files. The slots are made only here, so that reading on
        // demand holds nothing for them.
        const std::size_t count = std::min(policy.readers, sources.size());
        ring_.resize(std::max<std::size_t>(std::min(policy.files_in_flight, sources.size()), 1));
        readers_.reserve(count);  // so that a thread can fail to start, and nothing else can
        for (std::size_t made = 0; made < count; ++made) {
            try {
                readers_.emplace_back([this] { work(); });
            } catch (...) {
                break;  // a start that fails (system_error, bad_alloc): fewer threads, down to none
            }
        }
    }

    Reads(const Reads&) = delete;
    Reads& operator=(const Reads&) = delete;
    Reads(Reads&&) = delete;
    Reads& operator=(Reads&&) = delete;

    // Readers wait for room or for work, so they are told to stop, and then joined. A thread, not a
    // jthread: the stop token of a jthread needs the atomic wait library of the standard library,
    // which a program then loads at start, whether or not it ever reads ahead (ADR 0016).
    ~Reads() {
        {
            const std::scoped_lock lock{mutex_};
            stopping_ = true;
        }
        changed_.notify_all();
        for (std::thread& reader : readers_) {
            reader.join();
        }
    }

    // The file at index, the indexes being taken in order from 0.
    [[nodiscard]] Fetched take(std::size_t index) {
        if (readers_.empty()) {
            return fetch(index, false);
        }
        std::unique_lock lock{mutex_};
        Slot& slot = ring_[index % ring_.size()];
        changed_.wait(lock, [&slot] { return slot.ready; });
        Slot taken = std::move(slot);
        slot = Slot{};
        taken_ = index + 1;
        reserved_ -= taken.fetched.reserved;
        lock.unlock();
        changed_.notify_all();
        if (taken.failure) {
            std::rethrow_exception(taken.failure);
        }
        return std::move(taken.fetched);
    }

private:
    // A file read, or what its read threw, until it is taken.
    struct Slot {
        Fetched fetched;
        std::exception_ptr failure;
        bool ready{};
    };

    // Thrown inside a reader that is told to stop while it waits, and caught by it.
    struct Stopped final : std::exception {};

    void work() {
        for (;;) {
            std::size_t index = 0;
            {
                std::unique_lock lock{mutex_};
                changed_.wait(lock, [this] {
                    return stopping_ || next_ >= sources_.size() || next_ < taken_ + ring_.size();
                });
                if (stopping_ || next_ >= sources_.size()) {
                    return;
                }
                index = next_++;
            }
            Slot done;
            try {
                done.fetched = fetch(index, true);
            } catch (const Stopped&) {
                return;
            } catch (...) {
                done.failure = std::current_exception();
            }
            done.ready = true;
            {
                const std::scoped_lock lock{mutex_};
                ring_[index % ring_.size()] = std::move(done);
            }
            changed_.notify_all();
        }
    }

    // Reserves bytes for the file at index, or waits until there is room or the file is the next to
    // be taken. Returns what is reserved in all with this file.
    [[nodiscard]] std::uintmax_t reserve(std::size_t index, std::uintmax_t bytes) {
        std::unique_lock lock{mutex_};
        changed_.wait(lock, [&] {
            return stopping_ || bytes == 0 || index == taken_ ||
                   reserved_ + bytes <= policy_.bytes_in_flight;
        });
        if (stopping_) {
            throw Stopped{};
        }
        reserved_ += bytes;
        return reserved_;
    }

    [[nodiscard]] Fetched fetch(std::size_t index, bool ahead) {
        const SourceEntry& entry = sources_[index];
        Fetched made{.path = path_inside(root_path_, entry.relative),
                     .module = names::module_path_of(entry.relative),
                     .text = std::string{},
                     .reserved = 0};
        if (!made.module) {
            return made;
        }
        std::ifstream input;
        std::expected<std::uintmax_t, Diagnostic> size = open_source(made.path, entry.file, input);
        if (!size) {
            made.text = std::unexpected(std::move(size.error()));
            return made;
        }
        // A file over the limit is not read, so it holds nothing.
        if (*size <= limit_) {
            made.reserved = *size;
        }
        const std::uintmax_t together = ahead ? reserve(index, made.reserved) : made.reserved;
        if (policy_.before_read) {
            policy_.before_read(index, together);
        }
        made.text = read_text_bytes(made.path, input, *size, limit_);
        return made;
    }

    std::span<const SourceEntry> sources_;
    std::string_view root_path_;
    std::uintmax_t limit_;
    const LoadPolicy& policy_;

    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<Slot> ring_;  // the file at index is in slot index % size, taken_ <= index < next_
    std::size_t next_{};      // the next file a reader takes up
    std::size_t taken_{};     // the files that the caller has taken: the one that it waits for
    std::uintmax_t reserved_{};
    bool stopping_{};
    std::vector<std::thread> readers_;
};

// Reads every source file under root, which a diagnostic shows as root_path, into the package.
void load_sources(LoadedPackage& package, std::string_view root_path, const fs::path& root,
                  std::uintmax_t limit, const LoadPolicy& policy) {
    const std::expected<std::vector<SourceEntry>, std::error_code> sources = sources_under(root);
    if (!sources) {
        // At the source root and not at the entry that failed: which entry the walk meets first
        // depends on the file system, and the output must not.
        package.diagnostics.push_back(cannot_read(root_path, sources.error().message()));
        return;
    }
    if (sources->empty()) {
        package.diagnostics.push_back(bad_package(root_path, "source root has no .nex file"));
        return;
    }
    Reads reads{*sources, root_path, limit, policy};
    for (std::size_t index = 0; index < sources->size(); ++index) {
        Fetched fetched = reads.take(index);
        if (!fetched.module) {
            package.diagnostics.push_back(names::not_a_module_path(fetched.path));
            continue;
        }
        std::expected<FileId, Diagnostic> id =
            fetched.text.has_value() ? add_text(fetched.path, std::move(*fetched.text), package.map)
                                     : std::unexpected(std::move(fetched.text.error()));
        if (!id) {
            package.diagnostics.push_back(std::move(id.error()));
            continue;
        }
        package.modules.push_back(LoadedModule{.path = std::move(*fetched.module), .file = *id});
        package.files.push_back((*sources)[index].file);
    }
    package.modules = in_module_order(std::move(package.modules));
}

// Adds the one module of a standalone package, or the reason there is none.
void add_standalone_module(LoadedPackage& package, std::string_view argument,
                           std::expected<FileId, Diagnostic> file) {
    package.standalone = true;
    if (!file) {
        package.diagnostics.push_back(std::move(file.error()));
        return;
    }
    package.modules.push_back(
        LoadedModule{.path = standalone_module_path(argument), .file = *file});
}

}  // namespace

std::vector<SourceEntry> in_path_order(std::vector<SourceEntry> entries) {
    std::ranges::sort(entries, {}, &SourceEntry::relative);
    return entries;
}

std::vector<LoadedModule> in_module_order(std::vector<LoadedModule> modules) {
    std::ranges::sort(modules, {}, &LoadedModule::path);
    return modules;
}

LoadedPackage load_directory(std::string_view argument, const fs::path& directory,
                             std::uintmax_t limit, const LoadPolicy& policy) {
    LoadedPackage package;
    std::expected<SourceRoot, Diagnostic> root =
        find_source_root(argument, directory, limit, package.map);
    if (!root) {
        package.diagnostics.push_back(root.error());
        return package;
    }
    package.name = std::move(root->name);
    if (root->manifest) {
        package.files.push_back(std::move(*root->manifest));
    }
    load_sources(package, root->shown, root->path, limit, policy);
    return package;
}

LoadedPackage load_file(std::string_view argument, std::uintmax_t limit) {
    LoadedPackage package;
    const std::expected<fs::path, std::error_code> file = native_path(argument);
    if (!file) {
        add_standalone_module(package, argument,
                              std::unexpected(cannot_read(argument, file.error().message())));
        return package;
    }
    add_standalone_module(package, argument, read_source(argument, *file, limit, package.map));
    package.files.push_back(*file);
    return package;
}

LoadedPackage load_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                          std::uintmax_t limit) {
    LoadedPackage package;
    add_standalone_module(package, path, read_text(path, input, measured_size, limit, package.map));
    return package;
}

std::string path_inside(std::string_view folder, std::string_view relative) {
    // With nothing but separators, npos + 1 is 0.
    const std::size_t end = folder.find_last_not_of("/\\") + 1;
    if (end == folder.size()) {
        return std::format("{}/{}", folder, relative);
    }
    const std::string_view name = folder.substr(0, end);
    // A root is its separator: "/" and "C:\" keep their first one and get no other.
    if (name.empty() || name.ends_with(':')) {
        return std::format("{}{}", folder.substr(0, end + 1), relative);
    }
    return std::format("{}/{}", name, relative);
}

std::string standalone_module_path(std::string_view path) {
    const std::string_view file = without_drive(path);
    // With no separator, npos + 1 is 0.
    const std::string_view name = file.substr(file.find_last_of("/\\") + 1);
    const std::size_t dot = name.find_last_of('.');
    // With no dot, dot is npos, so the whole name is kept, as it is when the dot is first.
    return std::string(name.substr(0, dot == 0 ? std::string_view::npos : dot));
}

}  // namespace nex
