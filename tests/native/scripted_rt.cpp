// The runtime of runtime/nex_rt.hpp that the differential tests link in place of nex_rt. It writes
// a line to a file for each event, in order and as ir::eval::to_string writes it, and fails the
// opens, closes and allocations that its environment names (image.hpp). A trap is the last line, as
// "trap", the number of its kind and its place, and ends the process with kTrapStatus. A release
// that does not match its block ends it with kRunnerFault.
#include "native/scripted_rt.hpp"

#include "native/image.hpp"
#include "runtime/nex_rt.hpp"
#include "runtime/vec_rt.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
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

// What is before each block, for the check of its release. Its size keeps the block at 16 bytes.
struct Header {
    std::uint64_t number{};
    std::uint64_t provider{};
    std::uint64_t size{};
    std::uint64_t align{};
};

constexpr std::uint64_t kMostAlign = 16;

// Ends the process for what no correct program or test does.
[[noreturn]] void fault(const char* what) noexcept {
    static_cast<void>(std::fputs(what, stderr));
    std::_Exit(kRunnerFault);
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

    // A null pointer where the request fails.
    [[nodiscard]] void* allocate(std::uint32_t provider, std::uint64_t size, std::uint64_t align) {
        if (size == 0 || align > kMostAlign) {
            fault("a request that the providers do not take");
        }
        if (std::ranges::contains(failing_allocations_, allocations_++)) {
            return nullptr;
        }
        void* const block = make(blocks_, provider, size, align);
        if (block != nullptr) {
            record_block("allocated", *header_of(block));
        }
        return block;
    }

    [[nodiscard]] void* adopt(std::uint32_t number, std::uint32_t provider, std::uint64_t size,
                              std::uint64_t align) {
        return make(number, provider, size, align);
    }

    void release(std::uint32_t provider, void* block, std::uint64_t size, std::uint64_t align) {
        const auto found = std::ranges::find(live_, block);
        if (found == live_.end()) {
            fault("a release that does not match its block");
        }
        const Header header = *header_of(block);
        if (header.provider != provider || header.size != size || header.align != align) {
            fault("a release that does not match its block");
        }
        record_block("released", header);
        live_.erase(found);
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): the heap of a C runtime, which this imitates
        std::free(header_of(block));
    }

    [[nodiscard]] bool live(std::uint64_t at, const void** block, std::uint64_t* size) const {
        if (at >= live_.size()) {
            return false;
        }
        *block = live_[static_cast<std::size_t>(at)];
        *size = header_of(live_[static_cast<std::size_t>(at)])->size;
        return true;
    }

private:
    // A block follows its header in one allocation.
    [[nodiscard]] static Header* header_of(void* block) noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): back to the header
        return static_cast<Header*>(block) - 1;
    }

    [[nodiscard]] static void* block_of(Header* header) noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): past the header
        return header + 1;
    }

    // The blocks that are asked for later have higher numbers.
    [[nodiscard]] void* make(std::uint32_t number, std::uint32_t provider, std::uint64_t size,
                             std::uint64_t align) {
        if (size > std::numeric_limits<std::uint32_t>::max()) {
            return nullptr;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): the heap of a C runtime, which this imitates
        void* const memory = std::malloc(sizeof(Header) + size);
        if (memory == nullptr) {
            return nullptr;
        }
        auto* const header = static_cast<Header*>(memory);
        *header = {.number = number, .provider = provider, .size = size, .align = align};
        void* const block = block_of(header);
        live_.push_back(block);
        blocks_ = std::max(blocks_, number + 1);
        return block;
    }

    void record_block(std::string_view what, const Header& header) {
        record(std::format("{} {} provider {} size {} align {}", what, header.number,
                           header.provider, header.size, header.align));
    }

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
    std::vector<std::uint32_t> failing_allocations_ = numbers_in(environment(kAllocationsVariable));
    std::uint32_t opens_{};
    std::uint32_t closes_{};
    std::uint32_t allocations_{};
    std::uint32_t blocks_{};
    std::vector<void*> live_;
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

// The provider of that number: each records and checks alike, under its own number.
template <std::uint32_t Number>
void* allocate_of(std::uint64_t size, std::uint64_t align) noexcept {
    return guarded([size, align] { return script().allocate(Number, size, align); });
}

template <std::uint32_t Number>
void release_of(void* block, std::uint64_t size, std::uint64_t align) noexcept {
    guarded([block, size, align] { script().release(Number, block, size, align); });
}

template <std::uint32_t Number>
constexpr RtProvider kProviderOf{.allocate = &allocate_of<Number>, .release = &release_of<Number>};

}  // namespace
}  // namespace nex::native

using nex::native::FileRecord;
using nex::native::guarded;
using nex::native::script;

const RtProvider nex_rt_heap = nex::native::kProviderOf<0>;

const RtProvider* nex_test_provider(std::uint32_t number) noexcept {
    switch (number) {
        case 0:
            return &nex_rt_heap;
        case 1:
            return &nex::native::kProviderOf<1>;
        case 2:
            return &nex::native::kProviderOf<2>;
        default:
            return nullptr;
    }
}

void* nex_test_adopt(std::uint32_t number, std::uint32_t provider, std::uint64_t size,
                     std::uint64_t align) noexcept {
    return guarded(
        [number, provider, size, align] { return script().adopt(number, provider, size, align); });
}

std::uint32_t nex_test_live(std::uint64_t at, const void** block, std::uint64_t* size) noexcept {
    return guarded([at, block, size] { return script().live(at, block, size); }) ? 1 : 0;
}

std::uint32_t nex_rt_vec_reserve(RtVec* vec, std::uint64_t additional, std::uint64_t stride,
                                 std::uint64_t align) noexcept {
    return nex::rt::reserve(*vec, additional, stride, align) ? 1 : 0;
}

void nex_rt_vec_release(const RtVec* vec, std::uint64_t stride, std::uint64_t align) noexcept {
    nex::rt::release(*vec, stride, align);
}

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
