// Blocks and statements.

#include "frontend/detail/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/parser_recovery.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <variant>

namespace nex::detail {

namespace {

// The assignment operator that a token is, or nothing.
[[nodiscard]] constexpr std::optional<AssignOp> assign_op_of(Kind kind) noexcept {
    switch (kind) {
        case Kind::equal:
            return AssignOp::assign;
        case Kind::plus_equal:
            return AssignOp::add;
        case Kind::minus_equal:
            return AssignOp::subtract;
        case Kind::star_equal:
            return AssignOp::multiply;
        case Kind::slash_equal:
            return AssignOp::divide;
        case Kind::percent_equal:
            return AssignOp::remainder;
        default:
            return std::nullopt;
    }
}

}  // namespace

// ----- Statements -----

// block = "{" [ statement { NL statement } ] "}". At "{". A block is a level of nesting, so the
// guard of DepthSite::block is here, and a block in a block takes one more.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_block() {
    const DepthGuard guard{depth_, DepthSite::block};
    const Token open = cursor_.peek();
    if (guard.too_deep()) {
        return report_too_deep(open);
    }
    if (!consume(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::function_body};
    Gathered<StmtId> statements{scratch_stmts_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (!parse_block_step(statements)) {
            return stop();
        }
    }
    return finish_block(open.begin, statements.elements());
}

// The "}" of a block and its node, which holds the statements gathered.
StmtId Parser::finish_block(std::uint32_t begin, std::span<const StmtId> statements) {
    cursor_.advance();
    return tree_.add(
        StmtNode{.span = range_from(begin),
                 .data = BlockStmt{.statements = tree_.add_list<StmtListKind>(statements)}});
}

// One step of the loop of a block, which is at a token that is not the closing brace: a line
// break that no statement ends with (taken), or a statement with the line break that follows
// it, or the recovery from a statement that is wrong. False when the body ends here and the
// failure goes on up (failure_ says how): the end of the file, or a token that starts an item.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
bool Parser::parse_block_step(Gathered<StmtId>& statements) {
    const Token first = cursor_.peek();
    if (first.kind == Kind::nl || at_body_end()) {
        return pass_block_step(first);
    }
    const Region region = region_at(first);
    const std::uint64_t regions_before = error_regions_;
    const Parsed<StmtId> statement = parse_statement();
    if (!statement) {
        return recover_statement(statements, region);
    }
    return end_statement(statements, *statement, regions_before);
}

// A step of a block that holds no statement: a line break that no statement ends with is taken.
// Where the body ends instead (the end of the file, an item), the step reports it and is false.
bool Parser::pass_block_step(const Token& first) {
    if (first.kind == Kind::nl) {
        cursor_.advance();
        return true;
    }
    static_cast<void>(report_unclosed_body());
    return false;
}

// The region that starts at a token, which the failed statement that starts there is rolled
// back to.
Parser::Region Parser::region_at(const Token& first) const {
    return Region{.first_index = cursor_.index(),
                  .begin = first.begin,
                  .mark = tree_.mark(),
                  .skipped_before = tokens_skipped_};
}

// What follows a statement that was parsed: the statement is kept, and a line break or the
// closing brace of the block must follow it. Anything else is recovered from a region that
// starts at the token that follows the statement.
bool Parser::end_statement(Gathered<StmtId>& statements, StmtId statement,
                           std::uint64_t regions_before) {
    statements.push(statement);
    const Token next = cursor_.peek();
    if (next.kind == Kind::nl) {
        cursor_.advance();
        return true;
    }
    if (next.kind == Kind::r_brace) {
        return true;
    }
    report_separator(next, regions_before, "a line break or `}`");
    return recover_statement(statements, region_at(next));
}

// Recovers from a statement that failed: its region becomes an ErrorStmt in the block. False
// when the failure ends the body instead, which no statement loop recovers from.
bool Parser::recover_statement(Gathered<StmtId>& statements, const Region& region) {
    if (failure_ == FailureKind::end_of_body) {
        return false;
    }
    const LocalSpan span = recover_region(RegionKind::statement, region);
    statements.push(tree_.add(StmtNode{.span = span, .data = ErrorStmt{}}));
    return true;
}

// statement = binding_stmt | const_binding | discard_stmt | return_stmt | throw_stmt
//           | comptime_assert | if_stmt | for_stmt | block | expr_stmt. The statement is
// decided by its first token.
// A prefix operator cannot begin a statement, so it is rejected here.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_statement() {
    const Token first = cursor_.peek();
    switch (first.kind) {
        case Kind::kw_let:
        case Kind::kw_var:
            return parse_binding(first);
        case Kind::kw_const:
            return parse_const_statement(first.begin);
        case Kind::underscore:
            return parse_discard(first);
        case Kind::kw_return:
            return parse_return(first);
        case Kind::kw_throw:
            return parse_throw(first);
        case Kind::kw_comptime: {
            const Parsed<ExprId> condition = parse_comptime_condition();
            if (!condition) {
                return stop();
            }
            return tree_.add(StmtNode{.span = range_from(first.begin),
                                      .data = ComptimeAssert{.condition = *condition}});
        }
        case Kind::l_brace:
            return parse_block();
        case Kind::kw_if:
            return parse_if();
        case Kind::kw_for:
            return parse_for();
        case Kind::minus:
        case Kind::bang:
        // A word that starts an item, left here by the loop of the block: it begins a line and
        // starts none, so it is a statement that is wrong and no operand is wanted at it.
        case Kind::kw_fn:
        case Kind::kw_pub:
        case Kind::kw_struct:
        case Kind::kw_enum:
        case Kind::kw_interface:
        case Kind::kw_impl:
        case Kind::kw_import:
        case Kind::kw_type:
        case Kind::at:
            return report(Problem::unexpected_token, first, "a statement");
        default:
            return parse_expression_statement(first);
    }
}

