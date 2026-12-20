// A hash map that only grows, for the memos of the checker: the entries lie in one vector, and a
// table of their numbers is probed from the hash of the key, so an entry costs little more than it
// holds. Nothing walks the map, so no output depends on the hash.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nex::analysis {

// The key is the numbers that it is made of.
template <std::size_t Words, class Value> class FlatMap {
public:
    using Key = std::array<std::uint32_t, Words>;

    // The value under the key, or nullopt. A copy, so that it outlives what is inserted next.
    [[nodiscard]] std::optional<Value> find(const Key& key) const noexcept {
        if (slots_.empty()) {
            return std::nullopt;
        }
        const std::uint32_t number = slots_[slot_of(key)];
        return number == 0 ? std::nullopt : std::optional{entries_[number - 1].value};
    }

    // Keeps the value under a key that the map does not hold.
    void insert(const Key& key, const Value& value) {
        // Half of the slots at most are taken, so a probe ends soon.
        if (2 * (entries_.size() + 1) > slots_.size()) {
            grow();
        }
        entries_.push_back(Entry{.key = key, .value = value});
        slots_[slot_of(key)] = static_cast<std::uint32_t>(entries_.size());
    }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Entry {
        Key key;
        Value value;
    };

    static constexpr std::size_t kFirstSlots = 16;
    // The multiplier of Fibonacci hashing, 2 to the 64 over the golden ratio.
    static constexpr std::uint64_t kMultiplier = 0x9e37'79b9'7f4a'7c15;
    static constexpr unsigned kHalf = 32;

    // The slot that holds the key, or else the free one where it goes. The slots are a power of
    // two in number, and not all taken.
    [[nodiscard]] std::size_t slot_of(const Key& key) const noexcept {
        std::uint64_t hash = 0;
        for (const std::uint32_t word : key) {
            hash = (hash ^ word) * kMultiplier;
            hash ^= hash >> kHalf;
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t slot = static_cast<std::size_t>(hash) & mask;
        while (slots_[slot] != 0 && entries_[slots_[slot] - 1].key != key) {
            slot = (slot + 1) & mask;
        }
        return slot;
    }

    void grow() {
        slots_.assign(slots_.empty() ? kFirstSlots : 2 * slots_.size(), 0);
        for (std::size_t at = 0; at < entries_.size(); ++at) {
            slots_[slot_of(entries_[at].key)] = static_cast<std::uint32_t>(at + 1);
        }
    }

    std::vector<Entry> entries_;
    std::vector<std::uint32_t> slots_;  // the number of an entry plus 1, or 0 where free
};

}  // namespace nex::analysis
