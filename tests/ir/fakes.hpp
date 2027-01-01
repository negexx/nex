// The scripted File, Vec and String of the test interpreter, and the events they record.
#pragma once

#include "ir/eval.hpp"
#include "ir/layout.hpp"

#include <cstdint>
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
[[nodiscard]] Value vec(std::uint32_t resource, std::vector<Value> elements = {},
                        std::uint64_t spare = 0);

// What the outside world does in one run, and the events of it.
class Fakes {
public:
    // The arguments, whose resources the new ones must not repeat.
    Fakes(Script script, std::span<const Value> arguments);

    void entered(std::string function);

    // Records the failure of this number.
    void failed(std::uint32_t failure);

    // Gives a Vec that has memory a block, where it has none yet: one that the run was given.
    void adopt(FakeVec& vec, const TypeLayout& element);

    // Cleans up the value alone, without its parts: a File, a String or a Vec, whose block is
    // released first. There is nothing to do for any other.
    void clean(const Value& value);

    // A File, or none where the script makes the open fail.
    [[nodiscard]] std::optional<Value> open(std::string_view path);

    // Whether the close succeeds. The File is gone either way.
    [[nodiscard]] bool close(const FakeFile& file);

    // An empty Vec of the provider.
    [[nodiscard]] Value new_vec(std::uint32_t provider);

    // A Vec of the elements with room for no more, or none where the script makes the request fail.
    [[nodiscard]] std::optional<Value> clone_vec(std::vector<Value> elements,
                                                 std::uint32_t provider, const TypeLayout& element);

    // Whether there is room for that many more elements of that layout, after an allocation where
    // it is needed. A new block is filled before the old one is released.
    [[nodiscard]] bool reserve(FakeVec& vec, std::uint64_t additional, const TypeLayout& element);

    [[nodiscard]] std::vector<Event> take_events() { return std::move(events_); }

private:
    // Whether the Vec can have the capacity, which needs a request unless its elements have no
    // size.
    [[nodiscard]] bool move_to(FakeVec& vec, std::uint64_t capacity, const TypeLayout& element);
    [[nodiscard]] VecBlock new_block(std::uint64_t capacity, const TypeLayout& element);
    void record(EventKind kind, const VecBlock& block, std::uint32_t provider);

    Script script_;
    std::uint32_t next_resource_;
    std::uint32_t next_vec_;  // apart, as native code gives a Vec no number
    std::uint32_t opens_{};
    std::uint32_t closes_{};
    std::uint32_t allocations_{};
    std::uint32_t blocks_{};
    std::vector<Event> events_;
};

// The fields, elements or active payloads of a value; none for any other.
[[nodiscard]] std::span<const Value> parts_of(const Value& value) noexcept;

}  // namespace nex::ir::eval
