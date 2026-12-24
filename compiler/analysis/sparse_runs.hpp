// A table by a dense key, such as ExprId.index, where few keys have anything: four bytes for each
// key, and for a key that has one a run of elements, which lies with those of other keys in blocks
// that never move. So a run costs no allocation of its own, and a span of one stays valid while
// the runs of other keys are made and erased.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nex::analysis {

template <class Element> class SparseRuns {
public:
    SparseRuns() = default;

    // The keys that are known to come are below keys.
    explicit SparseRuns(std::size_t keys) : numbers_(keys) {}

    // The run of the key, or an empty span where it has none.
    [[nodiscard]] auto find(this auto&& self, std::size_t key) noexcept {
        using Found = decltype(std::span{self.blocks_.front()});
        if (key >= self.numbers_.size() || self.numbers_[key] == 0) {
            return Found{};
        }
        const Run& run = self.runs_[self.numbers_[key] - 1];
        return run.live ? std::span{self.blocks_[run.block]}.subspan(run.first, run.size) : Found{};
    }

    // The run of the key, made of size copies of fill where it has none. The size of a run of a key
    // is always the same, and not 0.
    std::span<Element> claim(std::size_t key, std::size_t size, const Element& fill) {
        if (const std::span<Element> found = find(key); !found.empty()) {
            return found;
        }
        if (key >= numbers_.size()) {
            numbers_.resize(key + 1);
        }
        if (numbers_[key] == 0) {
            runs_.push_back(store(size));
            numbers_[key] = static_cast<std::uint32_t>(runs_.size());
        }
        Run& run = runs_[numbers_[key] - 1];
        run.live = true;
        ++count_;
        const std::span<Element> made = std::span{blocks_[run.block]}.subspan(run.first, run.size);
        std::ranges::fill(made, fill);
        return made;
    }

    // Leaves the key without a run. Its place is kept for the run that it may get again.
    void erase(std::size_t key) noexcept {
        if (!find(key).empty()) {
            runs_[numbers_[key] - 1].live = false;
            --count_;
        }
    }

    void clear() noexcept {
        std::ranges::fill(numbers_, 0U);
        runs_.clear();
        blocks_.clear();
        count_ = 0;
    }

    // The keys that have a run.
    [[nodiscard]] std::size_t count() const noexcept { return count_; }

    // A bound of the keys: none that has a run is at it or above.
    [[nodiscard]] std::size_t keys() const noexcept { return numbers_.size(); }

private:
    struct Run {
        std::uint32_t block{};
        std::uint32_t first{};
        std::uint32_t size{};
        bool live{};
    };

    static constexpr std::size_t kFirstBlock = 8;
    static constexpr std::size_t kBlock = 1024;

    // A place for size elements. A block is reserved once and never filled beyond that, so what is
    // in it stays where it is.
    [[nodiscard]] Run store(std::size_t size) {
        if (blocks_.empty() || blocks_.back().capacity() - blocks_.back().size() < size) {
            const std::size_t next =
                blocks_.empty() ? kFirstBlock : std::min(2 * blocks_.back().capacity(), kBlock);
            blocks_.emplace_back().reserve(std::max(next, size));
        }
        std::vector<Element>& block = blocks_.back();
        const std::size_t first = block.size();
        block.resize(first + size);
        return Run{.block = static_cast<std::uint32_t>(blocks_.size() - 1),
                   .first = static_cast<std::uint32_t>(first),
                   .size = static_cast<std::uint32_t>(size),
                   .live = false};
    }

    std::vector<std::uint32_t> numbers_;  // by key: the number of its run plus 1, or 0
    std::vector<Run> runs_;
    std::vector<std::vector<Element>> blocks_;
    std::size_t count_{};
};

}  // namespace nex::analysis
