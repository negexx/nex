// Shared by the front end tests: a source map that holds one file, and the checked parse. The
// later parser tests extend this header.
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex_test {

// The first directory, from `start` up to the root of the file system, that holds this header at
// tests/unit/parse_fixture.hpp, or an empty path when none does.
[[nodiscard]] inline std::filesystem::path root_above(std::filesystem::path start) {
    std::error_code error;
    while (!start.empty()) {
        if (std::filesystem::exists(start / "tests" / "unit" / "parse_fixture.hpp", error)) {
            return start;
        }
        const std::filesystem::path parent = start.parent_path();
        start = parent == start ? std::filesystem::path{} : parent;
    }
    return {};
}

// The repository root, found from the location of this header (tests/unit/parse_fixture.hpp), so it
// does not depend on the file that includes it or on the working directory. Tests read docs/ and
// tests/conformance/ below it. When the path that the compiler recorded does not exist (the tests
// were built elsewhere and run here), the root is looked for above the current directory instead.
[[nodiscard]] inline std::filesystem::path repo_root() {
    const std::filesystem::path here{std::source_location::current().file_name()};
    std::filesystem::path root = here.parent_path().parent_path().parent_path();
    std::error_code error;
    if (std::filesystem::exists(here, error)) {
        return root;
    }
    const std::filesystem::path found = root_above(std::filesystem::current_path(error));
    return found.empty() ? root : found;
}

// A parsed text: the fixture that owns the text, and the result.
struct Parsed {
    Fixture fixture;
    nex::ParseResult result;
};

// The largest tree, in nodes, whose full dump check_parse compares. Above it, check_parse compares
// the digests only. The dump indents each line by the depth of its node, so its size is the sum of
// the depths: a chain of n nodes gives about n squared spaces. Under this limit that is at most
// four million, and a file of any size is still checked by its digest, which is linear. A tree
// deeper than its node count is impossible, so the node count bounds the depth too.
inline constexpr std::uint64_t kFullDumpNodeLimit = 2000;

// Compares two parses of one text. The digests of the trees must match, and for a tree at or under
// the limit the full dumps must match too; the diagnostics must match by their digest and, when
// the digests agree, by their dump. Each comparison prints both values when it fails.
inline void expect_same_parse(const nex::ParseResult& first, const nex::ParseResult& second,
                              std::string_view source) {
    const std::uint64_t first_digest = digest(first.tree);
    const std::uint64_t second_digest = digest(second.tree);
    EXPECT_EQ(first_digest, second_digest) << "two parses of the same text give different trees";
    if (first_digest == second_digest && first.tree.node_count() <= kFullDumpNodeLimit) {
        EXPECT_EQ(dump(first.tree, source), dump(second.tree, source))
            << "two parses of the same text give different trees";
    }
    const std::uint64_t first_diagnostics = diagnostics_digest(first.diagnostics);
    const std::uint64_t second_diagnostics = diagnostics_digest(second.diagnostics);
    EXPECT_EQ(first_diagnostics, second_diagnostics)
        << "two parses of the same text give different diagnostics";
    if (first_diagnostics == second_diagnostics) {
        EXPECT_EQ(dump_diagnostics(first.diagnostics, source),
                  dump_diagnostics(second.diagnostics, source))
            << "two parses of the same text give different diagnostics";
    }
}

// One failure for a list of problems, with each problem on its own line.
inline void expect_no_problems(std::span<const std::string> problems) {
    if (problems.empty()) {
        return;
    }
    std::string listing;
    for (const std::string& problem : problems) {
        listing += problem;
        listing += '\n';
    }
    ADD_FAILURE() << listing;
}

// The tree of a parse of the file's current text, checked with validate_syntax: for a tree that a
// test parses itself and that check_parse does not see. Not to be called in a measured region, as
// it lexes the text again and allocates.
inline void expect_valid_tree(const nex::SourceMap& map, nex::FileId file,
                              const nex::ParseResult& result) {
    const std::string_view source = map.text(file).value();
    const std::vector<nex::Token> tokens = nex::lex(map, file).value().tokens;
    expect_no_problems(validate_syntax(result.tree, source, tokens, file));
}

// Parses the text with parse_once, twice, and checks it: the two parses must agree (see
// expect_same_parse), and the first tree and its diagnostics must pass validate_syntax and
// validate_diagnostics. The first result is returned. Every parser test goes through parse_checked,
// which is this with nex::parse and no limit on the diagnostics.
template <typename ParseOnce>
[[nodiscard]] Parsed check_parse(std::string text, ParseOnce parse_once) {
    Fixture fixture = make_fixture(std::move(text));
    nex::ParseResult first = parse_once(fixture.map, fixture.id).value();
    const nex::ParseResult second = parse_once(fixture.map, fixture.id).value();
    const std::string_view source = fixture.map.text(fixture.id).value();
    expect_same_parse(first, second, source);
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    expect_no_problems(validate_syntax(first.tree, source, tokens, fixture.id));
    expect_no_problems(validate_diagnostics(source, tokens, first.diagnostics));
    expect_no_problems(validate_recovery(first.tree, tokens, first.diagnostics, first.parse_stats));
    return Parsed{.fixture = std::move(fixture), .result = std::move(first)};
}

// The text parsed by nex::parse with no limit on the diagnostics (the validators need every one),
// checked as check_parse checks it.
[[nodiscard]] inline Parsed parse_checked(std::string text) {
    return check_parse(std::move(text), [](const nex::SourceMap& map, nex::FileId id) {
        return nex::parse(map, id, nex::kNoDiagnosticLimit);
    });
}

}  // namespace nex_test
