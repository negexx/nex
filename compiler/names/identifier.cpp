#include "names/identifier.hpp"

#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "names/name_codes.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>

namespace nex::names {

namespace {

[[nodiscard]] constexpr bool is_ascii(char character) noexcept {
    return static_cast<unsigned char>(character) < 0x80U;
}

}  // namespace

// The lexer decides, so the table of keywords and reserved words stays in one place.
bool is_identifier(std::string_view text) {
    if (!std::ranges::all_of(text, is_ascii)) {
        return false;
    }
    SourceMap map;
    const auto file = map.add("identifier", std::string{text});
    if (!file) {
        return false;
    }
    const auto lexed = lex(map, *file);
    // One token and the eof that ends every list.
    if (!lexed || !lexed->diagnostics.empty() || lexed->tokens.size() != 2) {
        return false;
    }
    const Token& token = lexed->tokens.front();
    return token.kind == TokenKind::ident && token.begin == 0 && token.end == text.size();
}

std::optional<std::string> module_path_of(std::string_view relative_path) {
    constexpr std::string_view kExtension{".nex"};
    if (!relative_path.ends_with(kExtension)) {
        return std::nullopt;
    }
    relative_path.remove_suffix(kExtension.size());
    // Splitting an empty text gives no segment at all, so it is refused here.
    if (relative_path.empty()) {
        return std::nullopt;
    }
    for (const auto segment : std::views::split(relative_path, '/')) {
        if (!is_identifier(std::string_view{segment})) {
            return std::nullopt;
        }
    }
    std::string path{relative_path};
    std::ranges::replace(path, '/', '.');
    return path;
}

Diagnostic not_a_module_path(std::string_view display_path) {
    return Diagnostic{
        .code = kNotAModulePath,
        .severity = Severity::error,
        .message = "not a module path: each folder and the file name must be an identifier that "
                   "is not a keyword or a reserved word",
        .primary = PathOnly{std::string{display_path}},
        .related = {},
        .help = std::nullopt,
    };
}

}  // namespace nex::names