// binding_stmt = ( "let" | "var" ) IDENT [ ":" type ] "=" expr. At "let" or "var".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_binding(const Token& first) {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    const Parsed<std::optional<TypeId>> type = parse_annotation();
    if (!type || !expect(Kind::equal, "`=`")) {
        return stop();
    }
    const Parsed<ExprId> init = parse_expression(StructLiterals::allowed);
    if (!init) {
        return stop();
    }
    return tree_.add(StmtNode{
        .span = range_from(first.begin),
        .data = Binding{.kind = first.kind == Kind::kw_let ? BindingKind::let : BindingKind::var,
                        .name = token_range(*name),
                        .type = *type,
                        .init = *init}});
}

// The constant of a block: const_binding, as a statement. At "const".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_const_statement(std::uint32_t begin) {
    const Parsed<ConstParts> parts = parse_const_binding();
    if (!parts) {
        return stop();
    }
    return tree_.add(
        StmtNode{.span = range_from(begin),
                 .data = ConstStmt{.name = parts->name, .type = parts->type, .init = parts->init}});
}

// discard_stmt = "_" "=" expr. At "_".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_discard(const Token& first) {
    cursor_.advance();
    if (!expect(Kind::equal, "`=`")) {
        return stop();
    }
    const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
    if (!value) {
        return stop();
    }
    return tree_.add(StmtNode{.span = range_from(first.begin), .data = Discard{.expr = *value}});
}

// return_stmt = "return" [ expr ]. A bare return is followed by a line break or "}". At
// "return".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_return(const Token& first) {
    cursor_.advance();
    const Kind next = cursor_.peek().kind;
    std::optional<ExprId> value;
    if (next != Kind::nl && next != Kind::r_brace) {
        const Parsed<ExprId> expression = parse_expression(StructLiterals::allowed);
        if (!expression) {
            return stop();
        }
        value = *expression;
    }
    return tree_.add(StmtNode{.span = range_from(first.begin), .data = Return{.value = value}});
}

// throw_stmt = "throw" expr. At "throw".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_throw(const Token& first) {
    cursor_.advance();
    const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
    if (!value) {
        return stop();
    }
    return tree_.add(StmtNode{.span = range_from(first.begin), .data = Throw{.value = *value}});
}

