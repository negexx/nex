// Shared by the expression tests (slice 3, step 5): a parse of `const c = <expression>` and the
// canonical text of an expression tree, an s-expression that the tests compare.
//
// The text of an expression is the same for a tree that the parser made and for the tree that the
// precedence oracle generated, so the format is fixed here:
//   Literal             its spelling                   PathExpr   its segments joined by "."
//   SelfExpr            self                           ContextCase  "." and the name
//   Paren               (paren X), or X when the parentheses are left out
//   Unary               (neg X) or (not X)             Binary     (OP L R) with the operator's text
//   Call                (call F A ...)                 Member     (. X name)
//   Propagate           (? X)                          Catch      (catch L H), (catch L |e| H)
//   Index               (index X [L..U]): L and U are the bounds, ^ before a bound counts it from
//                       the end, and ".." is there for a range only
//   ArrayLiteral        (array E ...), a spread element is written ..E
//   StructLiteral       (struct path (name V) ...)
//   Match               (match S (arm P B) ...), a block body is written (block N) for its N
//                       statements
//   patterns            _ for a wildcard, the name for a binding, and for a case (case .a P ...)
//                       or (case a.b P ...), with () for empty parentheses
// The walk keeps an explicit stack, so a deep tree is no deeper for it.
#pragma once

#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"

#include <cstddef>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex_test {

// The expression of `const c = <expression>`: the parse of the whole file and the initializer.
struct ParsedExpression {
    Parsed parsed;
    nex::ExprId root;
};

// What the file says before the expression, so that the expression starts at this offset.
inline constexpr std::string_view kConstPrefix = "const c = ";

// Parses `const c = <expression>` through parse_checked. The caller checks the diagnostics; the
// root is the initializer when the one item is a constant, and the first expression otherwise.
[[nodiscard]] inline ParsedExpression parse_expression_text(std::string_view expression) {
    Parsed parsed = parse_checked(std::string{kConstPrefix} + std::string{expression});
    nex::ExprId root{};
    const nex::SyntaxTree& tree = parsed.result.tree;
    if (!tree.items().empty()) {
        if (const auto* constant = std::get_if<nex::ConstDecl>(&tree.decl(tree.items()[0]).data)) {
            root = constant->init;
        }
    }
    return ParsedExpression{.parsed = std::move(parsed), .root = root};
}

// One piece of the text that is still to be written: an expression, a pattern, or text.
using Piece = std::variant<nex::ExprId, nex::PatternId, std::string>;

[[nodiscard]] constexpr std::string_view binary_symbol(nex::BinaryOp op) noexcept {
    switch (op) {
        case nex::BinaryOp::multiply:
            return "*";
        case nex::BinaryOp::divide:
            return "/";
        case nex::BinaryOp::remainder:
            return "%";
        case nex::BinaryOp::add:
            return "+";
        case nex::BinaryOp::subtract:
            return "-";
        case nex::BinaryOp::equal:
            return "==";
        case nex::BinaryOp::not_equal:
            return "!=";
        case nex::BinaryOp::less:
            return "<";
        case nex::BinaryOp::less_equal:
            return "<=";
        case nex::BinaryOp::greater:
            return ">";
        case nex::BinaryOp::greater_equal:
            return ">=";
        case nex::BinaryOp::logical_and:
            return "&&";
        case nex::BinaryOp::logical_or:
            return "||";
    }
    std::unreachable();
}

// Writes the canonical text of an expression tree.
class ExpressionText {
public:
    ExpressionText(const nex::SyntaxTree& tree, std::string_view text, bool keep_parens)
        : tree_{tree}, text_{text}, keep_parens_{keep_parens} {}

    [[nodiscard]] std::string write(nex::ExprId root) {
        std::vector<Piece> stack;
        stack.emplace_back(root);
        std::string out;
        while (!stack.empty()) {
            const Piece piece = std::move(stack.back());
            stack.pop_back();
            if (const auto* words = std::get_if<std::string>(&piece)) {
                out += *words;
                continue;
            }
            std::vector<Piece> pieces;
            if (const auto* pattern = std::get_if<nex::PatternId>(&piece)) {
                const nex::PatternNode& node = tree_.get().pattern(*pattern);
                std::visit([this, &pieces,
                            &node](const auto& data) { this->pieces_of(data, node.span, pieces); },
                           node.data);
            } else {
                const nex::ExprNode& node = tree_.get().expr(std::get<nex::ExprId>(piece));
                std::visit([this, &pieces,
                            &node](const auto& data) { this->pieces_of(data, node.span, pieces); },
                           node.data);
            }
            // The first piece is written first, so it goes on the stack last.
            for (std::size_t index = pieces.size(); index > 0; --index) {
                stack.push_back(std::move(pieces[index - 1]));
            }
        }
        return out;
    }

private:
    [[nodiscard]] std::string spelled(nex::Span span) const {
        return std::string{text_.substr(span.begin, span.end - span.begin)};
    }

    [[nodiscard]] std::string spelled(nex::LocalSpan span) const {
        return spelled(tree_.get().span(span));
    }

    [[nodiscard]] std::string path_text(const nex::Path& path) const {
        std::string joined;
        for (const nex::Span segment : tree_.get().list(path.segments)) {
            joined += joined.empty() ? "" : ".";
            joined += spelled(segment);
        }
        return joined;
    }

    // Every pieces_of appends to `out`, the list that the walk builds for its caller: a sink, which
    // the Values row of the contract allows (the walk adds to it at each level of the tree).
    void pieces_of(const nex::Literal& /*literal*/, nex::LocalSpan span,
                   std::vector<Piece>& out) const {
        out.emplace_back(spelled(span));
    }

