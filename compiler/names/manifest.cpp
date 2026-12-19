#include "names/manifest.hpp"

#include "names/identifier.hpp"
#include "names/name_codes.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace nex::names {

namespace {

// What the lines read so far have given.
struct Draft {
    bool has_package = false;
    std::optional<std::string> name;
    std::optional<std::string> source;
};

// What is wrong with a line: the message of its diagnostic, or nullopt when nothing is.
using Problem = std::optional<std::string_view>;

constexpr std::string_view kBlanks{" \t"};
constexpr std::string_view kExpectedLine =
    "expected [package], a key with a string value, or a comment";
constexpr std::string_view kBadString =
    "the value must be a string in double quotes with no backslash or tab";

// TOML forbids a control character other than tab anywhere, comments included. A line holds no LF,
// and the CR of a CR LF is not part of it.
[[nodiscard]] constexpr bool is_forbidden_control(char character) noexcept {
    const auto byte = static_cast<std::uint8_t>(character);
    return (byte < 0x20U && character != '\t') || byte == 0x7FU;
}

[[nodiscard]] constexpr std::string_view trim_start(std::string_view text) noexcept {
    return text.substr(std::min(text.find_first_not_of(kBlanks), text.size()));
}

[[nodiscard]] constexpr std::string_view trim_end(std::string_view text) noexcept {
    // With nothing but blanks, npos + 1 is 0.
    return text.substr(0, text.find_last_not_of(kBlanks) + 1);
}

[[nodiscard]] constexpr bool is_blank_or_comment(std::string_view text) noexcept {
    const std::string_view rest = trim_start(text);
    return rest.empty() || rest.starts_with('#');
}

// A relative path with "/", with no empty, "." or ".." segment, and nothing that another system
// reads as a separator or a drive.
[[nodiscard]] constexpr bool is_source_path(std::string_view path) noexcept {
    return !path.empty() && path.find_first_of("\\:") == std::string_view::npos &&
           std::ranges::all_of(std::views::split(path, '/'), [](const auto part) {
               const std::string_view segment{part};
               return !segment.empty() && segment != "." && segment != "..";
           });
}

// A call in a static_assert shows that the function is a constant expression under every compiler.
static_assert(is_source_path("src/a") && !is_source_path("src/../a") && !is_source_path(""));

// The value of a key: a basic string, then nothing but blanks and a comment.
[[nodiscard]] constexpr std::expected<std::string_view, std::string_view>
read_string(std::string_view text) noexcept {
    if (!text.starts_with('"')) {
        return std::unexpected{kBadString};
    }
    text.remove_prefix(1);
    const std::size_t quote = text.find('"');
    if (quote == std::string_view::npos) {
        return std::unexpected{kBadString};
    }
    const std::string_view value = text.substr(0, quote);
    // A tab is the one control character left in a line.
    if (value.find_first_of("\\\t") != std::string_view::npos) {
        return std::unexpected{kBadString};
    }
    if (!is_blank_or_comment(text.substr(quote + 1))) {
        return std::unexpected{std::string_view{"unexpected text after the value"}};
    }
    return value;
}

static_assert(read_string(R"("a" # name)") == "a" && !read_string("a") && !read_string(R"("a" b)"));

// key = "value", with line starting at the key.
[[nodiscard]] Problem read_key(std::string_view line, Draft& draft) {
    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
        return kExpectedLine;
    }
    const std::string_view key = trim_end(line.substr(0, equals));
    const bool is_name = key == "name";
    if (!is_name && key != "source") {
        return "unknown key: the keys are name and source";
    }
    if (!draft.has_package) {
        return "a key must come after [package]";
    }
    std::optional<std::string>& slot = is_name ? draft.name : draft.source;
    if (slot) {
        return "this key is given twice";
    }
    const auto value = read_string(trim_start(line.substr(equals + 1)));
    if (!value) {
        return value.error();
    }
    if (is_name && !is_identifier(*value)) {
        return "name must be an ASCII identifier";
    }
    if (!is_name && !is_source_path(*value)) {
        return R"(source must be a relative path with "/" and no "." or ".." segment)";
    }
    slot = std::string{*value};
    return std::nullopt;
}

// One line without its LF or CR LF.
[[nodiscard]] Problem read_line(std::string_view line, Draft& draft) {
    if (first_invalid_utf8(line)) {
        return "the manifest is not valid UTF-8";
    }
    if (std::ranges::any_of(line, is_forbidden_control)) {
        return "control character in the manifest";
    }
    if (is_blank_or_comment(line)) {
        return std::nullopt;
    }
    const std::string_view content = trim_start(line);
    if (!content.starts_with('[')) {
        return read_key(content, draft);
    }
    constexpr std::string_view kHeader{"[package]"};
    if (!content.starts_with(kHeader) || !is_blank_or_comment(content.substr(kHeader.size()))) {
        return kExpectedLine;
    }
    if (draft.has_package) {
        return "[package] is given twice";
    }
    draft.has_package = true;
    return std::nullopt;
}

[[nodiscard]] Diagnostic bad_package(Location primary, std::string_view message) {
    return Diagnostic{
        .code = kBadPackage,
        .severity = Severity::error,
        .message = std::string{message},
        .primary = std::move(primary),
        .related = {},
        .help = std::nullopt,
    };
}

}  // namespace

std::expected<Manifest, Diagnostic> read_manifest(const SourceMap& map, FileId file) {
    const std::string_view text = map.text(file).value_or(std::string_view{});
    Draft draft;
    std::size_t begin = 0;
    for (const auto part : std::views::split(text, '\n')) {
        std::string_view line{part};
        const std::size_t next = begin + line.size() + 1;
        // A CR belongs to the line ending only when an LF follows it.
        if (next <= text.size() && line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        const Problem problem =
            begin == 0 && line.starts_with(kByteOrderMark)
                ? Problem{"the manifest starts with a byte order mark: save it without one"}
                : read_line(line, draft);
        if (problem) {
            // The map holds no text that 32-bit offsets cannot address.
            const Span span{.file = file,
                            .begin = static_cast<std::uint32_t>(begin),
                            .end = static_cast<std::uint32_t>(begin + line.size())};
            return std::unexpected{bad_package(span, *problem)};
        }
        begin = next;
    }
    if (!draft.name) {
        const std::string_view path = map.path(file).value_or(std::string_view{});
        return std::unexpected{
            bad_package(PathOnly{std::string{path}}, "the manifest has no package name")};
    }
    Manifest manifest{.name = std::move(*draft.name)};
    if (draft.source) {
        manifest.source = std::move(*draft.source);
    }
    return manifest;
}

}  // namespace nex::names
