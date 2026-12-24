// What each instruction and terminator of a graph mentions: the temporary it defines, the
// temporaries it reads and the locals it reads or writes. The verifier and the move checker read
// graphs through it, so that each of them says what an instruction does once.
#pragma once

#include "analysis/flow/graph.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::flow::detail {

// A list that holds up to Held elements in itself, so that what most instructions mention allocates
// nothing. Only a longer one, as the arguments of a call may be, goes to the heap, all of it.
template <class Element, std::size_t Held> class ShortList {
public:
    [[nodiscard]] const Element* begin() const noexcept {
        return size_ > Held ? long_.data() : short_.data();
    }

    [[nodiscard]] const Element* end() const noexcept {
        return std::next(begin(), static_cast<std::ptrdiff_t>(size_));
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    // Keeps the storage that it has.
    void clear() noexcept {
        size_ = 0;
        long_.clear();
    }

    void push_back(const Element& element) {
        if (size_ < Held) {
            std::span{short_}[size_] = element;
        } else {
            if (size_ == Held) {
                long_.assign(short_.begin(), short_.end());
            }
            long_.push_back(element);
        }
        ++size_;
    }

    template <std::ranges::input_range Range> void append_range(Range&& elements) {
        std::ranges::for_each(std::forward<Range>(elements),
                              [this](const Element& element) { push_back(element); });
    }

    void assign(std::initializer_list<Element> elements) {
        clear();
        append_range(elements);
    }

private:
    std::array<Element, Held> short_{};
    std::vector<Element> long_;  // all elements, once there are more than Held
    std::size_t size_{};
};

// A marker (Begin, EndScope) names nothing here, as it is no use.
struct Mentions {
    std::optional<TempId> defined = std::nullopt;
    ShortList<TempId, 3> read;
    ShortList<LocalId, 1> locals;  // read or written
};

[[nodiscard]] Mentions mentions_of(const Instruction& instruction);
// The graph has the place that a case test asks about.
[[nodiscard]] Mentions mentions_of(const Graph& graph, const Terminator& terminator);

// The same, into mentions that the caller keeps, so that a walk of a graph reuses their storage.
void mentions_into(const Instruction& instruction, Mentions& mentions);
void mentions_into(const Graph& graph, const Terminator& terminator, Mentions& mentions);

}  // namespace nex::analysis::flow::detail
