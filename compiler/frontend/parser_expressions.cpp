// Expressions.

#include "frontend/detail/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace nex::detail {

namespace {

// The literal kind of a token that is a literal, or nothing.
[[nodiscard]] constexpr std::optional<LiteralKind> literal_kind(Kind kind) noexcept {
    switch (kind) {
        case Kind::int_lit:
            return LiteralKind::integer;
        case Kind::float_lit:
            return LiteralKind::floating;
        case Kind::string_lit:
            return LiteralKind::string;
        case Kind::kw_true:
            return LiteralKind::boolean_true;
        case Kind::kw_false:
            return LiteralKind::boolean_false;
        default:
            return std::nullopt;
    }
}

// The infix operator that a token is, or nothing.
[[nodiscard]] constexpr std::optional<Infix> infix_of(Kind kind) noexcept {
    switch (kind) {
        case Kind::star:
            return Infix{.level = Precedence::multiplicative, .op = BinaryOp::multiply};
        case Kind::slash:
            return Infix{.level = Precedence::multiplicative, .op = BinaryOp::divide};
        case Kind::percent:
            return Infix{.level = Precedence::multiplicative, .op = BinaryOp::remainder};
        case Kind::plus:
            return Infix{.level = Precedence::additive, .op = BinaryOp::add};
        case Kind::minus:
            return Infix{.level = Precedence::additive, .op = BinaryOp::subtract};
        case Kind::kw_catch:
            return Infix{.level = Precedence::fallback, .op = std::nullopt};
        case Kind::equal_equal:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::equal};
        case Kind::bang_equal:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::not_equal};
        case Kind::less:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::less};
        case Kind::less_equal:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::less_equal};
        case Kind::greater:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::greater};
        case Kind::greater_equal:
            return Infix{.level = Precedence::comparison, .op = BinaryOp::greater_equal};
        case Kind::amp_amp:
            return Infix{.level = Precedence::conjunction, .op = BinaryOp::logical_and};
        case Kind::pipe_pipe:
            return Infix{.level = Precedence::disjunction, .op = BinaryOp::logical_or};
        default:
            return std::nullopt;
    }
}

// The prefix operator that a token is, or nothing.
[[nodiscard]] constexpr std::optional<UnaryOp> prefix_of(Kind kind) noexcept {
    switch (kind) {
        case Kind::minus:
            return UnaryOp::negate;
        case Kind::bang:
            return UnaryOp::logical_not;
        default:
            return std::nullopt;
    }
}

// True for a token that continues an expression as a suffix of the one before it.
[[nodiscard]] constexpr bool starts_suffix(Kind kind) noexcept {
    return kind == Kind::l_paren || kind == Kind::l_bracket || kind == Kind::dot ||
           kind == Kind::question;
}

}  // namespace

// ----- Expressions -----
//
// expr = or_expr, and the levels of the reference: the postfix suffixes, the prefix operators,
// and the binary operators from "*" down to "||" (see Precedence). The cycle of calls that an
// expression can make is
//   parse_expression > parse_binary > parse_unary > parse_postfix > parse_primary or a suffix
//   > parse_expression
// and every function of it carries the suppression. The guards are in parse_expression (one
// level for each nested expression: a parenthesis, an argument, a subscript bound, an element)
// and in parse_unary (one level for each prefix operator). A chain of binary operators, of
// suffixes or of catches is a loop and takes none.

// One expression, and a level of nesting: the guard of DepthSite::expression is here.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_expression(StructLiterals literals) {
    const DepthGuard guard{depth_, DepthSite::expression};
    if (guard.too_deep()) {
        return report_too_deep();
    }
    return parse_binary(literals);
}

