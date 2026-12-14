#pragma once

#include "support/source_map.hpp"

#include <cstdint>

namespace nex_test {

// A line and column as the tests write them.
[[nodiscard]] constexpr nex::LineColumn at(std::uint64_t line, std::uint64_t column) noexcept {
    return nex::LineColumn{.line = line, .column = column};
}

}  // namespace nex_test
