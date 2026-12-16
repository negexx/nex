// Seeded mutations of a program's text, for the properties of the parser on bad input (slice 3,
// step 9). A mutation works on the tokens that the lexer gives, so it deletes, inserts, copies,
// swaps or replaces a whole token, or cuts the text at any byte, or puts one stray byte in it.
// The same text, kind and seed give the same mutant on every standard library.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace nex_test {

enum class MutationKind : std::uint8_t {
    delete_token,
    insert_token,
    duplicate_token,
    swap_tokens,
    truncate,
    replace_token,
    inject_byte,
};

inline constexpr std::size_t kMutationKindCount = 7;

inline constexpr std::array kMutationKinds{
    MutationKind::delete_token, MutationKind::insert_token, MutationKind::duplicate_token,
    MutationKind::swap_tokens,  MutationKind::truncate,     MutationKind::replace_token,
    MutationKind::inject_byte,
};

[[nodiscard]] constexpr std::string_view name_of(MutationKind kind) noexcept {
    switch (kind) {
        case MutationKind::delete_token:
            return "delete a token";
        case MutationKind::insert_token:
            return "insert a token";
        case MutationKind::duplicate_token:
            return "duplicate a token";
        case MutationKind::swap_tokens:
            return "swap two tokens";
        case MutationKind::truncate:
            return "truncate";
        case MutationKind::replace_token:
            return "replace a token";
        case MutationKind::inject_byte:
            return "inject a byte";
    }
    std::unreachable();
}

// The text after one mutation of the given kind, chosen by the seed. A text with no token is
// mutated by an insertion at its start. The text is not checked: a mutant is usually invalid.
[[nodiscard]] std::string mutate(std::string_view program, MutationKind kind, std::uint64_t seed);

}  // namespace nex_test