// if_stmt = "if" expr block [ "else" ( if_stmt | block ) ]. At "if". The head is an expression
// in which a struct literal is forbidden. The "else" is on the line of the "}" before it: a
// line break after the block ends the statement, and the line of an "else" alone is rejected as
// a statement.
//
// A chain of "else if" is a loop, as a chain of operators is: the parts are gathered, and the
// If nodes are made from the last back, each holding the next as its else. The chain opens no
// level of nesting: the blocks do (a block in a block of the chain is nested, the next if of
// the chain is not).
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_if() {
    Gathered<IfPart> chain{scratch_ifs_};
    std::optional<StmtId> last_else;
    while (true) {
        const Parsed<IfPart> part = parse_if_part();
        if (!part) {
            return stop();
        }
        chain.push(*part);
        if (cursor_.peek().kind != Kind::kw_else) {
            break;
        }
        cursor_.advance();
        if (cursor_.peek().kind == Kind::kw_if) {
            continue;
        }
        const Parsed<StmtId> block = parse_else_block();
        if (!block) {
            return stop();
        }
        last_else = *block;
        break;
    }
    return make_if_chain(chain.elements(), last_else);
}

// The If nodes of a chain, made from the last part back, each holding the next as its else, and
// the first of them. The chain has at least one part.
StmtId Parser::make_if_chain(std::span<const IfPart> chain, std::optional<StmtId> last_else) {
    std::optional<StmtId> link = last_else;
    StmtId outer;
    for (const IfPart& part : std::views::reverse(chain)) {
        outer = tree_.add(StmtNode{.span = range_from(part.begin),
                                   .data = If{.condition = part.condition,
                                              .then_block = part.then_block,
                                              .else_branch = link}});
        link = outer;
    }
    return outer;
}

// "if" expr block. At "if".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<IfPart> Parser::parse_if_part() {
    const Token keyword = cursor_.advance();
    const Parsed<ExprId> condition = parse_expression(StructLiterals::forbidden);
    if (!condition) {
        return stop();
    }
    const Parsed<StmtId> block = parse_block();
    if (!block) {
        return stop();
    }
    return IfPart{.begin = keyword.begin, .condition = *condition, .then_block = *block};
}

// The block after "else" (an "else if" is read by the chain). At the token after "else".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_else_block() {
    const Token next = cursor_.peek();
    if (next.kind != Kind::l_brace) {
        return report(Problem::unexpected_token, next, "`if` or `{`");
    }
    return parse_block();
}

// for_stmt = "for" ( IDENT | "_" ) "in" expr ".." expr block. At "for". The two expressions are
// the head: a struct literal is forbidden in both.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_for() {
    const Parsed<ForHead> head = parse_for_head();
    if (!head) {
        return stop();
    }
    const Parsed<ExprId> from = parse_expression(StructLiterals::forbidden);
    if (!from || !consume(Kind::dot_dot, "`..`")) {
        return stop();
    }
    const Parsed<ExprId> to = parse_expression(StructLiterals::forbidden);
    if (!to) {
        return stop();
    }
    const Parsed<StmtId> body = parse_block();
    if (!body) {
        return stop();
    }
    return make_for(*head, *from, *to, *body);
}

Parsed<Parser::ForHead> Parser::parse_for_head() {
    const Token keyword = cursor_.advance();
    const Token binding = cursor_.peek();
    if (binding.kind != Kind::ident && binding.kind != Kind::underscore &&
        binding.kind != Kind::error) {
        return report(Problem::unexpected_token, binding, "a name or `_`");
    }
    cursor_.advance();
    if (!consume(Kind::kw_in, "`in`")) {
        return stop();
    }
    return ForHead{.begin = keyword.begin, .binding = binding};
}

StmtId Parser::make_for(const ForHead& head, ExprId from, ExprId to, StmtId body) {
    return tree_.add(StmtNode{.span = range_from(head.begin),
                              .data = For{.binding = token_range(head.binding),
                                          .wildcard = head.binding.kind == Kind::underscore,
                                          .from = from,
                                          .to = to,
                                          .body = body}});
}

