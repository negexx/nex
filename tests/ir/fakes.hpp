// The scripted File, Buffer and String of the test interpreter, and the events they record.
#pragma once

#include "ir/eval.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::ir::eval {

// Owners to pass as arguments. Each needs a resource of its own.
[[nodiscard]] Value file(std::uint32_t resource, std::string name);
[[nodiscard]] Value string(std::uint32_t resource, std::string bytes);
[[nodiscard]] Value buffer(std::uint32_t resource, std::vector<Value> elements = {},
                           std::uint64_t spare = 0);

// The most bytes that one Buffer may hold: what an isize counts. It is the most that a native
// backend can address in one object, as the distance between two elements must fit an isize.
inline constexpr std::uint64_t kAddressableBytes = std::numeric_limits<std::int64_t>::max();

// What the outside world does in one run, and the events of it.
class Fakes {
public:
    // The arguments, whose resources the new ones must not repeat.
    Fakes(Script script, std::span<const Value> arguments);

    void entered(std::string function);

    // Records the failure of this number.
    void failed(std::uint32_t failure);

    // Cleans up what the value holds: its parts from the last to the first, and a Buffer after its
    // elements.
    void clean(const Value& value);

    // A File, or none where the script makes the open fail.
    [[nodiscard]] std::optional<Value> open(std::string_view path);

    // Whether the close succeeds. The File is gone either way.
    [[nodiscard]] bool close(const FakeFile& file);

    // Whether there is room for that many more elements of that size, after an allocation where it
    // is needed.
    [[nodiscard]] bool reserve(FakeBuffer& buffer, std::uint64_t additional,
                               std::uint64_t element_bytes);

    [[nodiscard]] std::vector<Event> take_events() { return std::move(events_); }

private:
    Script script_;
    std::uint32_t next_resource_;
    std::uint32_t opens_{};
    std::uint32_t closes_{};
    std::uint32_t allocations_{};
    std::vector<Event> events_;
};

// The fields, elements or active payloads of a value; none for any other.
[[nodiscard]] std::span<const Value> parts_of(const Value& value) noexcept;

}  // namespace nex::ir::eval