// The binary operators, from "*" down to "||", with catch between the sums and the comparisons.
// An operator waits on the stack until the operator after its right operand binds no tighter,
// so a level is left associative, and a comparison that meets a comparison is the syntax error
// of the reference ("a < b < c"). The right operand of catch is a sum, as a catch binds looser
// than "+".
//
// A catch whose handler is a block is complete when the block ends, and the loop closes it at
// once: what may follow is another catch, a comparison, "&&", "||" or the end, and a "+", "-",
// "*", "/" or "%" is a syntax error, as the reference says (`x catch { f() } + 1` is written
// `(x catch { f() }) + 1`). A "." or "(" after the block is not taken here: nothing continues
// the expression, and the construct that holds it rejects the token.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_binary(StructLiterals literals) {
    PendingOperators pending;
    const Parsed<ExprId> first = parse_unary(literals);
    if (!first) {
        return stop();
    }
    ExprId operand = *first;
    bool closed_by_block = false;
    while (true) {
        switch (binary_step(pending, operand, closed_by_block)) {
            case BinaryStep::finished:
                return operand;
            case BinaryStep::failed:
                return stop();
            case BinaryStep::catch_waits: {
                const Parsed<std::optional<ExprId>> closed =
                    parse_catch_head(pending.entries.at(pending.size));
                if (!closed) {
                    return stop();
                }
                if (closed->has_value()) {
                    operand = **closed;
                    closed_by_block = true;
                    continue;
                }
                break;
            }
            case BinaryStep::operator_waits:
                break;
        }
        ++pending.size;
        const Parsed<ExprId> next = parse_unary(literals);
        if (!next) {
            return stop();
        }
        operand = *next;
        closed_by_block = false;
    }
}

// The part of a turn of the loop of parse_binary that reads no operand, so that its frame is
// gone when the operand is parsed. At the token after an operand: the end of the expression
// (the waiting operators are built, the result is the operand), an error, or an infix operator.
// The operator has the operands that bind at least as tight built, is consumed, and waits in
// the first free place of the stack, which parse_binary then takes in (operator_waits) or hands
// to parse_catch_head first (catch_waits, a catch, whose block handler may complete it).
Parser::BinaryStep Parser::binary_step(PendingOperators& pending, ExprId& operand,
                                       bool closed_by_block) {
    const Token token = cursor_.peek();
    const std::optional<Infix> infix = infix_of(token.kind);
    if (!infix) {
        operand = reduce_all(pending, operand);
        return BinaryStep::finished;
    }
    if (closed_by_block && infix->level > Precedence::fallback) {
        static_cast<void>(report(Problem::unexpected_token, token,
                                 "`catch`, a comparison, `&&`, `||` or the end of the expression"));
        return BinaryStep::failed;
    }
    const Parsed<ExprId> reduced = reduce_for(pending, operand, *infix, token);
    if (!reduced) {
        return BinaryStep::failed;
    }
    operand = *reduced;
    cursor_.advance();
    pending.entries.at(pending.size) =
        Pending{.lhs = operand, .infix = *infix, .capture = std::nullopt};
    return infix->op ? BinaryStep::operator_waits : BinaryStep::catch_waits;
}

// The node of an operator and its two operands. The span runs from the first token of the left
// operand to the last of the right one.
ExprId Parser::combine(const Pending& waiting, ExprId rhs) {
    const LocalSpan span{.begin = tree_.expr(waiting.lhs).span.begin,
                         .end = tree_.expr(rhs).span.end};
    if (waiting.infix.op) {
        return tree_.add(ExprNode{
            .span = span, .data = Binary{.op = *waiting.infix.op, .lhs = waiting.lhs, .rhs = rhs}});
    }
    return tree_.add(ExprNode{
        .span = span,
        .data = CatchExpr{.lhs = waiting.lhs, .capture = waiting.capture, .handler = rhs}});
}

// Builds the nodes of the waiting operators that bind at least as tight as the operator at the
// token, and returns the operand that results. A comparison that meets a waiting comparison is
// reported at the token: comparisons do not chain.
Parsed<ExprId> Parser::reduce_for(PendingOperators& pending, ExprId operand, const Infix& next,
                                  const Token& token) {
    while (pending.size > 0 && pending.entries.at(pending.size - 1).infix.level >= next.level) {
        const Pending& top = pending.entries.at(pending.size - 1);
        if (next.level == Precedence::comparison && top.infix.level == Precedence::comparison) {
            return report(Problem::unexpected_token, token,
                          "`&&`, `||` or the end of the expression");
        }
        --pending.size;
        operand = combine(top, operand);
    }
    return operand;
}

// Builds the nodes of every waiting operator, at the end of the expression.
ExprId Parser::reduce_all(PendingOperators& pending, ExprId operand) {
    while (pending.size > 0) {
        --pending.size;
        operand = combine(pending.entries.at(pending.size), operand);
    }
    return operand;
}

