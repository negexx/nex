// Shared by the front end tests: a source map that holds one file. The later parser tests extend
// this header.
#pragma once

#include "support/source_map.hpp"

#include <filesystem>
#include <source_location>
#include <string>
#include <utility>

namespace nex_test {

// The repository root, found from the location of this header (tests/unit/parse_fixture.hpp), so it
// does not depend on the file that includes it or on the working directory. Tests read docs/ and
// tests/conformance/ below it.
[[nodiscard]] inline std::filesystem::path repo_root() {
    const std::filesystem::path here{std::source_location::current().file_name()};
    return here.parent_path().parent_path().parent_path();
}

// A map with one file and the id of its first revision. The map owns the text.
struct Fixture {
    nex::SourceMap map;
    nex::FileId id;
};

// The text is added under the path "test.nex". A text too large for 32-bit offsets cannot be added,
// and then the id is the default one, which no lookup accepts.
[[nodiscard]] inline Fixture make_fixture(std::string text) {
    nex::SourceMap map;
    const nex::FileId id = map.add("test.nex", std::move(text)).value_or(nex::FileId{});
    return Fixture{.map = std::move(map), .id = id};
}

}  // namespace nex_test
