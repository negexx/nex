// Shared by the front end tests: a source map that holds one file, and the checked parse. The
// later parser tests extend this header.
#pragma once

#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// A parsed text: the fixture that owns the text, and the result.
struct Parsed {
    Fixture fixture;
    nex::ParseResult result;
};

// Parses the text with parse_once, twice, and checks it. The two trees must have the same dump and
// the two diagnostics lists the same dump, or the test fails; so must a first tree that
// validate_syntax reports, or a diagnostic that validate_diagnostics reports. The first result is
// returned. Every parser test goes through parse_checked, which is this with nex::parse.
template <typename ParseOnce>
[[nodiscard]] Parsed check_parse(std::string text, ParseOnce parse_once) {
    Fixture fixture = make_fixture(std::move(text));
    nex::ParseResult first = parse_once(fixture.map, fixture.id).value();
    const nex::ParseResult second = parse_once(fixture.map, fixture.id).value();
    const std::string_view source = fixture.map.text(fixture.id).value();
    EXPECT_TRUE(dump(first.tree, source) == dump(second.tree, source))
        << "two parses of the same text give different trees";
    EXPECT_TRUE(dump_diagnostics(first.diagnostics, source) ==
                dump_diagnostics(second.diagnostics, source))
        << "two parses of the same text give different diagnostics";
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    for (const std::string& message : validate_syntax(first.tree, source, tokens)) {
        ADD_FAILURE() << message;
    }
    for (const std::string& message : validate_diagnostics(source, tokens, first.diagnostics)) {
        ADD_FAILURE() << message;
    }
    return Parsed{.fixture = std::move(fixture), .result = std::move(first)};
}

// The text parsed by nex::parse, checked as check_parse checks it.
[[nodiscard]] inline Parsed parse_checked(std::string text) {
    return check_parse(std::move(text), [](const nex::SourceMap& map, nex::FileId id) {
        return nex::parse(map, id);
    });
}

}  // namespace nex_test