// catch_capture = "|" IDENT "|", after the catch, or nothing.
Parsed<std::optional<LocalSpan>> Parser::parse_catch_capture() {
    if (cursor_.peek().kind != Kind::pipe) {
        return std::optional<LocalSpan>{};
    }
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name || !expect(Kind::pipe, "`|`")) {
        return stop();
    }
    return std::optional<LocalSpan>{token_range(*name)};
}

// What follows the "catch" keyword up to its handler: the capture, and a block handler. The
// waiting catch gets its capture. A "{" after the catch, or after the "|" that closes the
// capture, is the fallback block and never a struct literal, so the block is parsed here and
// the finished catch is returned. Another token is the start of an expression handler: nothing
// is returned, and the caller reads the operand.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<std::optional<ExprId>> Parser::parse_catch_head(Pending& waiting) {
    const Parsed<std::optional<LocalSpan>> capture = parse_catch_capture();
    if (!capture) {
        return stop();
    }
    waiting.capture = *capture;
    if (cursor_.peek().kind != Kind::l_brace) {
        return std::optional<ExprId>{};
    }
    const Parsed<ExprId> handler = parse_block_expression();
    if (!handler) {
        return stop();
    }
    return std::optional<ExprId>{combine(waiting, *handler)};
}

// A block where an expression is expected, as the handler of a catch and the body of a match
// arm are: the BlockExpr holds the block and has its span. At "{".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_block_expression() {
    const Parsed<StmtId> block = parse_block();
    if (!block) {
        return stop();
    }
    return tree_.add(ExprNode{.span = tree_.stmt(*block).span, .data = BlockExpr{.block = *block}});
}

// unary_expr = ( "-" | "!" ) unary_expr | postfix_expr. The operand of a prefix operator is a
// level of nesting, so the guard of DepthSite::prefix is taken after the operator is seen.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_unary(StructLiterals literals) {
    const Token first = cursor_.peek();
    const std::optional<UnaryOp> op = prefix_of(first.kind);
    if (!op) {
        return parse_postfix(literals);
    }
    const DepthGuard guard{depth_, DepthSite::prefix};
    if (guard.too_deep()) {
        return report_too_deep(first);
    }
    cursor_.advance();
    const Parsed<ExprId> operand = parse_unary(literals);
    if (!operand) {
        return stop();
    }
    return make_unary(first.begin, *op, *operand);
}

// The node of a prefix operator and its operand.
ExprId Parser::make_unary(std::uint32_t begin, UnaryOp op, ExprId operand) {
    return tree_.add(
        ExprNode{.span = range_from(begin), .data = Unary{.op = op, .operand = operand}});
}

// postfix_expr = primary { suffix }. A loop: each suffix wraps what came before.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_postfix(StructLiterals literals) {
    const Parsed<ExprId> primary = parse_primary(literals);
    if (!primary) {
        return stop();
    }
    ExprId current = *primary;
    const std::uint32_t begin = tree_.expr(current).span.begin;
    while (starts_suffix(cursor_.peek().kind)) {
        const Parsed<ExprId> next = parse_suffix(begin, current);
        if (!next) {
            return stop();
        }
        current = *next;
    }
    return current;
}

// One suffix of the expression that begins at begin and has been parsed as base: a call, an
// index, a member or "?". At a token that starts_suffix.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_suffix(std::uint32_t begin, ExprId base) {
    switch (cursor_.peek().kind) {
        case Kind::l_paren:
            return parse_call(begin, base);
        case Kind::l_bracket:
            return parse_index(begin, base);
        case Kind::dot:
            return parse_member(begin, base);
        default:
            // "?", the one suffix left.
            cursor_.advance();
            return tree_.add(
                ExprNode{.span = range_from(begin), .data = Propagate{.operand = base}});
    }
}

// "(" [ expr { "," expr } [ "," ] ] ")". At "(".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_call(std::uint32_t begin, ExprId callee) {
    cursor_.advance();
    Gathered<ExprId> arguments{scratch_exprs_};
    while (cursor_.peek().kind != Kind::r_paren) {
        const Parsed<ExprId> argument = parse_expression(StructLiterals::allowed);
        if (!argument) {
            return stop();
        }
        arguments.push(*argument);
        if (!take_comma()) {
            break;
        }
    }
    return finish_call(begin, callee, arguments.elements());
}

