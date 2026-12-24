// Many short lists, by a dense number, all of their elements in one array: eight bytes for each
// list, and no allocation of its own. Made at once from the elements in the order in which they
// were found, each with the number of its list, or list by list; a list keeps its order.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace nex {

// No list of a program is long enough to need more than four bytes for its place.
template <typename T> class Rows {
public:
    Rows() = default;

    // The numbers are below count.
    Rows(std::size_t count, std::span<const std::pair<std::uint32_t, T>> found)
        : rows_(count), items_(found.size()) {
        for (const auto& [row, item] : found) {
            ++rows_[row].size;
        }
        std::uint32_t first = 0;
        for (Row& row : rows_) {
            row.first = first;
            first += std::exchange(row.size, 0);
        }
        for (const auto& [row, item] : found) {
            items_[rows_[row].first + rows_[row].size++] = item;
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return rows_.size(); }

    // Valid until a list is added.
    [[nodiscard]] auto operator[](this auto&& self, std::size_t row) noexcept {
        const Row at = self.rows_[row];
        return std::span{self.items_}.subspan(at.first, at.size);
    }

    // A list after the last, of elements that are not in one of these.
    void add(std::span<const T> items) {
        rows_.push_back({.first = static_cast<std::uint32_t>(items_.size()),
                         .size = static_cast<std::uint32_t>(items.size())});
        items_.insert(items_.end(), items.begin(), items.end());
    }

    // A list after the last, a copy of one of those that are there.
    void add_copy_of(std::size_t row) {
        const Row from = rows_[row];
        const auto first = static_cast<std::uint32_t>(items_.size());
        items_.resize(items_.size() + from.size);
        for (std::uint32_t at = 0; at < from.size; ++at) {
            items_[first + at] = items_[from.first + at];
        }
        rows_.push_back({.first = first, .size = from.size});
    }

private:
    struct Row {
        std::uint32_t first{};
        std::uint32_t size{};
    };

    std::vector<Row> rows_;
    std::vector<T> items_;
};

}  // namespace nex
