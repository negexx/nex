// A source map that holds one file: the part of the fixture that needs no test framework. The bench
// uses it too (bench/parse_storage_bench.cpp), and parse_fixture.hpp, which includes GoogleTest,
// builds on it.
#pragma once

#include "support/source_map.hpp"

#include <string>
#include <utility>

namespace nex_test {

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
