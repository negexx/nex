// The runtime of runtime/nex_rt.hpp that the differential tests link in place of nex_rt. It writes
// a line to a file for each event, in order and as ir::eval::to_string writes it, and fails the
// opens and closes that its environment names (image.hpp). A trap is the last line, as "trap", the
// number of its kind and its place, and ends the process with kTrapStatus.
#include "native/image.hpp"
#include "runtime/nex_rt.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex::native {
namespace {

// Empty where it is not set.
[[nodiscard]] std::string environment(const char* name) {
    char* raw = nullptr;
    std::size_t size = 0;
    // NOLINTNEXTLINE(misc-include-cleaner): its only header, <stdlib.h>, is rejected as deprecated
    if (_dupenv_s(&raw, &size, name) != 0 || raw == nullptr) {
        return {};
    }
    const std::unique_ptr<char, decltype(&std::free)> owner{raw, &std::free};
    return std::string{raw};
}

// The numbers of a list such as "0,2".
[[nodiscard]] std::vector<std::uint32_t> numbers_in(const std::string& list) {
    std::vector<std::uint32_t> numbers;
    for (const auto part : list | std::views::split(',')) {
        const std::string_view digits{part};
        std::uint32_t number = 0;
        if (std::from_chars(std::to_address(digits.begin()), std::to_address(digits.end()), number)
                .ec == std::errc{}) {
            numbers.push_back(number);
        }
    }
    return numbers;
}

// Everything that one process does with the runtime.
class Script {
public:
    void record(std::string_view line) {
        events_ << line << '\n';
        events_.flush();
        // A lost event would be read as one that did not happen.
        if (!events_) {
            std::_Exit(kRunnerFault);
        }
    }

    // A null pointer where the open fails.
    [[nodiscard]] FileRecord* open(std::string_view path) {
        if (std::ranges::contains(failing_opens_, opens_++)) {
            return nullptr;
        }
        if (used_ == files_.size() || path.size() > files_.front().name.size()) {
            record("the scripted runtime has no room for this file");
            return nullptr;
        }
        FileRecord& file = files_.at(used_);
        file.resource = first_file_ + static_cast<std::uint32_t>(used_++);
        file.name_length = static_cast<std::uint32_t>(path.size());
        std::ranges::copy(path, file.name.begin());
        record("opened", file);
        return &file;
    }

    [[nodiscard]] bool close(const FileRecord& file) {
        record("closed", file);
        return !std::ranges::contains(failing_closes_, closes_++);
    }

    void drop(const FileRecord& file) { record("cleaned", file); }

private:
    void record(std::string_view what, const FileRecord& file) {
        record(std::format("{} {} {}", what, file.resource,
                           std::string_view{file.name}.substr(0, file.name_length)));
    }

    std::ofstream events_{std::filesystem::path{environment(kEventsVariable)}, std::ios::binary};
    std::vector<std::uint32_t> failing_opens_ = numbers_in(environment(kOpensVariable));
    std::vector<std::uint32_t> failing_closes_ = numbers_in(environment(kClosesVariable));
    std::uint32_t first_file_ = [] {
        const std::vector<std::uint32_t> first = numbers_in(environment(kFirstFileVariable));
        return first.empty() ? 0 : first.front();
    }();
    std::uint32_t opens_{};
    std::uint32_t closes_{};
    // In the memory of the program, which the test process gets after the run.
    std::array<FileRecord, 64> files_{};
    std::size_t used_{};
};

[[nodiscard]] Script& script() {
    static Script made;
    return made;
}

// Does the work of a function of the runtime, which may not throw. A fault of its own ends the
// process, so that it is never taken for an outcome of the program.
template <typename Work> auto guarded(const Work& work) noexcept {
    try {
        return work();
    } catch (...) {
        std::_Exit(kRunnerFault);
    }
}

void record(std::string_view what, std::string_view name) noexcept {
    guarded([what, name] { script().record(std::format("{} {}", what, name)); });
}

}  // namespace
}  // namespace nex::native

using nex::native::FileRecord;
using nex::native::guarded;
using nex::native::script;

void nex_rt_trap(RtTrap kind, const RtSite* site) noexcept {
    std::_Exit(guarded([kind, site] {
        script().record(std::format("trap {} {}:{}:{}-{}:{}", std::to_underlying(kind),
                                    std::string_view{site->path, site->path_length},
                                    site->begin_line, site->begin_column, site->end_line,
                                    site->end_column));
        return nex::native::kTrapStatus;
    }));
}

void nex_rt_report_error(const char* name, std::uint64_t length) noexcept {
    nex::native::record("error", {name, length});
}

std::uint32_t nex_rt_file_open(const char* path, std::uint64_t length, void** file) noexcept {
    FileRecord* const opened = guarded([path, length] { return script().open({path, length}); });
    if (opened == nullptr) {
        return 0;
    }
    *file = opened;
    return 1;
}

std::uint32_t nex_rt_file_close(void* file) noexcept {
    return guarded([file] { return script().close(*static_cast<FileRecord*>(file)); }) ? 1 : 0;
}

void nex_rt_file_drop(void* file) noexcept {
    guarded([file] { script().drop(*static_cast<FileRecord*>(file)); });
}

void nex_rt_called(const char* name, std::uint64_t length) noexcept {
    nex::native::record("called", {name, length});
}
