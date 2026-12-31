// Whether the arms of a match cover every value, and which arms a value reaches: the usual
// specialization of a pattern matrix, on an explicit stack. It knows nothing of types: a column is
// split by the cases that its patterns name, and every type is taken to have a value. Internal to
// nex_analysis.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nex::analysis::detail {

// A pattern as the search sees it. A wildcard and a binding have no constructor.
struct PatternShape {
    std::optional<std::uint32_t> constructor;  // the position of the case in its enum
    std::uint32_t constructors{};              // the cases of that enum
    std::vector<std::uint32_t> payload;        // the shapes of the payload patterns
};

enum class Coverage : std::uint8_t { complete, missing, over_limit };

// A value that no arm matches, or a part of one: a case by its position in its enum, or any value.
// A case that no pattern names has no payload listed, and takes any values.
struct Witness {
    std::optional<std::uint32_t> constructor;
    std::vector<std::uint32_t> payload;  // the places of its parts in the same list
};

struct Covered {
    Coverage coverage{};
    std::vector<Witness> missing;  // of a value that is missing, the whole of it last
};

// arms holds the shape of the pattern of each arm, in order. One unit of work is one row that is
// placed in a specialized matrix, and more than limit of them gives over_limit. The patterns of one
// position are of one enum, and each case pattern has a payload shape for each of its values.
[[nodiscard]] Covered coverage(std::vector<PatternShape> shapes,
                               const std::vector<std::uint32_t>& arms, std::uint64_t limit);

// By arm: whether some value matches it and no arm before it. Work is counted as for coverage, and
// nullopt is past the limit. A case that is not named costs more here than there, where the rows
// that name the others are not looked at.
[[nodiscard]] std::optional<std::vector<bool>> reached_arms(std::vector<PatternShape> shapes,
                                                            const std::vector<std::uint32_t>& arms,
                                                            std::uint64_t limit);

}  // namespace nex::analysis::detail
