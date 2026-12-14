// The generated inputs of the storage measurements (slice 3, step 4a'): the allocation test and the
// benchmark parse the same eight files. Every one is deterministic and uses no random numbers.
#pragma once

#include <cstddef>
#include <format>
#include <string>
#include <vector>

namespace nex_test {

struct Workload {
    std::string name;
    std::string text;
};

// How many items a list-heavy workload has, and how many an error workload has.
inline constexpr std::size_t kWorkloadItems = 10000;
inline constexpr std::size_t kErrorItems = 5000;
// One type that is 255 levels deep: 254 type argument lists around a leaf (the leaf is a level).
inline constexpr std::size_t kNestingLevels = 255;
// How many times the deep type is repeated, as one alias after another: 50 x 256 nodes, which is
// above 10,000 nodes, so that the allocations of a deep type are measured once as a small tree and
// once amortized over a large one.
inline constexpr std::size_t kNestedRepeats = 50;

[[nodiscard]] inline std::string repeat_each(std::size_t count, const auto& line_for) {
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += line_for(index);
    }
    return text;
}

// One alias of a type that is kNestingLevels deep.
[[nodiscard]] inline std::string deep_alias() {
    std::string deep = "type T = ";
    for (std::size_t level = 1; level < kNestingLevels; ++level) {
        deep += "Option<";
    }
    deep += "u8";
    deep.append(kNestingLevels - 1, '>');
    deep += '\n';
    return deep;
}

// The workloads, in a fixed order:
//  1. single-name types:   type T0 = u8
//  2. one repeated path:   type T0 = fs.File
//  3. mixed:               a path, Option<T>, Option<View<T>> and [T; 4], in turn
//  4. distinct names:      names that differ from each other and in length (n, 0 to 39 x, and the
//                          number of the item, so 2 to 45 bytes)
//  5. import lists:        import a.b.{x, y as z, w}
//  6. one deep type:       255 levels of Option< ... >, in one alias (a small tree: 256 nodes)
//  7. the deep type repeated: the same alias 50 times (12,800 nodes)
//  8. an error in every item: the first one ends the parse, and the rest of the file is one error
//                          declaration (until recovery exists). It makes 2 nodes today, so it
//                          cannot show how allocations scale under recovery: revisit it after
//                          step 10 (error recovery), when a parse goes on after an error.
[[nodiscard]] inline std::vector<Workload> storage_workloads() {
    std::vector<Workload> workloads;
    workloads.push_back(
        {.name = "single-name", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                                    return std::format("type T{} = u8\n", i);
                                })});
    workloads.push_back(
        {.name = "repeated-path", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                                      return std::format("type T{} = fs.File\n", i);
                                  })});
    workloads.push_back(
        {.name = "mixed", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                              switch (i % 4) {
                                  case 0:
                                      return std::format("type M{} = io.File\n", i);
                                  case 1:
                                      return std::format("type M{} = Option<T>\n", i);
                                  case 2:
                                      return std::format("type M{} = Option<View<T>>\n", i);
                                  default:
                                      return std::format("type M{} = [T; 4]\n", i);
                              }
                          })});
    workloads.push_back(
        {.name = "distinct-names", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                                       const std::string name =
                                           "n" + std::string(i % 40, 'x') + std::to_string(i);
                                       return std::format("type N{} = {}\n", i, name);
                                   })});
    workloads.push_back(
        {.name = "import-lists", .text = repeat_each(kWorkloadItems, [](std::size_t) {
                                     return std::string{"import a.b.{x, y as z, w}\n"};
                                 })});
    workloads.push_back({.name = "nested-255", .text = deep_alias()});
    workloads.push_back(
        {.name = "nested-255-repeated",
         .text = repeat_each(kNestedRepeats, [](std::size_t) { return deep_alias(); })});
    workloads.push_back(
        {.name = "error-in-every-item", .text = repeat_each(kErrorItems, [](std::size_t) {
                                            return std::string{"type T = [u8; ]\n"};
                                        })});
    return workloads;
}

}  // namespace nex_test
