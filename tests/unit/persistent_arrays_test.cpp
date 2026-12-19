// The hash-consed arrays that hold type arguments: one handle for one content, however it was
// built, and what an operation adds to the store.
#include "analysis/persistent_arrays.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace {

using nex::analysis::ArrayRef;
using nex::analysis::PersistentArrays;

// Around the sizes at which the height changes: 16, 256 and 4,096.
constexpr std::array<std::uint32_t, 8> kLengths{0, 1, 15, 16, 17, 256, 257, 4'097};

// 1, 2, 3 and so on.
[[nodiscard]] std::vector<std::uint32_t> counting(std::uint32_t length) {
    std::vector<std::uint32_t> elements(length);
    std::iota(elements.begin(), elements.end(), 1U);
    return elements;
}

[[nodiscard]] std::vector<std::uint32_t> elements_of(const PersistentArrays& arrays,
                                                     ArrayRef array) {
    std::vector<std::uint32_t> elements(arrays.node(array).size);
    for (std::size_t at = 0; at < elements.size(); ++at) {
        elements[at] = arrays.at(array, at);
    }
    return elements;
}

// Zeros but for the element at the position.
[[nodiscard]] ArrayRef only(PersistentArrays& arrays, std::uint32_t length, std::size_t at,
                            std::uint32_t element) {
    return arrays.set(arrays.filled(length, 0), at, element);
}

// The elements told apart and their order kept.
constexpr std::uint32_t joined(std::uint32_t earlier, std::uint32_t later) noexcept {
    return (earlier * 100) + later;
}

TEST(PersistentArrays, EqualArraysHaveOneHandleHoweverTheyWereBuilt) {
    for (const std::uint32_t length : kLengths) {
        SCOPED_TRACE(length);
        PersistentArrays arrays;
        const std::vector<std::uint32_t> elements = counting(length);
        const ArrayRef made = arrays.make(elements);
        ArrayRef set = arrays.filled(length, 0);
        for (std::size_t at = 0; at < length; ++at) {
            set = arrays.set(set, at, elements[at]);
        }
        EXPECT_EQ(made, set);
        EXPECT_EQ(made, arrays.make(elements));
        EXPECT_EQ(elements_of(arrays, made), elements);
        EXPECT_EQ(arrays.node(made).size, length);
        EXPECT_EQ(arrays.node(made).nonzero, length);

        const std::vector<std::uint32_t> sevens(length, 7);
        const std::size_t before = arrays.count();
        const ArrayRef filled = arrays.filled(length, 7);
        const std::size_t after = arrays.count();
        EXPECT_EQ(filled, arrays.make(sevens));
        EXPECT_EQ(arrays.count(), after);
        // At most one node of each kind at each height.
        EXPECT_LE(after - before, 8U);
        EXPECT_EQ(elements_of(arrays, filled), sevens);
    }
}

TEST(PersistentArrays, TheEmptyArrayIsTheDefaultHandle) {
    PersistentArrays arrays;
    EXPECT_EQ(arrays.make({}), ArrayRef{});
    EXPECT_EQ(arrays.filled(0, 7), ArrayRef{});
    EXPECT_EQ(arrays.node(ArrayRef{}).size, 0U);
}

TEST(PersistentArrays, SettingOneElementKeepsTheOthers) {
    PersistentArrays arrays;
    std::vector<std::uint32_t> elements = counting(4'097);
    const ArrayRef made = arrays.make(elements);
    const std::size_t before = arrays.count();
    const ArrayRef changed = arrays.set(made, 300, 0);
    // A copy of the path, of height 3.
    EXPECT_EQ(arrays.count() - before, 4U);
    EXPECT_NE(changed, made);
    EXPECT_EQ(arrays.node(changed).nonzero, 4'096U);
    EXPECT_EQ(elements_of(arrays, made), elements);
    EXPECT_EQ(arrays.set(changed, 300, 301), made);
    EXPECT_EQ(arrays.set(made, 300, 301), made);
    elements[300] = 0;
    EXPECT_EQ(elements_of(arrays, changed), elements);
}

TEST(PersistentArrays, MergeTakesWhatOneArrayAloneHasWithoutANewNodeBelowIt) {
    PersistentArrays arrays;
    const ArrayRef first = only(arrays, 512, 3, 5);
    const ArrayRef second = only(arrays, 512, 400, 6);
    const std::size_t before = arrays.count();
    const std::array<ArrayRef, 2> both{first, second};
    const ArrayRef merged = arrays.merge(both, joined);
    // The two children are taken as they are: only the root is new.
    EXPECT_EQ(arrays.count() - before, 1U);
    EXPECT_EQ(arrays.at(merged, 3), 5U);
    EXPECT_EQ(arrays.at(merged, 400), 6U);
    EXPECT_EQ(arrays.node(merged).nonzero, 2U);
    const std::array<ArrayRef, 2> with_zeros{arrays.filled(512, 0), merged};
    const std::size_t after = arrays.count();
    EXPECT_EQ(arrays.merge(with_zeros, joined), merged);
    EXPECT_EQ(arrays.count(), after);
}

TEST(PersistentArrays, MergeCombinesInTheOrderOfTheArraysInOnePass) {
    PersistentArrays arrays;
    const ArrayRef first = only(arrays, 512, 3, 5);
    const ArrayRef second = only(arrays, 512, 3, 6);
    const ArrayRef third = only(arrays, 512, 3, 7);
    const std::size_t before = arrays.count();
    const std::array<ArrayRef, 3> all{first, second, third};
    const ArrayRef merged = arrays.merge(all, joined);
    // The leaf, the node above it and the root: no result of two of the three was made.
    EXPECT_EQ(arrays.count() - before, 3U);
    EXPECT_EQ(arrays.at(merged, 3), joined(joined(5, 6), 7));
    EXPECT_EQ(arrays.node(merged).nonzero, 1U);
    const std::array<ArrayRef, 2> twice{first, first};
    EXPECT_EQ(arrays.at(arrays.merge(twice, joined), 3), joined(5, 5));
}

TEST(PersistentArrays, RestrictKeepsWhereTheMaskIsNotZero) {
    PersistentArrays arrays;
    const std::vector<std::uint32_t> elements = counting(600);
    const ArrayRef made = arrays.make(elements);
    const ArrayRef none = arrays.filled(600, 0);
    const ArrayRef all = arrays.filled(600, 1);
    const std::size_t before = arrays.count();
    EXPECT_EQ(arrays.restrict(made, all), made);
    EXPECT_EQ(arrays.restrict(made, none), none);
    EXPECT_EQ(arrays.restrict(none, all), none);
    EXPECT_EQ(arrays.count(), before);

    const ArrayRef mask = arrays.set(arrays.set(none, 2, 1), 599, 1);
    const ArrayRef kept = arrays.restrict(made, mask);
    EXPECT_EQ(kept, arrays.set(arrays.set(none, 2, 3), 599, 600));

    // The first 256 are kept whole: their node is taken as it is.
    ArrayRef head = none;
    for (std::size_t at = 0; at < 256; ++at) {
        head = arrays.set(head, at, 1);
    }
    const std::size_t made_head = arrays.count();
    const ArrayRef front = arrays.restrict(made, head);
    // Only the root: the mask's other parts are all 0, and the zeros of their sizes are there.
    EXPECT_EQ(arrays.count() - made_head, 1U);
    std::vector<std::uint32_t> expected(600, 0);
    std::iota(expected.begin(), expected.begin() + 256, 1U);
    EXPECT_EQ(elements_of(arrays, front), expected);
}

}  // namespace
