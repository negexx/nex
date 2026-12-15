// The generated inputs of the storage measurements (slice 3, step 4a'): the allocation test and the
// benchmark parse the same eight files. Every one is deterministic and uses no random numbers.
#pragma once

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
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
//  8. an error in every item: `type T = [u8; ]` 5,000 times. Since recovery (step 10b) each is an
//                          error declaration with its own diagnostic, which no row of commit 1
//                          describes: it is excluded from the comparisons with commit 1, and the
//                          recovery workloads below (recovery_workloads) replace it.
[[nodiscard]] inline Workload error_in_every_item_workload() {
    return {.name = "error-in-every-item", .text = repeat_each(kErrorItems, [](std::size_t) {
                                               return std::string{"type T = [u8; ]\n"};
                                           })};
}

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
                              constexpr std::array<std::string_view, 4> kTypes{
                                  "io.File", "Option<T>", "Option<View<T>>", "[T; 4]"};
                              return std::format("type M{} = {}\n", i, kTypes.at(i % 4));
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
    workloads.push_back(error_in_every_item_workload());
    return workloads;
}

// The reviewer's nested-failure family (step 10b): `fn f() {`, then `depth` lines `if a {`, then
// `inner_lines` lines `g(1, 2, 3)`, then `depth` lines `} else 1`, then `}`. The `1` after `else`
// fails the innermost `if`, then the one around it, and so on out to the function, and each failing
// level scans again the tokens inside it.
[[nodiscard]] inline std::string nested_failure_text(std::size_t depth, std::size_t inner_lines) {
    std::string text = "fn f() {\n";
    text += repeat_each(depth, [](std::size_t) { return std::string{"if a {\n"}; });
    text += repeat_each(inner_lines, [](std::size_t) { return std::string{"g(1, 2, 3)\n"}; });
    text += repeat_each(depth, [](std::size_t) { return std::string{"} else 1\n"}; });
    text += "}\n";
    return text;
}

// How deep and how long the nested-failure workload of the allocation test is: 64 levels of failing
// `if` around 2,000 lines, about 18,000 tokens.
inline constexpr std::size_t kNestedFailureDepth = 64;
inline constexpr std::size_t kNestedFailureLines = 2000;

// The workloads of error recovery (slice 3, step 10c), measured apart from the eight above, with
// rows of their own (alloc_count_test.cpp), in a fixed order. Each of the first four has 5,000
// regions, so that the figures are per region; the fifth has 64 regions and about 12,000 nodes.
//  1. error-in-every-item:      `type T = [u8; ]`, 5,000 times (the builder of workload 8 above)
//  2. error-in-every-statement: one function of 5,000 statements `let = 1`
//  3. error-in-every-member:    5,000 structs `struct S { a: u8, b }`, each with a field with no
//                               type
//  4. unclosed-bracket-in-every-item: `fn f(` and a good function, 5,000 times
//  5. nested-failure:           the family above at depth kNestedFailureDepth
[[nodiscard]] inline std::vector<Workload> recovery_workloads() {
    std::vector<Workload> workloads;
    workloads.push_back(error_in_every_item_workload());
    workloads.push_back(
        {.name = "error-in-every-statement",
         .text =
             "fn f() {\n" +
             repeat_each(kErrorItems, [](std::size_t) { return std::string{"    let = 1\n"}; }) +
             "}\n"});
    workloads.push_back(
        {.name = "error-in-every-member", .text = repeat_each(kErrorItems, [](std::size_t) {
                                              return std::string{"struct S { a: u8, b }\n"};
                                          })});
    workloads.push_back({.name = "unclosed-bracket-in-every-item",
                         .text = repeat_each(kErrorItems, [](std::size_t) {
                             return std::string{"fn f(\nfn ok() { }\n"};
                         })});
    workloads.push_back({.name = "nested-failure",
                         .text = nested_failure_text(kNestedFailureDepth, kNestedFailureLines)});
    return workloads;
}

// The workloads of the statements, the patterns, the functions and the declarations (slice 3,
// step 8), in a fixed order. They are measured apart from the eight above, with rows of their own,
// so that the rows of commit 1 stay as they are. Each has at least 10,000 nodes, except where its
// line says otherwise.
//  1. statements: one function of 10,000 statements: a let, a var with a type, an assignment, a
//                 compound assignment and a call, in turn
//  2. patterns:   10,000 functions of one match with a case pattern with a payload, a case and a
//                 wildcard
//  3. functions:  10,000 functions with parameters (with modes), a result and an expression body
//  4. structs:    10,000 structs of three fields (a visibility, a default, a type with arguments)
//  5. enums:      10,000 enums of three cases (no payload, one payload type, two payload types)
//  6. impls:      10,000 impls of an interface with two methods (a body, an expression body)
//  7. mixed:      an attributed struct with a method, an enum, an interface with two signatures, an
//                 impl and a function, in turn, 10,000 items
[[nodiscard]] inline std::vector<Workload> declaration_workloads() {
    std::vector<Workload> workloads;
    {
        std::string text = "fn host() {\n";
        text += repeat_each(kWorkloadItems, [](std::size_t i) {
            switch (i % 5) {
                case 0:
                    return std::format("    let a{} = 1\n", i);
                case 1:
                    return std::format("    var b{}: u8 = a{}\n", i, i - 1);
                case 2:
                    return std::format("    b{} = a{}\n", i - 1, i - 2);
                case 3:
                    return std::format("    b{} += 1\n", i - 2);
                default:
                    return std::format("    save(a{})\n", i - 4);
            }
        });
        text += "}\n";
        workloads.push_back({.name = "statements", .text = std::move(text)});
    }
    workloads.push_back(
        {.name = "patterns", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                                 return std::format(
                                     "fn p{}() {{\n    match x {{\n        .ok(v) => 1,\n"
                                     "        .none => 2,\n        _ => 3\n    }}\n}}\n",
                                     i);
                             })});
    workloads.push_back({.name = "functions",
                         .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                             return std::format(
                                 "pub fn f{}(a: u8, edit b: View<u8>, take c: T) -> u8 => a\n", i);
                         })});
    workloads.push_back(
        {.name = "structs",
         .text = repeat_each(kWorkloadItems, [](std::size_t i) {
             return std::format("struct S{} {{ a: u8, b: u16 = 1, pub c: Option<View<u8>> }}\n", i);
         })});
    workloads.push_back({.name = "enums", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                                              return std::format(
                                                  "enum E{} {{ a, b(u8), c(u8, u16) }}\n", i);
                                          })});
    workloads.push_back(
        {.name = "impls", .text = repeat_each(kWorkloadItems, [](std::size_t i) {
                              return std::format(
                                  "impl I for S{} {{ fn f() {{ }}, take fn g() => 1 }}\n", i);
                          })});
    workloads.push_back(
        {.name = "mixed",
         .text = repeat_each(kWorkloadItems, [](std::size_t i) {
             switch (i % 5) {
                 case 0:
                     return std::format("@repr(C)\nstruct M{} {{ a: u8, edit fn f() {{ }} }}\n", i);
                 case 1:
                     return std::format("enum M{} {{ a, b(u8) }}\n", i);
                 case 2:
                     return std::format("interface M{} {{ fn f() -> u8, take fn g() }}\n", i);
                 case 3:
                     return std::format("impl M{} for S {{ fn f() {{ }} }}\n", i);
                 default:
                     return std::format("fn m{}(a: u8) {{ return }}\n", i);
             }
         })});
    return workloads;
}

}  // namespace nex_test
