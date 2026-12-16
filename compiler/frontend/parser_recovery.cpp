#include "frontend/parser_recovery.hpp"

#include "frontend/token.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace nex {

TokenKind RecoveryTokens::kind_at(std::size_t index) const noexcept {
    return index < tokens_.size() ? tokens_[index].kind : TokenKind::eof;
}

// A malformed token stands for a name, as it does in the parser.
bool RecoveryTokens::is_name(std::size_t index) const noexcept {
    return kind_at(index) == TokenKind::ident || kind_at(index) == TokenKind::error;
}

bool RecoveryTokens::is_word(std::size_t index, std::string_view word) const noexcept {
    if (kind_at(index) != TokenKind::ident) {
        return false;
    }
    const Token token = tokens_[index];
    return text_.substr(token.begin, token.end - token.begin) == word;
}

bool RecoveryTokens::starts_test(std::size_t index) const noexcept {
    return is_word(index, "test") && kind_at(index + 1) == TokenKind::string_lit;
}

bool RecoveryTokens::starts_line(std::size_t index) const noexcept {
    if (index == 0 || index >= tokens_.size()) {
        return false;
    }
    const std::uint32_t before = tokens_[index - 1].begin;
    return text_.substr(before, tokens_[index].begin - before).contains('\n');
}

bool RecoveryTokens::has_public_shape(std::size_t index) const noexcept {
    const std::size_t next = index + 1;
    if (kind_at(next) == TokenKind::kw_static || is_word(next, "read") || is_word(next, "edit") ||
        is_word(next, "take")) {
        return kind_at(next + 1) == TokenKind::kw_fn && is_name(next + 2);
    }
    return std::ranges::contains(kNamedItemKinds, kind_at(next)) && is_name(next + 1);
}

bool RecoveryTokens::has_item_shape(std::size_t index) const noexcept {
    const TokenKind kind = kind_at(index);
    if (kind == TokenKind::kw_pub) {
        return has_public_shape(index);
    }
    if (kind == TokenKind::kw_impl) {
        return is_name(index + 1) || kind_at(index + 1) == TokenKind::less;
    }
    if (kind == TokenKind::kw_comptime) {
        return is_word(index + 1, "assert");
    }
    if (kind == TokenKind::at || std::ranges::contains(kNamedItemKinds, kind)) {
        return is_name(index + 1);
    }
    return starts_test(index);
}

bool RecoveryTokens::starts_item(std::size_t index) const noexcept {
    return std::ranges::contains(kItemStartKinds, kind_at(index)) || starts_test(index);
}

bool RecoveryTokens::is_boundary(std::size_t index) const noexcept {
    return std::ranges::contains(kBoundaryKinds, kind_at(index)) || starts_test(index);
}

bool RecoveryTokens::ends_function_body(std::size_t index) const noexcept {
    return std::ranges::contains(kFunctionBodyEnderKinds, kind_at(index)) || starts_test(index);
}

bool RecoveryTokens::ends_type_body(std::size_t index) const noexcept {
    return std::ranges::contains(kTypeBodyEnderKinds, kind_at(index)) || starts_test(index);
}

Scan RegionScanner::scan(const RecoveryTokens& source, RegionKind kind, std::size_t first,
                         std::size_t error) {
    stack().clear();
    braces_ = 0;
    blocks_ = 0;
    std::uint64_t looks = 0;
    const std::size_t eof = source.eof_index();
    std::size_t index = first;
    while (index < eof) {
        ++looks;
        if (index > first && index >= error && stops_at(source, kind, index, index > error)) {
            break;
        }
        track(source.kind_at(index), index == 0 ? TokenKind::eof : source.kind_at(index - 1));
        ++index;
    }
    return Scan{.resume = index, .looks = looks};
}

// The stack of brackets, made by the first scan.
std::vector<RegionScanner::Frame>& RegionScanner::stack() {
    if (!frames_.has_value()) {
        frames_.emplace();
    }
    return *frames_;
}

// The brackets as the lexer's stack has them: a closer pops only the opener it matches, except that
// a } pops the ( and [ above the brace it closes, and a line break with no brace open means that
// the lexer dropped the ( and [ that were left open (recovery rule R, which only acts then).
void RegionScanner::track(TokenKind kind, TokenKind previous) {
    switch (kind) {
        case TokenKind::l_paren:
            stack().push_back(Frame::paren);
            break;
        case TokenKind::l_bracket:
            stack().push_back(Frame::bracket);
            break;
        case TokenKind::l_brace: {
            const bool block = previous == TokenKind::fat_arrow ||
                               previous == TokenKind::kw_catch || previous == TokenKind::pipe;
            stack().push_back(block ? Frame::block : Frame::brace);
            ++braces_;
            blocks_ += block ? 1U : 0U;
            break;
        }
        case TokenKind::r_paren:
            pop_if(Frame::paren);
            break;
        case TokenKind::r_bracket:
            pop_if(Frame::bracket);
            break;
        case TokenKind::r_brace:
            close_brace();
            break;
        case TokenKind::nl:
            if (braces_ == 0) {
                stack().clear();
            }
            break;
        default:
            break;
    }
}

void RegionScanner::pop_if(Frame frame) {
    if (!stack().empty() && stack().back() == frame) {
        stack().pop_back();
    }
}

void RegionScanner::close_brace() {
    if (braces_ == 0) {
        return;
    }
    while (stack().back() != Frame::brace && stack().back() != Frame::block) {
        stack().pop_back();
    }
    blocks_ -= stack().back() == Frame::block ? 1U : 0U;
    stack().pop_back();
    --braces_;
}

// Whether the token at index ends the region. The statement level ends before a line break or the
// closing brace of the block when no brace of the region is open, and at a token that ends a
// function body whatever is open. The item level ends at a boundary token whatever is open, and
// otherwise at the line break that comes before an item start when no brace is open (the lexer
// emits that break even when a ( or [ was left open, recovery rule R). An item start in the middle
// of a line, other than a boundary token, does not end a region: it is more likely a keyword used
// where a name or an expression was wanted than the start of the next item. The token that the
// parser failed at (past_error is false) ends a region only as a line break or a closing brace: a
// keyword used as a name, as in `let type = 1`, does not cut the statement or the item in two. An
// item that failed inside a brace of the module (braced_item) also ends at the line break before
// an item start, whatever is open: inside a block, only before a token that ends a function body.
// Inside a brace, or a ( or [ that is still open, a word at the start of a line that starts no item
// (has_item_shape) ends no region. With nothing open, the word alone ends an item's region.
bool RegionScanner::stops_at(const RecoveryTokens& source, RegionKind kind, std::size_t index,
                             bool past_error) const noexcept {
    const TokenKind token = source.kind_at(index);
    if (kind == RegionKind::statement) {
        const bool block_level =
            braces_ == 0 && (token == TokenKind::nl || token == TokenKind::r_brace);
        return block_level ||
               (past_error && source.ends_function_body(index) && source.may_start_item(index));
    }
    if (past_error && source.is_boundary(index) && source.may_start_item(index)) {
        return true;
    }
    // The line break before an item.
    if (token != TokenKind::nl) {
        return false;
    }
    if (braces_ == 0) {
        // An open ( or [ here: the lexer made this break for the word (recovery rule R).
        return source.starts_item(index + 1) &&
               (!frames_.has_value() || frames_->empty() || source.has_item_shape(index + 1));
    }
    return kind == RegionKind::braced_item && source.has_item_shape(index + 1) &&
           (blocks_ == 0 ? source.starts_item(index + 1) : source.ends_function_body(index + 1));
}

}  // namespace nex
