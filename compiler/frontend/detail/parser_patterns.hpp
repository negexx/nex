// Match and patterns. Part of the parser: parser.cpp includes it, and nothing else does.
#pragma once

#include "frontend/detail/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace nex::detail {

// ----- Match and patterns -----

// match_expr = "match" [ "edit" | "take" ] expr "{" [ arm { list_sep arm } [ list_sep ] ] "}",
// list_sep being a comma or a line break. At "match". "edit" and "take" are the mode only when a
// name or `self` follows; `match take {` matches a value of that name. The head is an expression in
// which a struct literal is forbidden (the head restriction), so the "{" after it opens the body.
// The arms are read in a loop, so a match of any number of arms opens no level of its own: the
// expressions and blocks of the arms are the levels, and each takes its guard.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<ExprId> Parser::parse_match() {
    const std::uint32_t begin = cursor_.advance().begin;
    // The token that the head starts at: parse_expression counts the step of reading it.
    const std::optional<AccessMode> mode = take_match_mode(cursor_.token_at(cursor_.index()));
    const Parsed<ExprId> scrutinee = parse_expression(StructLiterals::forbidden);
    if (!scrutinee || !consume(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, brace_body()};
    Gathered<Arm> arms{scratch_arms_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (ends_body_at_start()) {
            return report_unclosed_body();
        }
        const Parsed<Arm> arm = parse_arm();
        if (!arm) {
            return stop();
        }
        arms.push(*arm);
        if (!take_arm_separator()) {
            return stop();
        }
    }
    return finish_match(begin, *scrutinee, mode, arms.elements());
}

// The mode of a match, consumed where its word is one. At the word or at the head.
inline std::optional<AccessMode> Parser::take_match_mode(const Token& word) {
    for (const AccessMode mode : {AccessMode::edit, AccessMode::take}) {
        if (take_mode_marker(word, mode)) {
            return mode;
        }
    }
    return std::nullopt;
}

// What follows an arm: a comma or a line break, which is consumed, or the "}" that ends the
// match. False after the report of anything else.
inline bool Parser::take_arm_separator() {
    const Token separator = cursor_.peek();
    if (separator.kind == Kind::comma || separator.kind == Kind::nl) {
        cursor_.advance();
        return true;
    }
    if (separator.kind != Kind::r_brace) {
        static_cast<void>(report(Problem::unexpected_token, separator, "`,`, a line break or `}`"));
        return false;
    }
    return true;
}

// The "}" of a match and its node, which holds the arms gathered.
inline ExprId Parser::finish_match(std::uint32_t begin, ExprId scrutinee,
                                   std::optional<AccessMode> mode, std::span<const Arm> arms) {
    cursor_.advance();
    return tree_.add(ExprNode{
        .span = range_from(begin),
        .data =
            Match{.scrutinee = scrutinee, .arms = tree_.add_list<ArmKind>(arms), .mode = mode}});
}

// arm = pattern "=>" ( expr | block ). A block body is a BlockExpr. A struct literal is allowed
// in the body: the body is not part of a head.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<Arm> Parser::parse_arm() {
    const Parsed<PatternId> pattern = parse_pattern();
    if (!pattern || !expect(Kind::fat_arrow, "`=>`")) {
        return stop();
    }
    const Parsed<ExprId> body = cursor_.peek().kind == Kind::l_brace
                                    ? parse_block_expression()
                                    : parse_expression(StructLiterals::allowed);
    if (!body) {
        return stop();
    }
    return Arm{.pattern = *pattern, .body = *body};
}

// pattern = "_" | IDENT | case_pattern. A bare name is a binding, unless a "." follows it: that
// is the type or the module of a case. A pattern nested in the payload of a case is a level of
// nesting, so the guard of DepthSite::pattern is here, the leaf of a nest included.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<PatternId> Parser::parse_pattern() {
    const DepthGuard guard{depth_, DepthSite::pattern};
    const Token first = cursor_.peek();
    if (guard.too_deep()) {
        return report_too_deep(first);
    }
    if (test_item_here()) {
        return report(Problem::unexpected_token, first, kExpectedPattern);
    }
    switch (first.kind) {
        case Kind::dot:
            return parse_case_pattern(first.begin);
        case Kind::ident:
            if (cursor_.peek(1).kind == Kind::dot) {
                return parse_case_pattern(first.begin);
            }
            return parse_leaf_pattern(first);
        default:
            return parse_leaf_pattern(first);
    }
}

// The patterns that hold no other pattern: a wildcard, a binding, a malformed token (one
// pattern, which the lexer reported) and a token that starts none. Out of the recursion.
inline Parsed<PatternId> Parser::parse_leaf_pattern(const Token& first) {
    switch (first.kind) {
        case Kind::underscore:
            cursor_.advance();
            return tree_.add(PatternNode{.span = token_range(first), .data = WildcardPattern{}});
        case Kind::ident:
            cursor_.advance();
            return tree_.add(PatternNode{.span = token_range(first),
                                         .data = BindingPattern{.name = token_range(first)}});
        case Kind::error:
            cursor_.advance();
            return tree_.add(PatternNode{.span = token_range(first), .data = ErrorPattern{}});
        default:
            return report(Problem::unexpected_token, first, kExpectedPattern);
    }
}

// case_pattern = ( "." IDENT | IDENT "." path ) [ payload ], the payload being "(" [ pattern
// { "," pattern } [ "," ] ] ")". At the "." or at the first name of the path.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<PatternId> Parser::parse_case_pattern(std::uint32_t begin) {
    const bool leading_dot = cursor_.peek().kind == Kind::dot;
    const Parsed<Path> path = leading_dot ? parse_context_case_path() : parse_path(PathEnd::whole);
    if (!path) {
        return stop();
    }
    const bool has_payload = cursor_.peek().kind == Kind::l_paren;
    PatternListId payload;
    if (has_payload) {
        const Parsed<PatternListId> list = parse_pattern_payload();
        if (!list) {
            return stop();
        }
        payload = *list;
    }
    return tree_.add(PatternNode{.span = range_from(begin),
                                 .data = CasePattern{.path = *path,
                                                     .payload = payload,
                                                     .leading_dot = leading_dot,
                                                     .has_payload = has_payload}});
}

// The name after the dot of a contextual case, as a path of one segment. At ".".
inline Parsed<Path> Parser::parse_context_case_path() {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    Gathered<Span> segments{scratch_segments_};
    segments.push(token_span(*name));
    return Path{.segments = tree_.add_list<SegmentKind>(segments.elements())};
}

// "(" [ pattern { "," pattern } [ "," ] ] ")". At "(". No patterns is an empty list.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<PatternListId> Parser::parse_pattern_payload() {
    cursor_.advance();
    Gathered<PatternId> payload{scratch_patterns_};
    while (cursor_.peek().kind != Kind::r_paren) {
        const Parsed<PatternId> pattern = parse_pattern();
        if (!pattern) {
            return stop();
        }
        payload.push(*pattern);
        if (cursor_.peek().kind != Kind::comma) {
            break;
        }
        cursor_.advance();
    }
    if (!expect(Kind::r_paren, "`,` or `)`")) {
        return stop();
    }
    return tree_.add_list<PatternListKind>(payload.elements());
}

}  // namespace nex::detail
