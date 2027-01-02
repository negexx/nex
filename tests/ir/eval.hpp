// The test interpreter of the IR (slice 9). It runs a module that verifies and reports what a
// native program could not: a value that is used, moved or dropped while it is empty, one that is
// overwritten or left behind while it is held, and a write to a global.
#pragma once

#include "ir/ir.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::ir::eval {

struct Storage;

// The way into a payload. The case may still have to be made, so its number of payloads is here.
struct PayloadStep {
    TypeId type{};  // of the enum
    std::uint32_t case_index{};
    std::uint32_t count{};

    friend bool operator==(const PayloadStep&, const PayloadStep&) = default;
};

struct PathStep {
    std::uint64_t index{};  // of the field, element or payload
    std::optional<PayloadStep> payload = std::nullopt;

    friend bool operator==(const PathStep&, const PathStep&) = default;
};

// A part of a storage. It is found again at each use, so it never dangles: what it led to may be
// empty, which a use reports.
struct Location {
    std::shared_ptr<Storage> storage;
    std::vector<PathStep> path;

    friend bool operator==(const Location&, const Location&) = default;
};

// An integer. Zero is never negative.
struct Number {
    std::uint64_t magnitude{};
    bool negative{};

    friend bool operator==(const Number&, const Number&) = default;
};

// A str: a range of bytes that live elsewhere.
struct Text {
    std::shared_ptr<const std::string> bytes;
    std::uint64_t offset{};
    std::uint64_t length{};

    friend bool operator==(const Text&, const Text&) = default;
};

// The bytes, which live as long as the Text does.
[[nodiscard]] inline std::string_view bytes_of(const Text& text) {
    return std::string_view{*text.bytes}.substr(static_cast<std::size_t>(text.offset),
                                                static_cast<std::size_t>(text.length));
}

struct Reference {
    Location target;

    friend bool operator==(const Reference&, const Reference&) = default;
};

// A View or a ViewMut: a range of the elements of the array or Vec at base. Two are equal when
// they are the same range of the same storage.
struct Window {
    Location base;
    std::uint64_t offset{};
    std::uint64_t length{};

    friend bool operator==(const Window&, const Window&) = default;
};

struct Value;

// The fields of a struct or the elements of an array.
// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so copying one copies its parts
struct Parts {
    std::vector<Value> values;

    friend bool operator==(const Parts& a, const Parts& b);
};

// An enum. Until set_case it is being built, and counts as empty.
// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so copying one copies its parts
struct Chosen {
    std::uint32_t case_index{};
    std::vector<Value> payloads;
    bool set{};

    friend bool operator==(const Chosen& a, const Chosen& b);
};

// The fake owners. A resource is the number that tells one from another in the events.
struct FakeFile {
    std::uint32_t resource{};
    std::string name;

    friend bool operator==(const FakeFile&, const FakeFile&) = default;
};

struct FakeString {
    std::uint32_t resource{};
    std::shared_ptr<const std::string> bytes;

    friend bool operator==(const FakeString&, const FakeString&) = default;
};

// The memory of a Vec: the number that tells one block from another, its bytes and alignment.
struct VecBlock {
    std::uint32_t number{};
    std::uint64_t size{};
    std::uint32_t align{};
};

// An Allocator: the number of its provider, 0 for the heap.
struct FakeAllocator {
    std::uint32_t provider{};

    friend bool operator==(const FakeAllocator&, const FakeAllocator&) = default;
};

// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so copying one copies its parts
struct FakeVec {
    std::uint32_t resource{};
    std::uint64_t capacity{};  // in elements
    std::vector<Value> elements;
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::uint32_t provider{};  // of the allocator that it was made with; 0 is the heap
    // None until it has memory. A Vec of elements of size zero never has one.
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::optional<VecBlock> block = std::nullopt;

    // Two are equal whatever their blocks are, which the events tell.
    friend bool operator==(const FakeVec& a, const FakeVec& b);
};

// What a value may be. A copy copies its parts too, so it recurses; eval.cpp defines it, once.
struct ValueData : std::variant<std::monostate, Number, bool, Text, Reference, Window, Parts,
                                Chosen, FakeFile, FakeString, FakeVec, FakeAllocator> {
    using variant::variant;

    ValueData() = default;
    ValueData(const ValueData& other);
    ValueData(ValueData&& other) noexcept = default;

    ValueData& operator=(const ValueData& other);

    ValueData& operator=(ValueData&& other) noexcept = default;
    ~ValueData() = default;
};

