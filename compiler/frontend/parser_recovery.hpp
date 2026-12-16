// Recovery of the parser (slice 3, step 10b): the token sets that end a body or an item, and the
// scan that finds where a region of skipped tokens ends. parser.cpp owns the rest of the recovery:
// where a region starts, what is rolled back, and the error node that stands for the region.
//
// A recovery region is the run of tokens [first, resume) of one failed item or statement, from its
// first token up to the token where parsing goes on. It always holds its first token, so every
// region makes progress, and it ends at the end of the file at the latest. The scan counts the
// brackets from the first token of the item or statement, as the lexer's stack does, so a closer
// that has no opener in the region is ignored (at the item level) or ends the region (at the
// statement level, where it is the closing brace of the block). Only tokens at or after the place
// where the parser failed can end a region: the tokens before it are counted for the depth and
// never stop the scan, so the item `pub fn broken(` is not cut after its `pub`. The token that the
// parser failed at ends a region only as a line break or a closing brace, never as a keyword: in
// `let type = 1` the `type` is a keyword used as a name, and the statement is one region.
//
// The tables below are the sets of the reference's grammar (docs/language/reference.md) that mean
// "an item or a member starts here". They hold keywords and `@`, and the contextual word `test`
// before a string literal, which is the one item that starts with a name. `test` is no entry of the
// tables: starts_test says it from the text.
//
// A word of the tables can also be a name that is wrong, as `type: u8` is. At the start of a line
// it is taken for an item only if what follows it is what its item needs (has_item_shape); in the
// middle of a line it is taken by its kind where the rules below say so.
#pragma once

#include "frontend/token.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nex {

// The tokens that start an item at the module level: `pub fn struct enum interface impl import type
// const comptime @`, and `test` before a string. A region of the item level ends right before the
// line break that comes before one, with no brace open (the item loop takes the break). In the
// middle of a line only the boundary tokens below end a region.
inline constexpr std::array kItemStartKinds{
    TokenKind::kw_pub,       TokenKind::kw_fn,       TokenKind::kw_struct, TokenKind::kw_enum,
    TokenKind::kw_interface, TokenKind::kw_impl,     TokenKind::kw_import, TokenKind::kw_type,
    TokenKind::kw_const,     TokenKind::kw_comptime, TokenKind::at,
};

// The words of kItemStartKinds that a name follows in their item. `pub` takes each of them.
inline constexpr std::array kNamedItemKinds{
    TokenKind::kw_fn,   TokenKind::kw_struct, TokenKind::kw_enum,   TokenKind::kw_interface,
    TokenKind::kw_type, TokenKind::kw_const,  TokenKind::kw_import,
};

// The tokens that no function body, struct body, parameter list, type or expression can contain:
// they start an item wherever they are met, so a scan ends a region at one at any depth. `test`
// before a string is the seventh.
inline constexpr std::array kBoundaryKinds{
    TokenKind::kw_struct, TokenKind::kw_enum,   TokenKind::kw_interface,
    TokenKind::kw_impl,   TokenKind::kw_import, TokenKind::kw_type,
};

// The tokens that end an unclosed function body at the start of a statement, or where an expression
// of the body cannot go on: the boundary tokens, and `fn pub @`, which start no statement (a
// function holds no function, and attributes and `pub` are for items and members). `const` and
// `comptime` are not here: they start the statements `const x = 1` and `comptime assert(...)`.
inline constexpr std::array kFunctionBodyEnderKinds{
    TokenKind::kw_struct, TokenKind::kw_enum,   TokenKind::kw_interface,
    TokenKind::kw_impl,   TokenKind::kw_import, TokenKind::kw_type,
    TokenKind::kw_fn,     TokenKind::kw_pub,    TokenKind::at,
};

// The tokens that end an unclosed struct, enum, interface or impl body at the start of a member, or
// where an expression of a member cannot go on: the boundary tokens, and `const` and `comptime`,
// which no member starts with. `fn pub @ static` are not here: they start members (a method, a
// field with `pub`, an attribute, a receiver).
inline constexpr std::array kTypeBodyEnderKinds{
    TokenKind::kw_struct, TokenKind::kw_enum, TokenKind::kw_interface, TokenKind::kw_impl,
    TokenKind::kw_import, TokenKind::kw_type, TokenKind::kw_const,     TokenKind::kw_comptime,
};

// The tokens of one file and its text, with the questions that recovery asks about them. An index
// past the last token means the end of the file.
class RecoveryTokens {
public:
    RecoveryTokens(std::string_view text, std::span<const Token> tokens) noexcept
        : text_{text}, tokens_{tokens} {}

    [[nodiscard]] std::span<const Token> tokens() const noexcept { return tokens_; }