// A statement that starts with an expression: an assignment, or an expression statement.
//
// The place of an assignment is a name, a member or an index. The operator is reported when
// the place is not one. An expression statement must be a call (with "?" or "catch" after it,
// or a match). The line break or "}" that ends the statement is checked first, so a statement
// that goes on past its expression (as "x := 1" or "a = b = c" does) is reported as the
// syntax error it is, and only a complete expression is classified as a call or not.
//
// A statement that holds a malformed token as an operand is not reported as a non-call or as an
// assignment to a non-place: the operand is unknown, and the lexer reported it. Its region is
// skipped with no diagnostic.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<StmtId> Parser::parse_expression_statement(const Token& first) {
    const std::uint64_t error_operands_before = error_operands_;
    const Parsed<ExprId> expression = parse_expression(StructLiterals::allowed);
    if (!expression) {
        return stop();
    }
    if (const std::optional<AssignOp> op = assign_op_of(cursor_.peek().kind)) {
        if (!take_assignment_operator(*expression, error_operands_before)) {
            return stop();
        }
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        return make_assignment(first.begin, *expression, *op, *value);
    }
    return end_expression_statement(first, *expression, error_operands_before);
}

// The assignment operator at the cursor, which the place before it must be a place for. False
// after the report (or the silent failure) of a place that is not one.
bool Parser::take_assignment_operator(ExprId place, std::uint64_t error_operands_before) {
    const Token op_token = cursor_.advance();
    if (is_place(place)) {
        return true;
    }
    static_cast<void>(error_operands_ != error_operands_before
                          ? fail_silently()
                          : report(Problem::not_a_place, op_token));
    return false;
}

StmtId Parser::make_assignment(std::uint32_t begin, ExprId place, AssignOp op, ExprId value) {
    return tree_.add(StmtNode{.span = range_from(begin),
                              .data = Assignment{.place = place, .op = op, .value = value}});
}

// The end of a statement that is an expression and no assignment: a line break or "}" must
// follow, and the expression must be a call.
Parsed<StmtId> Parser::end_expression_statement(const Token& first, ExprId expression,
                                                std::uint64_t error_operands_before) {
    const Token next = cursor_.peek();
    if (next.kind != Kind::nl && next.kind != Kind::r_brace) {
        return report(Problem::unexpected_token, next, "a line break or `}`");
    }
    if (!is_call_statement(expression)) {
        return error_operands_ != error_operands_before
                   ? fail_silently()
                   : report(Problem::expression_statement, first);
    }
    return tree_.add(
        StmtNode{.span = range_from(first.begin), .data = ExprStmt{.expr = expression}});
}

// A place is a name (a path), a member or an index. A slice (a subscript with a range) is no
// index.
bool Parser::is_place(ExprId expression) const noexcept {
    const ExprData& data = tree_.expr(expression).data;
    if (const auto* index = std::get_if<Index>(&data)) {
        return !index->subscript.is_range;
    }
    return std::holds_alternative<PathExpr>(data) || std::holds_alternative<Member>(data);
}

// Whether an expression is a call, a call followed by "?" or "catch", or a match. The "?" and
// the "catch" are peeled one at a time down to the call, in a loop, so a long chain takes no
// more stack than one link. A match stands alone only: the reference lists the forms of an
// expression statement, and a match followed by "?" or "catch" is not one.
bool Parser::is_call_statement(ExprId expression) const noexcept {
    if (std::holds_alternative<Match>(tree_.expr(expression).data)) {
        return true;
    }
    ExprId current = expression;
    while (true) {
        const ExprData& data = tree_.expr(current).data;
        if (std::holds_alternative<Call>(data)) {
            return true;
        }
        if (const auto* propagate = std::get_if<Propagate>(&data)) {
            current = propagate->operand;
        } else if (const auto* handled = std::get_if<CatchExpr>(&data)) {
            current = handled->lhs;
        } else {
            return false;
        }
    }
}

}  // namespace nex::detail