// A value, or none: monostate is empty. The parts of a value are values, each held or empty.
// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so copying one copies its parts
struct Value {
    ValueData data;

    friend bool operator==(const Value& a, const Value& b);
};

// What a slot, a global or a test keeps a value in. Views and references name it by its address.
struct Storage {
    Value value;
    bool read_only{};  // of a global
};

[[nodiscard]] Value number(std::uint64_t magnitude, bool negative = false);
[[nodiscard]] Value text(std::string bytes);
[[nodiscard]] Value parts(std::vector<Value> values);
[[nodiscard]] Value chosen(std::uint32_t case_index, std::vector<Value> payloads = {});
[[nodiscard]] Value allocator(std::uint32_t provider);

// A caller's storage, to view, to lend and to look at after the run.
[[nodiscard]] std::shared_ptr<Storage> store(Value value);
[[nodiscard]] Value reference_to(std::shared_ptr<Storage> storage);
// Of all elements of the array or Vec in the storage.
[[nodiscard]] Value view_of(std::shared_ptr<Storage> storage);

// Which calls fail, each kind counted from 0 over the whole run. An allocation is one request for
// a block: a Vec grows as runtime/vec_growth.hpp says, and one that cannot, or that needs no
// memory, asks for none, whatever the script says.
struct Script {
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<std::uint32_t> failing_opens = {};
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<std::uint32_t> failing_closes = {};
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<std::uint32_t> failing_allocations = {};
};

// An instruction and a terminator are one step each, and so is each part that a copy makes.
struct Limits {
    std::uint64_t steps = 1'000'000;
    std::uint32_t depth = 1'000;  // calls that are open at once, the first one included
};

struct Trap {
    TrapKind kind{};
    Span span{};
};

// The IR is wrong, or the arguments are.
struct Fault {
    std::string message;
    FunctionId function{};
    BlockId block{};
};

enum class LimitKind : std::uint8_t { steps, depth };

struct LimitReached {
    LimitKind kind{};
};

// opened: an open that succeeds. closed: a close, whether it fails or not. cleaned: a drop, or the
// cleanup by a built-in of what it took. called: a function of the
// module is entered, the first one included. failed: a failure of a test is recorded. allocated
// and released: a block of a Vec. vec_cleaned: the Vec itself
// is cleaned up, which native code has no event for.
enum class EventKind : std::uint8_t {
    opened,
    closed,
    cleaned,
    allocated,
    released,
    vec_cleaned,
    called,
    failed
};

struct Event {
    EventKind kind{};
    // 0 for called; of failed, the place in Outcome::failures; of allocated and released, the
    // number of the block.
    std::uint32_t resource{};
    // A File's path, "Vec", "String" or the function; none of failed, allocated and released.
    std::string name;
    // Of allocated and released.
    std::uint32_t provider = 0;
    std::uint64_t size = 0;
    std::uint32_t align = 0;

    friend bool operator==(const Event&, const Event&) = default;
};

// Such as "cleaned 0 a.bin", "called m.f", "failed 0" and "allocated 0 provider 0 size 8 align 8".
[[nodiscard]] std::string to_string(const Event& event);

// A failure of a test: an expectation that is not met, or an error that is passed on.
struct Failure {
    Span site{};  // the call of the expectation, or the ? that passes the error on
    // Copies, from before any cleanup. expect_equal: the actual value and the expected one;
    // expect_error: the Result and the expected error; fail_test: the error, and none for void.
    std::vector<Value> values;
};

struct Outcome {
    // The Value of a function that returns nothing is empty.
    std::variant<Value, Trap, Fault, LimitReached> end;
    std::vector<Event> events;
    // In the order in which they are recorded: an expectation at once, and the error of a fail_test
    // where its function returns, after the drops. A trap or a fault before that leaves it out.
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<Failure> failures = {};
};

// Runs a function on the arguments, one for each parameter. An operand whose type needs cleanup is
// moved out of its slot, and any other is copied. The files that the run opens are numbered from
// 0, or from after the largest resource in the arguments.
[[nodiscard]] Outcome run(const Module& module, FunctionId function, std::vector<Value> arguments,
                          const Script& script, const Limits& limits = {});

}  // namespace nex::ir::eval