// The ")" of a call and its node, which holds the arguments gathered.
Parsed<ExprId> Parser::finish_call(std::uint32_t begin, ExprId callee,
                                   std::span<const ExprId> arguments) {
    if (!expect(Kind::r_paren, "`,` or `)`")) {
        return stop();
    }
    return tree_.add(
        ExprNode{.span = range_from(begin),
                 .data = Call{.callee = callee, .args = tree_.add_list<CallArgKind>(arguments)}});
}

// "[" subscript "]". At "[".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_index(std::uint32_t begin, ExprId base) {
    cursor_.advance();
    const Parsed<Subscript> subscript = parse_subscript();
    if (!subscript || !expect(Kind::r_bracket, "`]`")) {
        return stop();
    }
    return tree_.add(
        ExprNode{.span = range_from(begin), .data = Index{.base = base, .subscript = *subscript}});
}

// subscript = [ bound ] ".." [ bound ] | bound. A second ".." is left for the "]" to reject.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<Subscript> Parser::parse_subscript() {
    Subscript subscript;
    if (cursor_.peek().kind != Kind::dot_dot) {
        const Parsed<SubscriptBound> lower = parse_bound();
        if (!lower) {
            return stop();
        }
        subscript.lower = lower->value;
        subscript.lower_from_end = lower->from_end;
    }
    if (cursor_.peek().kind != Kind::dot_dot) {
        return subscript;
    }
    cursor_.advance();
    subscript.is_range = true;
    if (cursor_.peek().kind != Kind::r_bracket) {
        const Parsed<SubscriptBound> upper = parse_bound();
        if (!upper) {
            return stop();
        }
        subscript.upper = upper->value;
        subscript.upper_from_end = upper->from_end;
    }
    return subscript;
}

// bound = [ "^" ] expr
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<SubscriptBound> Parser::parse_bound() {
    const bool from_end = cursor_.peek().kind == Kind::caret;
    if (from_end) {
        cursor_.advance();
    }
    const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
    if (!value) {
        return stop();
    }
    return SubscriptBound{.value = *value, .from_end = from_end};
}

// "." IDENT after an expression. At ".".
Parsed<ExprId> Parser::parse_member(std::uint32_t begin, ExprId base) {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    return tree_.add(ExprNode{.span = range_from(begin),
                              .data = Member{.base = base, .name = token_range(*name)}});
}

// primary = literal | "self" | "." IDENT | struct_literal | path | "(" expr ")" | array_literal
//         | match_expr
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_primary(StructLiterals literals) {
    const Token first = cursor_.peek();
    if (test_item_here()) {
        return report(Problem::unexpected_token, first, kExpectedExpression);
    }
    switch (first.kind) {
        case Kind::dot:
            return parse_context_case();
        case Kind::ident:
            return parse_path_or_struct_literal(literals);
        case Kind::l_paren:
            return parse_paren();
        case Kind::l_bracket:
            return parse_array_literal();
        case Kind::kw_match:
            return parse_match();
        default:
            return parse_leaf_primary(first);
    }
}

// The primary expressions that hold no other expression: a literal, "self", a malformed token
// (one operand, which the lexer reported) and a token that starts none.
Parsed<ExprId> Parser::parse_leaf_primary(const Token& first) {
    if (const std::optional<LiteralKind> kind = literal_kind(first.kind)) {
        cursor_.advance();
        return tree_.add(ExprNode{.span = token_range(first), .data = Literal{.kind = *kind}});
    }
    switch (first.kind) {
        case Kind::kw_self:
            cursor_.advance();
            return tree_.add(ExprNode{.span = token_range(first), .data = SelfExpr{}});
        case Kind::error:
            // A malformed token stands for one operand, and the lexer reported it.
            cursor_.advance();
            ++error_operands_;
            return tree_.add(ExprNode{.span = token_range(first), .data = ErrorExpr{}});
        default:
            return report(Problem::unexpected_token, first, kExpectedExpression);
    }
}

// "." IDENT as a primary. At ".".
Parsed<ExprId> Parser::parse_context_case() {
    const Token dot = cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    return tree_.add(
        ExprNode{.span = range_from(dot.begin), .data = ContextCase{.name = token_range(*name)}});
}

