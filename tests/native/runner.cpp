// Calls one function of a linked program in a process of its own, so that a trap, a crash or an
// endless loop ends no test:
//
//   native_runner <symbol>
//
// The files are in the working directory (image.hpp). The symbol is a probe, which takes pointers
// to the result and to each argument, so nothing here depends on a type. When the function returns,
// the memory of the image and of the program are written out; a trap ends the process before that.
#include "native/image.hpp"
#include "native/scripted_rt.hpp"

#ifdef _MSC_VER
#pragma warning(push)
// C4668 is an error under /w14668, and the Windows SDK headers use undefined macros in #if
#pragma warning(disable : 4668)
#endif
// NOLINTNEXTLINE(misc-include-cleaner): windows.h sets the architecture the headers below need
#include <windows.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
// The headers that declare what is used. They come after windows.h, which sets the target
// architecture macros that they cannot do without.
#include <errhandlingapi.h>
#include <libloaderapi.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <psapi.h>
#include <winbase.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {
namespace {

namespace fs = std::filesystem;

using Done = std::expected<void, std::string>;
using Probe = void (*)(void* result, void* const* arguments);

[[nodiscard]] std::string read_file(std::string_view name) {
    std::ifstream file(fs::path{name}, std::ios::binary);
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] bool write_file(std::string_view name, std::span<const std::byte> bytes) {
    std::string text(bytes.size(), '\0');
    std::ranges::copy(bytes, std::as_writable_bytes(std::span{text}).begin());
    std::ofstream file(fs::path{name}, std::ios::binary);
    file << text;
    file.close();
    return !file.fail();
}

// A function that the program exports, found by its name.
template <typename Function> [[nodiscard]] Function exported(HMODULE program, const char* name) {
    return std::bit_cast<Function>(std::bit_cast<std::uintptr_t>(GetProcAddress(program, name)));
}

// The functions of scripted_rt.hpp in the program.
struct Runtime {
    decltype(&nex_test_provider) provider{};
    decltype(&nex_test_adopt) adopt{};
    decltype(&nex_test_live) live{};
};

// The addresses of the providers and, for each block of the image, a block of the runtime with what
// the image holds for it. The image is placed already.
struct Placed {
    std::array<std::uint64_t, kProviders> providers{};
    std::vector<std::uint64_t> blocks;
};

[[nodiscard]] std::expected<Placed, std::string> place(const Runtime& runtime, Image& image) {
    Placed placed;
    for (std::uint32_t at = 0; at < kProviders; ++at) {
        placed.providers.at(at) = std::bit_cast<std::uintptr_t>(runtime.provider(at));
    }
    std::vector<void*> made;
    for (const BlockUse& block : image.blocks) {
        made.push_back(runtime.adopt(block.number, block.provider, block.size, block.align));
        if (made.back() == nullptr) {
            return std::unexpected("a block of an argument cannot be made");
        }
        placed.blocks.push_back(std::bit_cast<std::uintptr_t>(made.back()));
    }
    write_pointers(image, placed.providers, placed.blocks);
    // After the addresses are written, as a block may hold another Vec.
    for (const auto& [block, to] : std::views::zip(image.blocks, made)) {
        std::ranges::copy(std::span{image.bytes}.subspan(block.begin, block.size),
                          static_cast<std::byte*>(to));
    }
    return placed;
}

[[nodiscard]] std::vector<LiveBlock> live_blocks(const Runtime& runtime) {
    std::vector<LiveBlock> blocks;
    const void* block = nullptr;
    std::uint64_t size = 0;
    for (std::uint64_t at = 0; runtime.live(at, &block, &size) != 0; ++at) {
        const std::span bytes{static_cast<const std::byte*>(block), size};
        blocks.push_back({.address = std::bit_cast<std::uintptr_t>(block),
                          .bytes = {bytes.begin(), bytes.end()}});
    }
    return blocks;
}

[[nodiscard]] Done call(const char* symbol) {
    const std::string bytes = read_file(kImageFile);
    auto image = decode_image(std::as_bytes(std::span{bytes}));
    if (!image) {
        return std::unexpected(image.error());
    }
    // The absolute path: a bare name would be looked for elsewhere first.
    auto* const program = LoadLibraryW(fs::absolute(kProgramFile).c_str());
    if (program == nullptr) {
        return std::unexpected("the program cannot be loaded");
    }
    MODULEINFO loaded{};
    if (GetModuleInformation(GetCurrentProcess(), program, &loaded, sizeof loaded) == 0) {
        return std::unexpected("the program has no size");
    }
    const auto probe = exported<Probe>(program, symbol);
    const Runtime runtime{.provider =
                              exported<decltype(&nex_test_provider)>(program, "nex_test_provider"),
                          .adopt = exported<decltype(&nex_test_adopt)>(program, "nex_test_adopt"),
                          .live = exported<decltype(&nex_test_live)>(program, "nex_test_live")};
    if (runtime.provider == nullptr || runtime.adopt == nullptr || runtime.live == nullptr) {
        return std::unexpected("the program has no scripted runtime");
    }
    if (probe == nullptr) {
        return std::unexpected("the program has no such symbol");
    }

    const std::span<std::byte> memory{image->bytes};
    const auto base = std::bit_cast<std::uintptr_t>(memory.data());
    relocate(*image, base);
    const auto placed = place(runtime, *image);
    if (!placed) {
        return std::unexpected(placed.error());
    }
    std::vector<void*> arguments;
    for (const std::uint64_t argument : image->arguments) {
        arguments.push_back(memory.subspan(argument).data());
    }
    probe(memory.subspan(image->result).data(), arguments.data());

    const std::span own{static_cast<const std::byte*>(loaded.lpBaseOfDll), loaded.SizeOfImage};
    const Dump dump{.image_base = base,
                    .program_base = std::bit_cast<std::uintptr_t>(loaded.lpBaseOfDll),
                    .image = image->bytes,
                    .program = {own.begin(), own.end()},
                    .providers = placed->providers,
                    .adopted = placed->blocks,
                    .blocks = live_blocks(runtime)};
    if (!write_file(kDumpFile, encode(dump))) {
        return std::unexpected("the memory cannot be written out");
    }
    return {};
}

[[nodiscard]] int run(std::span<char* const> arguments) {
    // A crash is to end the process at once, with no window that waits for a user.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (arguments.size() != 2) {
        std::println(stderr, "usage: native_runner <symbol>");
        return kRunnerFault;
    }
    if (const Done done = call(arguments[1]); !done) {
        std::println(stderr, "native_runner: {}", done.error());
        return kRunnerFault;
    }
    return 0;
}

}  // namespace
}  // namespace nex::native

int main(int argc, char** argv) {
    return nex::native::run(std::span(argv, static_cast<std::size_t>(argc)));
}