    void pieces_of(const nex::PathExpr& path, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back(path_text(path.path));
    }

    static void pieces_of(const nex::ErrorExpr& /*error_expr*/, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("(error)");
    }

    static void pieces_of(const nex::SelfExpr& /*self_expr*/, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("self");
    }

    void pieces_of(const nex::ContextCase& context_case, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("." + spelled(context_case.name));
    }

    void pieces_of(const nex::Paren& paren, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        if (!keep_parens_) {
            out.emplace_back(paren.inner);
            return;
        }
        out.emplace_back("(paren ");
        out.emplace_back(paren.inner);
        out.emplace_back(")");
    }

    static void pieces_of(const nex::Unary& unary, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back(unary.op == nex::UnaryOp::negate ? "(neg " : "(not ");
        out.emplace_back(unary.operand);
        out.emplace_back(")");
    }

    static void pieces_of(const nex::Binary& binary, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("(" + std::string{binary_symbol(binary.op)} + " ");
        out.emplace_back(binary.lhs);
        out.emplace_back(" ");
        out.emplace_back(binary.rhs);
        out.emplace_back(")");
    }

    void pieces_of(const nex::Call& call, nex::LocalSpan /*span*/, std::vector<Piece>& out) const {
        out.emplace_back("(call ");
        out.emplace_back(call.callee);
        for (const nex::CallArg argument : tree_.get().list(call.args)) {
            const nex::ArgMarker marker = argument.marker();
            if (marker == nex::ArgMarker::edit) {
                out.emplace_back(" (edit ");
            } else if (marker == nex::ArgMarker::take) {
                out.emplace_back(" (take ");
            } else {
                out.emplace_back(" ");
            }
            out.emplace_back(argument.value());
            if (marker != nex::ArgMarker::none) {
                out.emplace_back(")");
            }
        }
        out.emplace_back(")");
    }

    static void pieces_of(const nex::Index& index, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        const nex::Subscript& subscript = index.subscript;
        out.emplace_back("(index ");
        out.emplace_back(index.base);
        out.emplace_back(" [");
        if (subscript.lower.has_value()) {
            out.emplace_back(subscript.lower_from_end ? "^" : "");
            out.emplace_back(*subscript.lower);
        }
        if (subscript.is_range) {
            out.emplace_back("..");
        }
        if (subscript.upper.has_value()) {
            out.emplace_back(subscript.upper_from_end ? "^" : "");
            out.emplace_back(*subscript.upper);
        }
        out.emplace_back("])");
    }

    void pieces_of(const nex::Member& member, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(. ");
        out.emplace_back(member.base);
        out.emplace_back(" " + spelled(member.name) + ")");
    }

    static void pieces_of(const nex::Propagate& propagate, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("(? ");
        out.emplace_back(propagate.operand);
        out.emplace_back(")");
    }

    void pieces_of(const nex::ArrayLiteral& array, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(array");
        for (const nex::ArrayElement element : tree_.get().list(array.elements)) {
            out.emplace_back(element.spread ? " .." : " ");
            out.emplace_back(element.value);
        }
        out.emplace_back(")");
    }

    void pieces_of(const nex::StructLiteral& literal, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(struct " + path_text(literal.path));
        for (const nex::FieldInit field : tree_.get().list(literal.fields)) {
            out.emplace_back(" (" + spelled(field.name) + " ");
            out.emplace_back(field.value);
            out.emplace_back(")");
        }
        out.emplace_back(")");
    }

    void pieces_of(const nex::CatchExpr& catch_expr, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(catch ");
        out.emplace_back(catch_expr.lhs);
        if (catch_expr.capture.has_value()) {
            out.emplace_back(" |" + spelled(*catch_expr.capture) + "|");
        }
        out.emplace_back(" ");
        out.emplace_back(catch_expr.handler);
        out.emplace_back(")");
    }

    void pieces_of(const nex::Match& match, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(match ");
        out.emplace_back(match.scrutinee);
        for (const nex::Arm arm : tree_.get().list(match.arms)) {
            out.emplace_back(" (arm ");
            out.emplace_back(arm.pattern);
            out.emplace_back(" ");
            out.emplace_back(arm.body);
            out.emplace_back(")");
        }
        out.emplace_back(")");
    }

    // A block as an expression: the number of its statements.
    void pieces_of(const nex::BlockExpr& block_expr, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        const auto* block = std::get_if<nex::BlockStmt>(&tree_.get().stmt(block_expr.block).data);
        const std::size_t count =
            block != nullptr ? tree_.get().list(block->statements).size() : 0U;
        out.emplace_back(std::format("(block {})", count));
    }

    static void pieces_of(const nex::ErrorPattern& /*error_pattern*/, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("(error)");
    }

    static void pieces_of(const nex::WildcardPattern& /*wildcard_pattern*/, nex::LocalSpan /*span*/,
                          std::vector<Piece>& out) {
        out.emplace_back("_");
    }

    void pieces_of(const nex::BindingPattern& binding, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back(spelled(binding.name));
    }

    void pieces_of(const nex::CasePattern& pattern, nex::LocalSpan /*span*/,
                   std::vector<Piece>& out) const {
        out.emplace_back("(case " + std::string{pattern.leading_dot ? "." : ""} +
                         path_text(pattern.path));
        for (const nex::PatternId payload : tree_.get().list(pattern.payload)) {
            out.emplace_back(" ");
            out.emplace_back(payload);
        }
        out.emplace_back(pattern.has_payload && pattern.payload.count == 0 ? " ())" : ")");
    }

    std::reference_wrapper<const nex::SyntaxTree> tree_;
    std::string_view text_;
    bool keep_parens_;
};

}  // namespace nex_test
