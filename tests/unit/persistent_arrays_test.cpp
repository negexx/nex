// The hash-consed arrays that hold type arguments: one handle for one content, however it was
// built, and what an operation adds to the store. Then the argument lists of a TypeTable, which are
// such arrays.
#include "analysis/analysis.hpp"
#include "analysis/persistent_arrays.hpp"
#include "names/resolution.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using nex::analysis::ArrayRef;
using nex::analysis::Combined;
using nex::analysis::ListNode;
using nex::analysis::ListRef;
using nex::analysis::Merged;
using nex::analysis::MergeMemo;
using nex::analysis::Openness;
using nex::analysis::PersistentArrays;
using nex::analysis::TypeData;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;

// Around the sizes at which the height changes: 16, 256 and 4,096.
constexpr std::array<std::uint32_t, 8> kLengths{0, 1, 15, 16, 17, 256, 257, 4'097};

// 1, 2, 3 and so on.
[[nodiscard]] std::vector<std::uint32_t> counting(std::uint32_t length) {
    std::vector<std::uint32_t> elements(length);
    std::ranges::iota(elements, 1U);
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

// An array made at once is the one that is set element by element.
void expect_one_handle(std::uint32_t length) {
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
}

// A filled array is the one of its elements, and costs at most one node of each kind at each
// height.
void expect_the_filled_one(std::uint32_t length) {
    PersistentArrays arrays;
    const std::vector<std::uint32_t> sevens(length, 7);
    const std::size_t before = arrays.count();
    const ArrayRef filled = arrays.filled(length, 7);
    const std::size_t after = arrays.count();
    EXPECT_LE(after - before, 8U);
    EXPECT_EQ(filled, arrays.make(sevens));
    EXPECT_EQ(arrays.count(), after);
    EXPECT_EQ(elements_of(arrays, filled), sevens);
}

TEST(PersistentArrays, EqualArraysHaveOneHandleHoweverTheyWereBuilt) {
    for (const std::uint32_t length : kLengths) {
        SCOPED_TRACE(length);
        expect_one_handle(length);
        expect_the_filled_one(length);
    }
}

// Many arrays that differ by one in an item, as they are where many arrays of one kind are made
// one after the other.
class ManyNodes {
public:
    static constexpr std::uint32_t kSide = 200;
    static constexpr std::uint32_t kMade = 20'000;

    // The leaves: 16 elements each in the first row, 1 to 16 in the second. All are new.
    void make_leaves() {
        first_.reserve(kSide);
        second_.reserve(kSide);
        for (std::uint32_t at = 0; at < kSide; ++at) {
            first_.push_back(arrays_.make(std::vector<std::uint32_t>(16, at + 1)));
        }
        for (std::uint32_t at = 0; at < kSide; ++at) {
            second_.push_back(
                arrays_.make(std::vector<std::uint32_t>(1 + (at % 16), 1'000 + (at / 16))));
        }
        ASSERT_EQ(arrays_.count(), 1 + (2 * kSide));  // the empty array's, and the leaves
    }

    // Each pair of leaves is a node of two, of 17 to 32 elements, and new.
    void make_pairs() {
        pairs_.reserve(first_.size() * second_.size());
        for (const ArrayRef left : first_) {
            for (const ArrayRef right : second_) {
                const std::size_t before = arrays_.count();
                const std::array<std::uint32_t, 2> items{left.index, right.index};
                const ArrayRef node = arrays_.stored(1, items);
                ASSERT_EQ(node.index, before);
                ASSERT_EQ(arrays_.count(), before + 1);
                pairs_.push_back(node);
            }
        }
    }

    // Arrays of 17 to 32 elements that differ by one place from the one before.
    void make_arrays() {
        made_.reserve(kMade);
        for (std::uint32_t at = 0; at < kMade; ++at) {
            made_.push_back(arrays_.make(array_at(at)));
        }
        // No two of them are equal, so no two have one handle.
        std::set<std::uint32_t> handles;
        for (const ArrayRef each : made_) {
            handles.insert(each.index);
        }
        EXPECT_EQ(handles.size(), made_.size());
    }

    // Made again, in the other order, every one is the same and none is added.
    void make_again() {
        const std::size_t count = arrays_.count();
        for (std::size_t at = pairs_.size(); at-- > 0;) {
            const std::array<std::uint32_t, 2> items{first_[at / kSide].index,
                                                     second_[at % kSide].index};
            ASSERT_EQ(arrays_.stored(1, items), pairs_[at]);
        }
        for (std::uint32_t at = kMade; at-- > 0;) {
            ASSERT_EQ(arrays_.make(array_at(at)), made_[at]);
        }
        EXPECT_EQ(arrays_.count(), count);
    }

private:
    [[nodiscard]] static std::vector<std::uint32_t> array_at(std::uint32_t at) {
        std::vector<std::uint32_t> items(17 + (at % 16), (at / 16) + 1);
        items.back() = at + 1;
        return items;
    }

    PersistentArrays arrays_;
    std::vector<ArrayRef> first_;
    std::vector<ArrayRef> second_;
    std::vector<ArrayRef> pairs_;
    std::vector<ArrayRef> made_;
};

// Nodes that differ by one in an item are numbered in the order of their creation, and each is
// found again by the number that it has.
TEST(PersistentArrays, ManyNodesAreNumberedInTheOrderOfTheirCreationAndFoundAgain) {
    ManyNodes nodes;
    nodes.make_leaves();
    nodes.make_pairs();
    nodes.make_arrays();
    nodes.make_again();
}

// A resized array is the one of its first elements, with zeros after them where it is longer, at
// every change of height.
TEST(PersistentArrays, AResizedArrayIsTheOneOfItsElements) {
    for (const std::uint32_t length : kLengths) {
        for (const std::uint32_t size : kLengths) {
            SCOPED_TRACE(std::format("{} to {}", length, size));
            PersistentArrays arrays;
            std::vector<std::uint32_t> elements = counting(length);
            const ArrayRef made = arrays.resized(arrays.make(elements), size);
            elements.resize(size, 0);
            EXPECT_EQ(made, arrays.make(elements));
        }
    }
}

// It costs the nodes on one way down, not the elements.
TEST(PersistentArrays, ResizingByOneMakesNoNodeForTheElementsItKeeps) {
    PersistentArrays arrays;
    const ArrayRef made = arrays.make(counting(65'536));
    const std::size_t before = arrays.count();
    const ArrayRef longer = arrays.resized(made, 65'537);
    EXPECT_LE(arrays.count() - before, 8U);
    EXPECT_EQ(arrays.node(longer).size, 65'537U);
    EXPECT_EQ(arrays.node(longer).nonzero, 65'536U);
    EXPECT_EQ(arrays.at(longer, 65'535), 65'536U);
    EXPECT_EQ(arrays.resized(longer, 65'536), made);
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
}

// An array with few elements that are not 0 is restricted by their places: the result is the
// array itself where all are kept, and else the one of those that are.
TEST(PersistentArrays, ASparseArrayIsRestrictedByThePlacesOfItsElements) {
    PersistentArrays arrays;
    const ArrayRef none = arrays.filled(5'000, 0);
    const ArrayRef sparse = arrays.set(arrays.set(arrays.set(none, 3, 7), 300, 8), 4'999, 9);
    const ArrayRef all_three = arrays.set(arrays.set(arrays.set(none, 3, 1), 300, 1), 4'999, 1);
    const ArrayRef two = arrays.set(arrays.set(none, 3, 1), 4'999, 1);
    const ArrayRef others = arrays.set(arrays.set(none, 4, 1), 301, 1);
    EXPECT_EQ(arrays.restrict(sparse, all_three), sparse);
    EXPECT_EQ(arrays.restrict(sparse, others), none);
    EXPECT_EQ(arrays.restrict(sparse, two), arrays.set(arrays.set(none, 3, 7), 4'999, 9));
}

// The first 256 are kept whole: their node is taken as it is.
TEST(PersistentArrays, RestrictTakesAPartThatTheMaskKeepsWholeAsItIs) {
    PersistentArrays arrays;
    const ArrayRef made = arrays.make(counting(600));
    ArrayRef head = arrays.filled(600, 0);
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

// Two dense arrays are restricted once, however often they are asked about: every other element is
// kept, so no node is taken as it is.
TEST(PersistentArrays, APairOfArraysIsRestrictedOnce) {
    constexpr std::uint32_t kLength = 100'000;
    PersistentArrays arrays;
    const ArrayRef made = arrays.make(counting(kLength));
    std::vector<std::uint32_t> every_other(kLength, 0);
    for (std::size_t at = 0; at < kLength; at += 2) {
        every_other[at] = 1;
    }
    const ArrayRef mask = arrays.make(every_other);
    const ArrayRef kept = arrays.restrict(made, mask);
    const std::size_t count = arrays.count();
    for (int time = 0; time < 100'000; ++time) {
        ASSERT_EQ(arrays.restrict(made, mask), kept);
    }
    EXPECT_EQ(arrays.count(), count);
    EXPECT_EQ(arrays.node(kept).nonzero, kLength / 2);
}

// A walk that goes down one child at most costs no more to make again than to look up, so
// nothing is kept for it: a mask of one block, and one of two blocks that lie apart.
TEST(PersistentArrays, APairIsKeptOnlyWhereTheWalkBranches) {
    constexpr std::uint32_t kLength = 100'000;
    PersistentArrays arrays;
    const ArrayRef made = arrays.make(counting(kLength));
    std::vector<std::uint32_t> one_block(kLength, 0);
    std::fill_n(one_block.begin() + 70'000, 8, 1U);
    const ArrayRef few = arrays.make(one_block);
    const ArrayRef kept = arrays.restrict(made, few);
    EXPECT_EQ(arrays.node(kept).nonzero, 8U);
    EXPECT_EQ(arrays.at(kept, 70'007), 70'008U);
    EXPECT_EQ(arrays.at(kept, 70'008), 0U);
    EXPECT_EQ(arrays.restrict(made, few), kept);
    EXPECT_EQ(arrays.restrictions(), 0U);

    std::vector<std::uint32_t> two_blocks = one_block;
    std::fill_n(two_blocks.begin() + 100, 8, 1U);
    const ArrayRef apart = arrays.make(two_blocks);
    EXPECT_EQ(arrays.node(arrays.restrict(made, apart)).nonzero, 16U);
    EXPECT_EQ(arrays.restrictions(), 1U);
}

// combine is asked where both arrays hold an element, the same one included, and a merge says
// whether all of them went together. A merge that is found again says the same.
TEST(PersistentArrays, AMergeOfTwoSaysWhetherAllThatWasCombinedFits) {
    PersistentArrays arrays;
    const ArrayRef dense = arrays.make(counting(600));
    const ArrayRef one = only(arrays, 600, 300, 9);
    std::size_t asked = 0;
    const auto combine = [&asked](std::uint32_t first, std::uint32_t second) {
        ++asked;
        return Combined{.element = joined(first, second), .fits = first != 301};
    };
    MergeMemo memo;
    for (int time = 0; time < 2; ++time) {
        const Merged merged = arrays.merge(dense, one, memo, combine);
        EXPECT_FALSE(merged.fits);
        EXPECT_EQ(arrays.at(merged.array, 300), joined(301, 9));
        EXPECT_EQ(arrays.at(merged.array, 299), 300U);
    }
    EXPECT_EQ(asked, 1U);
}

// Where one array holds nothing the other is taken as it is, without a question; and an array
// merged with itself is walked too.
TEST(PersistentArrays, AMergeOfTwoAsksOnlyWhereBothHoldAnElement) {
    PersistentArrays arrays;
    const ArrayRef dense = arrays.make(counting(600));
    const ArrayRef one = only(arrays, 600, 300, 9);
    std::size_t asked = 0;
    const auto combine = [&asked](std::uint32_t first, std::uint32_t second) {
        ++asked;
        return Combined{.element = joined(first, second), .fits = true};
    };
    MergeMemo memo;
    const Merged alone = arrays.merge(arrays.filled(600, 0), dense, memo, combine);
    EXPECT_TRUE(alone.fits);
    EXPECT_EQ(alone.array, dense);
    EXPECT_EQ(asked, 0U);
    const Merged twice = arrays.merge(one, one, memo, combine);
    EXPECT_TRUE(twice.fits);
    EXPECT_EQ(arrays.at(twice.array, 300), joined(9, 9));
    EXPECT_EQ(asked, 1U);
}

// Two dense arrays are merged once, however often they are asked about.
TEST(PersistentArrays, APairOfArraysIsMergedOnce) {
    constexpr std::uint32_t kLength = 100'000;
    PersistentArrays arrays;
    const ArrayRef first = arrays.make(counting(kLength));
    const ArrayRef second = arrays.filled(kLength, 1);
    std::size_t asked = 0;
    const auto combine = [&asked](std::uint32_t element, std::uint32_t /*added*/) {
        ++asked;
        return Combined{.element = element + 1, .fits = true};
    };
    MergeMemo memo;
    const Merged merged = arrays.merge(first, second, memo, combine);
    for (int time = 0; time < 100'000; ++time) {
        ASSERT_EQ(arrays.merge(first, second, memo, combine).array, merged.array);
    }
    EXPECT_EQ(asked, kLength);
    EXPECT_EQ(arrays.at(merged.array, kLength - 1), kLength + 1);
}

// The longest array that a size of 32 bits counts, which has the longest paths.
constexpr std::uint32_t kLongest = 0xFFFF'FFFF;

// Zeros but for 1 and so on at places spread over the longest array, the last among them: more
// than kFanout of them, so that a restriction walks the nodes.
[[nodiscard]] ArrayRef spread(PersistentArrays& arrays) {
    ArrayRef made = arrays.filled(kLongest, 0);
    for (std::uint32_t at = 0; at < 32; ++at) {
        made = arrays.set(made, std::size_t{at} * 134'217'727U, at + 1);
    }
    return arrays.set(made, kLongest - 1, 33);
}

// Every operation that goes down the arrays reaches the leaves of the longest one.
TEST(PersistentArrays, TheLongestArrayIsWalkedToItsLeaves) {
    PersistentArrays arrays;
    const ArrayRef made = spread(arrays);
    ASSERT_EQ(arrays.node(made).size, kLongest);
    ASSERT_EQ(arrays.node(made).nonzero, 33U);
    EXPECT_EQ(arrays.at(made, kLongest - 1), 33U);

    const ArrayRef shorter = arrays.resized(made, kLongest - 1);
    EXPECT_EQ(arrays.node(shorter).size, kLongest - 1);
    EXPECT_EQ(arrays.node(shorter).nonzero, 32U);
    EXPECT_EQ(arrays.at(shorter, std::size_t{31} * 134'217'727U), 32U);
    EXPECT_EQ(arrays.set(arrays.resized(shorter, kLongest), kLongest - 1, 33), made);
}

TEST(PersistentArrays, TheLongestArraysAreCombinedToTheirLeaves) {
    PersistentArrays arrays;
    const ArrayRef made = spread(arrays);
    const ArrayRef mask = arrays.set(made, 0, 0);
    EXPECT_EQ(arrays.restrict(made, mask), mask);

    const auto combine = [](std::uint32_t first, std::uint32_t second) {
        return Combined{.element = first + second, .fits = true};
    };
    MergeMemo memo;
    const ArrayRef doubled = arrays.merge(made, made, memo, combine).array;
    EXPECT_EQ(arrays.at(doubled, kLongest - 1), 66U);
    const std::array<ArrayRef, 2> twice{made, made};
    EXPECT_EQ(arrays.merge(
                  twice, [](std::uint32_t first, std::uint32_t second) { return first + second; }),
              doubled);
}

// As many arrays as one merge takes, all of which hold an element at one place.
TEST(PersistentArrays, AMergeTakesAsManyArraysAsANodeHasItems) {
    PersistentArrays arrays;
    std::array<ArrayRef, nex::analysis::kFanout> parts{};
    for (std::uint32_t at = 0; at < parts.size(); ++at) {
        parts.at(at) = arrays.set(only(arrays, 512, std::size_t{at} * 32, at + 1), 511, 1);
    }
    const ArrayRef merged = arrays.merge(
        parts, [](std::uint32_t first, std::uint32_t second) { return first + second; });
    EXPECT_EQ(arrays.node(merged).nonzero, 17U);
    for (std::uint32_t at = 0; at < parts.size(); ++at) {
        EXPECT_EQ(arrays.at(merged, std::size_t{at} * 32), at + 1);
    }
    EXPECT_EQ(arrays.at(merged, 511), 16U);
}

// A structure type with these arguments.
[[nodiscard]] TypeRef instance(TypeTable& types, const std::vector<TypeRef>& arguments) {
    return types.intern(TypeData{.kind = TypeKind::structure,
                                 .arguments = types.list(arguments),
                                 .length = {},
                                 .symbol = {}});
}

TEST(TypeTableLists, TheArgumentsOfATypeAreReadByPosition) {
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef handed = types.of(TypeKind::handed_off);
    std::vector<TypeRef> arguments(300, handed);
    arguments[0] = u8;
    arguments[299] = u8;
    const TypeRef many = instance(types, arguments);
    EXPECT_EQ(instance(types, arguments), many);
    EXPECT_EQ(types.arity(many), 300U);
    EXPECT_EQ(types.argument(many, 0), u8);
    EXPECT_EQ(types.argument(many, 298), handed);
    EXPECT_EQ(types.argument(many, 299), u8);
    EXPECT_EQ(types.arguments(many), arguments);
    EXPECT_EQ(types.arity(u8), 0U);
    EXPECT_EQ(types.arguments(u8), std::vector<TypeRef>{});
    EXPECT_EQ(types.list({}), ListRef{});
    EXPECT_EQ(types.get(u8).arguments, ListRef{});
}

TEST(TypeTableLists, AListIsRebuiltNodeByNode) {
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef u16 = types.of(TypeKind::u16);
    std::vector<TypeRef> arguments(300, u8);
    const ListRef list = types.list(arguments);
    const ListNode root = types.list_node(list);
    EXPECT_EQ(root.size, 300U);
    ASSERT_EQ(root.height, 2);
    ASSERT_EQ(root.count, 2);
    const ListNode second = types.list_node(child_at(root, 1));
    EXPECT_EQ(second.size, 44U);
    ASSERT_EQ(second.count, 3);
    const ListNode leaf = types.list_node(child_at(second, 0));
    ASSERT_EQ(leaf.count, 16);
    EXPECT_EQ(value_at(leaf, 15), u8);
    const std::size_t lists = types.lists();
    EXPECT_EQ(types.rebuilt(root, std::span{root.items}.first(root.count)), list);
    EXPECT_EQ(types.lists(), lists);

    // Argument 256 is changed, and the path to it rebuilt from its leaf up.
    std::array<std::uint32_t, nex::analysis::kFanout> items = leaf.items;
    items[0] = u16.index;
    const ListRef changed_leaf = types.rebuilt(leaf, items);
    items = second.items;
    items[0] = changed_leaf.index;
    const ListRef changed_second = types.rebuilt(second, std::span{items}.first(second.count));
    items = root.items;
    items[1] = changed_second.index;
    const ListRef changed = types.rebuilt(root, std::span{items}.first(root.count));
    EXPECT_EQ(types.lists(), lists + 3);
    arguments[256] = u16;
    EXPECT_EQ(types.list(arguments), changed);
    EXPECT_EQ(types.lists(), lists + 3);
}

// Whether a type mentions a generic parameter, or an array of any length, is found for each list
// node as it is made.
TEST(TypeTableLists, WhatAListHoldsIsKnownOfTheType) {
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef parameter = types.intern(
        TypeData{.kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = {}});
    const TypeRef any_length = types.intern(TypeData{.kind = TypeKind::array,
                                                     .arguments = types.list(std::array{u8}),
                                                     .length = {},
                                                     .symbol = {}});
    EXPECT_TRUE(types.mentions_generic(parameter));
    std::vector<TypeRef> arguments(300, u8);
    const TypeRef plain = instance(types, arguments);
    EXPECT_FALSE(types.mentions_generic(plain));
    EXPECT_FALSE(types.mentions_generic(types.get(plain).arguments));
    EXPECT_EQ(types.openness(plain), Openness::closed);
    arguments[299] = parameter;
    EXPECT_TRUE(types.mentions_generic(instance(types, arguments)));
    arguments[299] = any_length;
    EXPECT_EQ(types.openness(instance(types, arguments)), Openness::mixed);
    EXPECT_EQ(types.openness(any_length), Openness::hint);
}

TEST(TypeTableLists, ListsGoTogetherPartByPart) {
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef u16 = types.of(TypeKind::u16);
    const TypeRef handed = types.of(TypeKind::handed_off);
    std::vector<TypeRef> arguments(300, u8);
    const TypeRef written = instance(types, arguments);
    std::vector<TypeRef> given(300, handed);
    given[0] = u8;
    const TypeRef open = instance(types, given);
    arguments[257] = u16;
    const TypeRef other = instance(types, arguments);
    const TypeRef outer = instance(types, {written, u8});
    const TypeRef outer_open = instance(types, {open, u8});
    const TypeRef outer_other = instance(types, {other, u8});

    struct Case {
        TypeRef left;
        TypeRef right;
        bool fits{};
    };

    const std::vector<Case> cases{
        {.left = outer, .right = outer_other, .fits = false},
        {.left = written, .right = other, .fits = false},
        {.left = other, .right = written, .fits = false},
        {.left = written, .right = open, .fits = true},
        {.left = open, .right = written, .fits = true},
        {.left = other, .right = open, .fits = true},
        {.left = outer, .right = outer_open, .fits = true},
        {.left = outer_other, .right = outer_open, .fits = true},
        {.left = written, .right = u8, .fits = false},
        {.left = written, .right = instance(types, {u8, u8}), .fits = false},
    };
    // Asked twice, since the second answer is the one that was kept.
    for (int time = 0; time < 2; ++time) {
        for (const Case& each : cases) {
            EXPECT_EQ(types.compatible(each.left, each.right), each.fits)
                << each.left.index << ' ' << each.right.index;
        }
    }
}

// Lists that differ almost everywhere and still go together are walked once, however often they are
// asked about.
TEST(TypeTableLists, APairOfListsIsWalkedOnce) {
    constexpr std::size_t kArity = 100'000;
    TypeTable types;
    const TypeRef written = instance(types, std::vector<TypeRef>(kArity, types.of(TypeKind::u8)));
    const TypeRef open =
        instance(types, std::vector<TypeRef>(kArity, types.of(TypeKind::handed_off)));
    for (int time = 0; time < 100'000; ++time) {
        ASSERT_TRUE(types.compatible(written, open));
    }
}

// The spelling goes through a list node by node, and stops where the text is cut.
TEST(TypeTableLists, ATypeIsSpelledThroughTheNodesOfItsList) {
    TypeTable types;
    const nex::names::Resolution resolution;
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef u16 = types.of(TypeKind::u16);
    const auto made = [&types](TypeKind kind, const std::vector<TypeRef>& arguments) {
        return types.intern(
            TypeData{.kind = kind, .arguments = types.list(arguments), .length = {}, .symbol = {}});
    };
    std::vector<TypeRef> arguments(20, u8);
    arguments[16] = made(TypeKind::result, {u8, u16});
    arguments[19] = u16;
    std::vector<std::string_view> names(arguments.size(), "u8");
    names[16] = "Result<u8, u16>";
    names[19] = "u16";
    std::string expected{"Option<"};
    for (const std::string_view name : names) {
        expected += name;
        expected += ", ";
    }
    expected.resize(expected.size() - 2);
    expected += '>';
    EXPECT_EQ(types.spell(made(TypeKind::option, arguments), resolution), expected);

    std::string cut{"Option<u8"};
    for (std::size_t at = 1; at < 60; ++at) {
        cut += ", u8";
    }
    cut.resize(nex::analysis::kMaxSpelledLength - 3);
    cut += "...";
    EXPECT_EQ(types.spell(made(TypeKind::option, std::vector<TypeRef>(100'000, u8)), resolution),
              cut);
}

}  // namespace
