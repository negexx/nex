#pragma once

#include <nlohmann/json.hpp>

#include <string_view>

namespace nex_test {

// Parses a document without exceptions. The caller checks is_discarded before it reads the result.
[[nodiscard]] inline nlohmann::json parse_document(std::string_view text) {
    return nlohmann::json::parse(text, nullptr, false);
}

}  // namespace nex_test
