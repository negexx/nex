#include "ir/fakes.hpp"

#include "ir/eval.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir::eval {
namespace {

[[nodiscard]] std::optional<std::uint32_t> resource_of(const Value& value) noexcept {
    if (const auto* file = std::get_if<FakeFile>(&value.data)) {
        return file->resource;
    }
    if (const auto* string = std::get_if<FakeString>(&value.data)) {
        return string->resource;
    }
    if (const auto* buffer = std::get_if<FakeBuffer>(&value.data)) {
        return buffer->resource;
    }
    return std::nullopt;
}

// The storage that a view or a reference names; a null pointer for any other value.
[[nodiscard]] const Storage* storage_of(const Value& value) noexcept {
    if (const auto* reference = std::get_if<Reference>(&value.data)) {
        return reference->target.storage.get();
    }
    if (const auto* window = std::get_if<Window>(&value.data)) {
        return window->base.storage.get();
    }
    return nullptr;
}

// One more than the largest resource in the values and in all that they lead to, or 0.
[[nodiscard]] std::uint32_t first_free_resource(std::span<const Value> values) {
    std::uint32_t free = 0;
    std::set<const Storage*> seen;
    std::vector<std::span<const Value>> left{values};
    while (!left.empty()) {
        const std::span<const Value> next = left.back();
        left.pop_back();
        for (const Value& value : next) {
            if (const std::optional<std::uint32_t> resource = resource_of(value)) {
                free = std::max(free, *resource + 1);
            }
            if (!parts_of(value).empty()) {
                left.push_back(parts_of(value));
            }
            const Storage* storage = storage_of(value);
            if (storage != nullptr && seen.insert(storage).second) {
                left.emplace_back(&storage->value, 1);
            }
        }
    }
    return free;
}

}  // namespace

Fakes::Fakes(Script script, std::span<const Value> arguments)
    : script_{std::move(script)}, next_resource_{first_free_resource(arguments)} {}

std::optional<Value> Fakes::open(std::string_view path) {
    if (std::ranges::contains(script_.failing_opens, opens_++)) {
        return std::nullopt;
    }
    const std::uint32_t resource = next_resource_++;
    events_.push_back({.kind = EventKind::opened, .resource = resource, .name = std::string{path}});
    return file(resource, std::string{path});
}

bool Fakes::close(const FakeFile& file) {
    events_.push_back({.kind = EventKind::closed, .resource = file.resource, .name = file.name});
    return !std::ranges::contains(script_.failing_closes, closes_++);
}

// Nothing here can wrap: length is at most capacity, and most is found by a division.
bool Fakes::reserve(FakeBuffer& buffer, std::uint64_t additional, std::uint64_t element_bytes) {
    const std::uint64_t length = buffer.elements.size();
    if (additional <= buffer.capacity - length) {
        return true;
    }
    const std::uint64_t most = element_bytes == 0 ? std::numeric_limits<std::uint64_t>::max()
                                                  : kAddressableBytes / element_bytes;
    if (length > most || additional > most - length ||
        std::ranges::contains(script_.failing_allocations, allocations_++)) {
        return false;
    }
    buffer.capacity = length + additional;
    events_.push_back(
        {.kind = EventKind::allocated, .resource = buffer.resource, .name = "Buffer"});
    return true;
}

Value file(std::uint32_t resource, std::string name) {
    return {.data = FakeFile{.resource = resource, .name = std::move(name)}};
}

Value string(std::uint32_t resource, std::string bytes) {
    return {.data = FakeString{.resource = resource,
                               .bytes = std::make_shared<const std::string>(std::move(bytes))}};
}

Value buffer(std::uint32_t resource, std::vector<Value> elements, std::uint64_t spare) {
    const std::uint64_t capacity = elements.size() + spare;
    return {.data = FakeBuffer{
                .resource = resource, .capacity = capacity, .elements = std::move(elements)}};
}

std::string to_string(const Event& event) {
    using enum EventKind;
    switch (event.kind) {
        case opened:
            return std::format("opened {} {}", event.resource, event.name);
        case closed:
            return std::format("closed {} {}", event.resource, event.name);
        case cleaned:
            return std::format("cleaned {} {}", event.resource, event.name);
        case allocated:
            return std::format("allocated {} {}", event.resource, event.name);
        case called:
            return std::format("called {}", event.name);
        case failed:
            return std::format("failed {}", event.resource);
    }
    std::unreachable();
}

std::span<const Value> parts_of(const Value& value) noexcept {
    if (const auto* parts = std::get_if<Parts>(&value.data)) {
        return parts->values;
    }
    if (const auto* chosen = std::get_if<Chosen>(&value.data)) {
        return chosen->payloads;
    }
    if (const auto* buffer = std::get_if<FakeBuffer>(&value.data)) {
        return buffer->elements;
    }
    return {};
}

void Fakes::entered(std::string function) {
    events_.push_back({.kind = EventKind::called, .resource = 0, .name = std::move(function)});
}

void Fakes::failed(std::uint32_t failure) {
    events_.push_back({.kind = EventKind::failed, .resource = failure, .name = {}});
}

void Fakes::clean(const Value& value) {
    struct Visit {
        const Value* value;
        bool parts_are_done;
    };

    const auto cleaned = [this](std::uint32_t resource, std::string name) {
        events_.push_back(
            {.kind = EventKind::cleaned, .resource = resource, .name = std::move(name)});
    };
    // The last one in is the first one out, which is the reverse order.
    std::vector<Visit> left{{.value = &value, .parts_are_done = false}};
    while (!left.empty()) {
        const auto [visited, parts_are_done] = left.back();
        left.pop_back();
        if (const auto* file = std::get_if<FakeFile>(&visited->data)) {
            cleaned(file->resource, file->name);
            continue;
        }
        if (const auto* string = std::get_if<FakeString>(&visited->data)) {
            cleaned(string->resource, "String");
            continue;
        }
        if (const auto* buffer = std::get_if<FakeBuffer>(&visited->data)) {
            if (parts_are_done) {
                cleaned(buffer->resource, "Buffer");
                continue;
            }
            left.push_back({.value = visited, .parts_are_done = true});
        }
        for (const Value& part : parts_of(*visited)) {
            left.push_back({.value = &part, .parts_are_done = false});
        }
    }
}

}  // namespace nex::ir::eval