// A path, which is a struct literal when "{" follows it where a struct literal may be. At the
// first name.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_path_or_struct_literal(StructLiterals literals) {
    const Token first = cursor_.peek();
    const Parsed<Path> path = parse_path(PathEnd::whole);
    if (!path) {
        return stop();
    }
    if (literals == StructLiterals::allowed && cursor_.peek().kind == Kind::l_brace) {
        return parse_struct_literal(first.begin, *path);
    }
    return make_path_expr(first.begin, *path);
}

ExprId Parser::make_path_expr(std::uint32_t begin, const Path& path) {
    return tree_.add(ExprNode{.span = range_from(begin), .data = PathExpr{.path = path}});
}

// struct_literal = path "{" [ field_init { list_sep field_init } [ list_sep ] ] "}", after the
// path. list_sep is a comma or a line break. At "{".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_struct_literal(std::uint32_t begin, const Path& path) {
    cursor_.advance();
    const BodyScope scope{body_, brace_body()};
    Gathered<FieldInit> fields{scratch_fields_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (ends_body_at_start()) {
            return report_unclosed_body();
        }
        const Parsed<Token> name = parse_field_label();
        if (!name) {
            return stop();
        }
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        fields.push(FieldInit{.name = token_span(*name), .value = *value});
        if (!take_list_separator()) {
            break;
        }
    }
    return finish_struct_literal(begin, path, fields.elements());
}

// IDENT ":", the label of a field. Out of the recursion (see "Stack frames").
Parsed<Token> Parser::parse_field_label() {
    const Parsed<Token> name = expect_name();
    if (!name || !expect(Kind::colon, "`:`")) {
        return stop();
    }
    return name;
}

// The "}" of a struct literal and its node, which holds the fields gathered.
Parsed<ExprId> Parser::finish_struct_literal(std::uint32_t begin, const Path& path,
                                             std::span<const FieldInit> fields) {
    if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
        return stop();
    }
    return tree_.add(ExprNode{
        .span = range_from(begin),
        .data = StructLiteral{.path = path, .fields = tree_.add_list<FieldInitKind>(fields)}});
}

// "(" expr ")". At "(". What is inside is an expression of its own: a struct literal is allowed
// again there, whatever the outside was.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_paren() {
    const std::uint32_t begin = cursor_.advance().begin;
    const Parsed<ExprId> inner = parse_expression(StructLiterals::allowed);
    if (!inner || !consume(Kind::r_paren, "`)`")) {
        return stop();
    }
    return make_paren(begin, *inner);
}

ExprId Parser::make_paren(std::uint32_t begin, ExprId inner) {
    return tree_.add(ExprNode{.span = range_from(begin), .data = Paren{.inner = inner}});
}

// array_literal = "[" [ element { "," element } [ "," ] ] "]", element = expr | ".." expr. At
// "[".
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
Parsed<ExprId> Parser::parse_array_literal() {
    const std::uint32_t begin = cursor_.advance().begin;
    Gathered<ArrayElement> elements{scratch_elements_};
    while (cursor_.peek().kind != Kind::r_bracket) {
        const bool spread = take_spread();
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        elements.push(ArrayElement{.value = *value, .spread = spread});
        if (!take_comma()) {
            break;
        }
    }
    return finish_array_literal(begin, elements.elements());
}

// The ".." before an element, which spreads it: whether there was one.
bool Parser::take_spread() {
    const bool spread = cursor_.peek().kind == Kind::dot_dot;
    if (spread) {
        cursor_.advance();
    }
    return spread;
}

// A comma that separates the elements of a list: whether there was one.
bool Parser::take_comma() {
    if (cursor_.peek().kind != Kind::comma) {
        return false;
    }
    cursor_.advance();
    return true;
}

// The "]" of an array literal and its node, which holds the elements gathered.
Parsed<ExprId> Parser::finish_array_literal(std::uint32_t begin,
                                            std::span<const ArrayElement> elements) {
    if (!expect(Kind::r_bracket, "`,` or `]`")) {
        return stop();
    }
    return tree_.add(
        ExprNode{.span = range_from(begin),
                 .data = ArrayLiteral{.elements = tree_.add_list<ArrayElementKind>(elements)}});
}

}  // namespace nex::detail