    [[nodiscard]] std::size_t eof_index() const noexcept { return tokens_.size() - 1; }

    // The kind of the token at index, or eof past the end.
    [[nodiscard]] TokenKind kind_at(std::size_t index) const noexcept;

    // The word `test` followed by a string literal: the one item that starts with a name.
    [[nodiscard]] bool starts_test(std::size_t index) const noexcept;

    // An item starts at the token: one of kItemStartKinds, or `test` before a string.
    [[nodiscard]] bool starts_item(std::size_t index) const noexcept;

    // The token is one that no body can contain: one of kBoundaryKinds, or `test` before a string.
    [[nodiscard]] bool is_boundary(std::size_t index) const noexcept;

    // The token ends an unclosed function body (kFunctionBodyEnderKinds, or `test` before a
    // string).
    [[nodiscard]] bool ends_function_body(std::size_t index) const noexcept;

    // The token ends an unclosed type body (kTypeBodyEnderKinds, or `test` before a string).
    [[nodiscard]] bool ends_type_body(std::size_t index) const noexcept;

    // A line break comes between the token and the one before it. The lexer makes no nl inside (
    // and [ or after a continuation token, so the text says it.
    [[nodiscard]] bool starts_line(std::size_t index) const noexcept;

    // The token starts an item and what follows it is what that item needs: a name after `fn`,
    // `type`, `struct`, `enum`, `interface`, `const`, `import` and `@`, a name or `<` after
    // `impl`, after `pub` one of those items or a method, `assert` after `comptime`, a string
    // after `test`.
    [[nodiscard]] bool has_item_shape(std::size_t index) const noexcept;

    // The token may be an item where it stands: at the start of a line only with the shape of one.
    [[nodiscard]] bool may_start_item(std::size_t index) const noexcept {
        return !starts_line(index) || has_item_shape(index);
    }

private:
    [[nodiscard]] bool is_name(std::size_t index) const noexcept;
    [[nodiscard]] bool is_word(std::size_t index, std::string_view word) const noexcept;
    // `pub` is followed by an item that takes it, or by a method: [ receiver_mode ] "fn" IDENT.
    [[nodiscard]] bool has_public_shape(std::size_t index) const noexcept;

    std::string_view text_;
    std::span<const Token> tokens_;
};

// What a region is a region of: it decides where the scan stops.
enum class RegionKind : std::uint8_t {
    // An item of the module: the region ends at the line break before an item start with no brace
    // open, or at a boundary token at any depth.
    item,
    // An item that failed inside a brace of the module (an import list, or a struct literal or a
    // match of a constant): as an item, and the region also ends at a line break before an item
    // start, inside any brace. No such token starts a line of a list, a literal or a match. A
    // block of a match arm or of a catch holds `const` and `comptime` statements, so inside one
    // only a token that ends a function body ends the region.
    braced_item,
    // A statement of a block: the region ends before the line break at the block's own depth, or
    // before the closing brace of the block, or at a token that ends a function body.
    statement,
};

// Where a scan ended, and what it cost.
struct Scan {
    // The index of the token where parsing goes on: the token that ended the region, or the eof.
    std::size_t resume{};
    // The tokens looked at, which the parser adds to its cursor steps.
    std::uint64_t looks{};
};

// Finds the end of a region. It keeps the brackets of the scan in a vector that it reuses, so a
// parse of many regions allocates for its deepest one only, and a parse with none allocates
// nothing. The vector is the scanner's own, not a scratch stack of the parser: nothing else reads
// it.
class RegionScanner {
public:
    // Scans the tokens of the region that begins at first, which is always inside it. error is the
    // index of the token where the parser failed, at or after first: no token before it ends the
    // region, and the token at it may.
    [[nodiscard]] Scan scan(const RecoveryTokens& source, RegionKind kind, std::size_t first,
                            std::size_t error);

private:
    // A block is a brace of its own kind: the `{` of a match arm after `=>`, or of a catch after
    // `catch` or the `|` of its capture.
    enum class Frame : std::uint8_t { paren, bracket, brace, block };

    [[nodiscard]] std::vector<Frame>& stack();
    // previous is the kind of the token before the one of that kind.
    void track(TokenKind kind, TokenKind previous);
    void pop_if(Frame frame);
    void close_brace();
    [[nodiscard]] bool stops_at(const RecoveryTokens& source, RegionKind kind, std::size_t index,
                                bool past_error) const noexcept;

    // Made by the first scan, so that a parse with no error makes none: in a debug build of the
    // MSVC library every container allocates a block for its iterator checks when it is made.
    std::optional<std::vector<Frame>> frames_;
    std::size_t braces_ = 0;
    // The braces that are blocks.
    std::size_t blocks_ = 0;
};

}  // namespace nex
