// The seeded mutations of program_mutator.hpp (slice 3, step 9).
#include "program_mutator.hpp"

#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "source_fixture.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex_test {

namespace {

// What an insertion or a replacement puts in: every punctuation token, keywords, reserved words,
// names and literals, and the texts that start no token or a malformed one.
constexpr auto kTokens = std::to_array<std::string_view>(
    {"(",     ")",    "[",     "]",     "{",       "}",     ",",      ":",      ";",    ".",
     "..",    "->",   "=>",    "=",     "+=",      "+",     "-",      "*",      "/",    "%",
     "==",    "!=",   "<",     "<=",    ">",       ">=",    "!",      "&&",     "||",   "?",
     "@",     "|",    "^",     "_",     "fn",      "let",   "const",  "struct", "enum", "match",
     "if",    "else", "for",   "in",    "return",  "catch", "import", "pub",    "self", "true",
     "async", "init", "where", "x",     "Point",   "1",     "0x",     "1_",     "2.5",  "\"s\"",
     "\"",    "$",    "&",     "#",     "'a'",     "/*",    "*/",     "`",      "~",    "\\",
     "///",   "\n",   "\r",    "0b102", R"("a\q")"});

// The bytes that an injection puts in: NUL, a lone continuation byte, a lone lead byte, an
// overlong sequence, a surrogate, a byte that is never UTF-8, and a stray CR.
constexpr auto kBytes = std::to_array<std::string_view>(
    {std::string_view{"\0", 1}, "\x80", "\xC3", "\xC0\x80", "\xED\xA0\x80", "\xFF", "\r", "\x01"});

class Rng {
public:
    explicit Rng(std::uint64_t seed) : engine_{seed} {}

    [[nodiscard]] std::size_t below(std::size_t bound) { return engine_() % bound; }

private:
    std::mt19937_64 engine_;
};

[[nodiscard]] std::vector<nex::Token> tokens_of(std::string_view program) {
    const Fixture fixture = make_fixture(std::string{program});
    std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    std::erase_if(tokens,
                  [](const nex::Token& token) { return token.kind == nex::TokenKind::eof; });
    return tokens;
}

[[nodiscard]] std::string_view text_of(std::string_view program, const nex::Token& token) {
    return program.substr(token.begin, token.end - token.begin);
}

// The text with [begin, end) replaced by the replacement.
[[nodiscard]] std::string replaced(std::string_view program, std::size_t begin, std::size_t end,
                                   std::string_view replacement) {
    return std::string{program.substr(0, begin)} + std::string{replacement} +
           std::string{program.substr(end)};
}

[[nodiscard]] std::string swapped(std::string_view program, const nex::Token& first,
                                  const nex::Token& second) {
    return std::string{program.substr(0, first.begin)} + std::string{text_of(program, second)} +
           std::string{program.substr(first.end, second.begin - first.end)} +
           std::string{text_of(program, first)} + std::string{program.substr(second.end)};
}

}  // namespace

std::string mutate(std::string_view program, MutationKind kind, std::uint64_t seed) {
    Rng rng{seed};
    const std::vector<nex::Token> tokens = tokens_of(program);
    if (tokens.empty()) {
        return replaced(program, 0, 0, kTokens.at(rng.below(kTokens.size())));
    }
    const nex::Token& token = tokens.at(rng.below(tokens.size()));
    const std::string_view word = kTokens.at(rng.below(kTokens.size()));
    switch (kind) {
        case MutationKind::delete_token:
            return replaced(program, token.begin, token.end, "");
        case MutationKind::insert_token:
            return replaced(program, token.begin, token.begin, std::string{word} + " ");
        case MutationKind::duplicate_token:
            return replaced(program, token.end, token.end,
                            " " + std::string{text_of(program, token)});
        case MutationKind::swap_tokens: {
            if (tokens.size() < 2) {
                return std::string{program};
            }
            const std::size_t index = rng.below(tokens.size() - 1);
            return swapped(program, tokens.at(index), tokens.at(index + 1));
        }
        case MutationKind::truncate:
            return std::string{program.substr(0, rng.below(program.size() + 1))};
        case MutationKind::replace_token:
            return replaced(program, token.begin, token.end, word);
        case MutationKind::inject_byte: {
            const std::size_t at = rng.below(program.size() + 1);
            return replaced(program, at, at, kBytes.at(rng.below(kBytes.size())));
        }
    }
    std::unreachable();
}

}  // namespace nex_test
