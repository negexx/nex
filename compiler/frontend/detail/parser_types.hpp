// Paths and types. Part of the parser: parser.cpp includes it, and nothing else does.
#pragma once

#include "frontend/detail/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <span>

namespace nex::detail {

// ----- Paths -----

// path = IDENT { "." IDENT }
inline Parsed<Path> Parser::parse_path(PathEnd end) {
    const Parsed<Token> first = expect_name();
    if (!first) {
        return stop();
    }
    Gathered<Span> segments{scratch_segments_};
    segments.push(token_span(*first));
    while (cursor_.peek().kind == Kind::dot) {
        if (end == PathEnd::before_import_list && cursor_.peek(1).kind == Kind::l_brace) {
            break;
        }
        cursor_.advance();
        const Parsed<Token> segment = expect_name();
        if (!segment) {
            return stop();
        }
        segments.push(token_span(*segment));
    }
    return Path{.segments = tree_.add_list<SegmentKind>(segments.elements())};
}

// ----- Types -----

// type = named_type | array_type
// named_type = path [ type_args ]       type_args = "<" type { "," type } ">"
// array_type = "[" type ";" expr "]"
//
// The one recursive function of the types: an array element and each type argument come back
// through it, so its guard counts the nesting of both. The array's remaining tokens are read by
// finish_array_type, which does not recurse.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<TypeId> Parser::parse_type() {
    const DepthGuard guard{depth_, DepthSite::type};
    const Token first = cursor_.peek();
    if (guard.too_deep()) {
        return report(Problem::nesting_too_deep, first);
    }
    if (test_item_here()) {
        return report(Problem::unexpected_token, first, kExpectedType);
    }
    if (first.kind == Kind::l_bracket) {
        cursor_.advance();
        const Parsed<TypeId> element = parse_type();
        if (!element) {
            return stop();
        }
        return finish_array_type(first.begin, *element);
    }
    if (first.kind != Kind::ident) {
        return parse_leaf_type(first);
    }
    const Parsed<Path> path = parse_path(PathEnd::whole);
    if (!path) {
        return stop();
    }
    Gathered<TypeId> type_args{scratch_types_};
    if (cursor_.peek().kind == Kind::less) {
        cursor_.advance();
        while (true) {
            const Parsed<TypeId> argument = parse_type();
            if (!argument) {
                return stop();
            }
            type_args.push(*argument);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
        }
        if (!expect_close_angle()) {
            return stop();
        }
    }
    return make_named_type(first.begin, *path, type_args.elements());
}

// The types that no name starts: a malformed token, which stands for one type, and every other
// token, which is not the start of a type. Out of the recursion (see "Stack frames").
inline Parsed<TypeId> Parser::parse_leaf_type(const Token& first) {
    if (first.kind == Kind::error) {
        cursor_.advance();
        return tree_.add(TypeNode{.span = token_range(first), .data = ErrorType{}});
    }
    return report(Problem::unexpected_token, first, kExpectedType);
}

// The node of a named type with its arguments, which are the elements gathered so far.
inline TypeId Parser::make_named_type(std::uint32_t begin, const Path& path,
                                      std::span<const TypeId> type_args) {
    return tree_.add(TypeNode{
        .span = range_from(begin),
        .data = NamedType{.path = path, .type_args = tree_.add_list<TypeArgKind>(type_args)}});
}

// The rest of an array type after its element: ";" expr "]".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<TypeId> Parser::finish_array_type(std::uint32_t begin, TypeId element) {
    if (!expect(Kind::semicolon, "`;`")) {
        return stop();
    }
    const Parsed<ExprId> length = parse_expression(StructLiterals::allowed);
    if (!length) {
        return stop();
    }
    if (!expect(Kind::r_bracket, "`]`")) {
        return stop();
    }
    return tree_.add(TypeNode{.span = range_from(begin),
                              .data = ArrayType{.element = element, .length = *length}});
}

}  // namespace nex::detail
