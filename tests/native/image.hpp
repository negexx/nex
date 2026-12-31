// What the differential tests, their runner and the scripted runtime share. A test process puts the
// arguments of a function into an image: memory as native code expects it, laid out by ir::Layouts.
// The runner, a process of its own, only places the image and calls the function; it knows no
// types. The test process then reads the memory that the run left, as text that it can compare
// with what the interpreter gives.
#pragma once

#include "ir/eval.hpp"
#include "ir/ir.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {

// ----- Between the processes -----

// The files of one run, in the working directory of the runner.
inline constexpr std::string_view kProgramFile{"program.dll"};
inline constexpr std::string_view kImageFile{"image.bin"};
inline constexpr std::string_view kDumpFile{"dump.bin"};

// The environment of the scripted runtime: the file that it writes its events to, the opens and the
// closes that fail as numbers with a comma between them, and the number of the first File. Each is
// a const char* because the C runtime wants a text with a final NUL.
inline constexpr const char* kEventsVariable = "NEX_NATIVE_EVENTS";
inline constexpr const char* kOpensVariable = "NEX_NATIVE_FAILING_OPENS";
inline constexpr const char* kClosesVariable = "NEX_NATIVE_FAILING_CLOSES";
inline constexpr const char* kFirstFileVariable = "NEX_NATIVE_FIRST_FILE";

// How the runner ends where the function did not return: by a trap, or for a fault of the test.
// The requests for a block that fail, counted from 0 over all providers (ir::eval::Script).
inline constexpr const char* kAllocationsVariable = "NEX_SCRIPTED_ALLOCATIONS";

// The providers of the harness: the heap one and two more (scripted_rt.hpp).
inline constexpr std::uint32_t kProviders = 3;

inline constexpr int kTrapStatus = 40;
inline constexpr int kRunnerFault = 41;

// What a File points to, in an image and in the scripted runtime.
struct FileRecord {
    std::uint32_t resource{};
    std::uint32_t name_length{};
    std::array<char, 248> name{};
};

// ----- The image -----

// The address of the byte at target belongs in the eight bytes at `at`.
struct Relocation {
    std::uint64_t at{};
    std::uint64_t target{};

    friend bool operator==(const Relocation&, const Relocation&) = default;
};

// The eight bytes at `at` are to hold the address of a provider.
struct ProviderUse {
    std::uint64_t at{};
    std::uint32_t number{};

    friend bool operator==(const ProviderUse&, const ProviderUse&) = default;
};

// A block of a Vec that exists before the run: the runtime makes it, the bytes of the image from
// begin on are copied into it, and the eight bytes at `at` are to hold its address.
struct BlockUse {
    std::uint64_t at{};
    std::uint64_t begin{};
    std::uint64_t size{};
    std::uint32_t number{};
    std::uint32_t provider{};
    std::uint32_t align{};

    friend bool operator==(const BlockUse&, const BlockUse&) = default;
};

// Offsets, until it is placed: of each argument, and of the space for the result.
struct Image {
    std::vector<std::byte> bytes;
    std::vector<Relocation> relocations;
    std::vector<std::uint64_t> arguments;
    std::uint64_t result{};
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<ProviderUse> providers{};
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<BlockUse> blocks{};  // in the order of their numbers

    friend bool operator==(const Image&, const Image&) = default;
};

// A block that was not released when the call returned.
struct LiveBlock {
    std::uint64_t address{};
    std::vector<std::byte> bytes;

    friend bool operator==(const LiveBlock&, const LiveBlock&) = default;
};

// The memory after a call: the image, the program with its constants and its Files, and the blocks.
struct Dump {
    std::uint64_t image_base{};
    std::uint64_t program_base{};
    std::vector<std::byte> image;
    std::vector<std::byte> program;
    std::array<std::uint64_t, kProviders> providers{};  // the address of each
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<std::uint64_t> adopted{};  // of each block of the image, as it was made
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<LiveBlock> blocks{};

    friend bool operator==(const Dump&, const Dump&) = default;
};

[[nodiscard]] std::vector<std::byte> encode(const Image& image);
[[nodiscard]] std::vector<std::byte> encode(const Dump& dump);
// The error says that the bytes are cut off, or that an offset is outside the image.
[[nodiscard]] std::expected<Image, std::string> decode_image(std::span<const std::byte> bytes);
[[nodiscard]] std::expected<Dump, std::string> decode_dump(std::span<const std::byte> bytes);

// Writes the addresses into an image whose first byte is at the base.
void relocate(Image& image, std::uint64_t base);

// Writes the addresses of the providers and of the blocks that were made for the image, one for
// each of its blocks and in their order.
void write_pointers(Image& image, std::span<const std::uint64_t, kProviders> providers,
                    std::span<const std::uint64_t> blocks);

// ----- Values -----

// argument: of one parameter, by value. storage: of the caller, which a reference or a view names.
// block: the content of a block of a Vec that the run is given.
enum class Role : std::uint8_t { argument, result, storage, text, file, block };

// Something that has a place in an image.
struct Object {
    Role role{};
    std::uint64_t begin{};
    std::uint64_t size{};
    ir::TypeId type{};  // of the value, or of each element; of no meaning for text and file
    std::optional<std::uint64_t> count = std::nullopt;  // of elements, where a view names it
};

// The storages and texts are in the order of their objects, and keep their numbers after a run.
struct Marshalled {
    Image image;
    std::vector<Object> objects;
    std::vector<std::shared_ptr<ir::eval::Storage>> storages;
    std::vector<std::shared_ptr<const std::string>> texts;
    std::uint32_t first_file{};  // one more than the largest number of a File or Vec in it
};

// The image of a call. A reference must lead to a whole storage, and a view to elements of one. The
// error is a fault of the test: another view or reference, a value that does not suit its type, or
// a String, which native code does not have yet.
[[nodiscard]] std::expected<Marshalled, std::string>
marshal(const ir::Module& module, const ir::Function& function,
        std::span<const ir::eval::Value> arguments);

// The result and then each storage of the caller, as text:
//
//   -7   true   nothing     an integer, a bool, and no value
//   [1, 2]   case 1(5)      a struct or an array; an enum by the index of its case
//   "bc" in text 0 at 1     a str into an argument, by bytes; "bc" alone for any other
//   view 2 in storage 0 at 4        two elements, from the fourth byte on; of anything else, such
//   ref storage 1 at 8              as a global, what it leads to: view [1, 2] and ref 5
//   file 0 a.bin
//   vec [1, 2] capacity 3 provider 0        a Vec; its number is in the events of the interpreter
//   allocator 1
struct Left {
    std::string result;
    std::vector<std::string> storage;

    friend bool operator==(const Left&, const Left&) = default;
};

// From the memory after a native call. The error is what no correct program does: a value that its
// type does not have, a pointer to nothing, or a write outside the result and the storages.
[[nodiscard]] std::expected<Left, std::string> read_back(const ir::Module& module,
                                                         const Marshalled& call, const Dump& dump);

// From the interpreter, which changes the storages in place.
[[nodiscard]] Left describe(const ir::Module& module, const Marshalled& call,
                            const ir::eval::Value& result);

}  // namespace nex::native
