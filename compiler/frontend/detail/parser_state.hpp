// What the parser's files share besides the class: the failure of a parsing function, the
// operators that wait for an operand, the cursor over the tokens and the two scopes that the
// parser holds while it reads a list or a body. Part of the parser: include
// frontend/detail/parser.hpp.
#pragma once

#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nex::detail {
// Private to the one translation unit, parser.cpp: with external linkage the parser is slower.
// NOLINTNEXTLINE(misc-anonymous-namespace-in-header): included by parser.cpp alone
namespace {

using Kind = TokenKind;

// A syntax error has been found (and reported, unless it is at a malformed token), and the parse
// unwinds to the item loop or to the statement loop of a block, which recovers. It holds nothing:
// the diagnostic is already in the list, and Parser::failure_ says how the failure ends.
struct Stop {};

// What the grammar wants where an operand starts: an expression, a type or a pattern. These are the
// places where a token that ends the open body (parser_recovery.hpp) ends it, as it does at the
// start of a statement or a member: no operand starts with a keyword of an item. Where a name or
// another token is wanted (`let fn = 3`), such a keyword is a mistake in its statement instead.
inline constexpr std::string_view kExpectedExpression = "an expression";
inline constexpr std::string_view kExpectedType = "a type";
inline constexpr std::string_view kExpectedPattern = "a pattern";

[[nodiscard]] constexpr bool is_operand_text(std::string_view expected) noexcept {
    return expected == kExpectedExpression || expected == kExpectedType ||
           expected == kExpectedPattern;
}

// How a failure ends. A skip failure is recovered by skipping tokens to the next item or statement
// boundary (parser_recovery.hpp). A failure at the end of the file, or at a token that cannot
// belong to the body that is open and starts an item, ends the body where it is: nothing is
// skipped. It passes every statement loop and ends the item that holds the body (the unclosed body
// rule). Such a token ends the body where an operand is wanted, and at the start of a line where
// it has the shape of an item: a word there that starts no item is a name that is wrong.
enum class FailureKind : std::uint8_t { skip, end_of_body };

// What the parser is directly inside, for the unclosed body rule: the tokens that end a body depend
// on it (parser_recovery.hpp). A block is a function body wherever it is. A module brace is the
// `{` of an import list, or of a struct literal or a match that is not inside a block or a type
// body (that of a constant): the tokens of a function body end it when it is not closed, and so
// does `const` or `comptime` at the start of a line.
enum class Body : std::uint8_t { none, type_body, function_body, module_brace };

// The result of a parsing function: what it parsed, or that an error was reported.
template <typename T> using Parsed = std::expected<T, Stop>;

[[nodiscard]] constexpr std::unexpected<Stop> stop() noexcept {
    return std::unexpected<Stop>{Stop{}};
}

// What kind of problem report describes. Each has one code.
enum class Problem {
    unexpected_token,
    not_a_place,
    nesting_too_deep,
    expression_statement,
    too_many_expressions
};

// Where a path ends. An import path stops before a "." that is followed by "{", which opens the
// import list. Every other path takes every ".name" it can.
enum class PathEnd { whole, before_import_list };

// Whether "path {" may be a struct literal where an expression starts. It may not directly in the
// head of an if, a for or a match, where the "{" opens the body (reference, head restriction).
// Every bracket that is nested in a head allows it again, and so does everywhere that is not a
// head.
enum class StructLiterals { allowed, forbidden };

// How tightly a binary operator binds, loosest first (the reference's table numbers its levels the
// other way round). catch sits between the comparisons and the sums.
enum class Precedence : std::uint8_t {
    disjunction,
    conjunction,
    comparison,
    fallback,
    additive,
    multiplicative,
};

// The number of levels, which is how many operators can wait for an operand at one time: the
// levels of the waiting ones are strictly increasing.
inline constexpr std::size_t kPrecedenceLevels = 6;
static_assert(kPrecedenceLevels == static_cast<std::size_t>(Precedence::multiplicative) + 1U,
              "one pending operator for each level of Precedence, the tightest one included");

// An infix token: its level, and its operator. No operator is a catch.
struct Infix {
    Precedence level{};
    std::optional<BinaryOp> op;
};

// An operator that has its left operand and waits for its right one.
struct Pending {
    ExprId lhs;
    Infix infix;
    std::optional<LocalSpan> capture;
};

// The waiting operators of one binary expression, loosest first. Binary operators are parsed with
// this stack in a loop and not by recursion, so a chain of any length (a + a + ...) takes the same
// stack as one operator, and the stack never holds more than one operator for each level.
struct PendingOperators {
    std::array<Pending, kPrecedenceLevels> entries{};
    std::size_t size = 0;
};

// A bound of a subscript: an expression, and whether "^" counts it from the end.
struct SubscriptBound {
    ExprId value;
    bool from_end{};
};

// The tokens of one file and a position in them. Every look at a token goes through peek, advance
// or split_greater_equal, and each counts one step, so the count is the parser's work.
//
// A >= that closes a type argument list is split: split_greater_equal consumes its > and leaves an
// = that begins one byte later. The tokens are never changed: the cursor keeps only the fact that
// the current one is split.
class Cursor {
public:
    explicit Cursor(std::span<const Token> tokens) noexcept : tokens_{tokens} {}

    // The token that many places after the current one. The last token, the eof, stands for every
    // place past the end.
    [[nodiscard]] Token peek(std::size_t ahead = 0) noexcept {
        ++steps_;
        if (ahead == 0) {
            return current();
        }
        return tokens_[std::min(index_ + ahead, tokens_.size() - 1)];
    }

    // Consumes the current token and returns it. At the eof it consumes nothing and returns the
    // eof.
    Token advance() noexcept {
        ++steps_;
        const Token token = current();
        if (index_ + 1 < tokens_.size()) {
            ++index_;
            last_end_ = token.end;
        }
        split_ = false;
        return token;
    }

    // Consumes the > of the current token, which must be a >=, and returns that > as a token. The
    // current token is then the =.
    Token split_greater_equal() noexcept {
        ++steps_;
        const Token whole = tokens_[index_];
        split_ = true;
        last_end_ = whole.begin + 1;
        return Token{.kind = Kind::greater, .begin = whole.begin, .end = whole.begin + 1};
    }

    // The end of the last token that advance or split_greater_equal consumed.
    [[nodiscard]] constexpr std::uint32_t last_end() const noexcept { return last_end_; }

    // The index of the current token. A split token is still at its own index.
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

    // The index of the eof token.
    [[nodiscard]] std::size_t eof_index() const noexcept { return tokens_.size() - 1; }

    // A token by index, whole: it does not look at a split. Not a step: it is not a parse decision.
    [[nodiscard]] Token token_at(std::size_t index) const noexcept { return tokens_[index]; }

    // Every token, for the scan of a recovery region.
    [[nodiscard]] std::span<const Token> tokens() const noexcept { return tokens_; }

    // Skips to the token at index, which is not before the current one (a recovery region): every
    // token passed counts one step, as an advance does. Where the cursor is already, nothing moves
    // and a split stays. Otherwise the end of the last token consumed is that of the token before
    // index, and the cursor is not split.
    void skip_to(std::size_t index) noexcept {
        if (index <= index_) {
            return;
        }
        steps_ += index - index_;
        last_end_ = tokens_[index - 1].end;
        index_ = index;
        split_ = false;
    }

    // Adds steps that were taken outside the cursor: the looks of a recovery scan.
    void charge(std::uint64_t steps) noexcept { steps_ += steps; }

    [[nodiscard]] std::uint64_t steps() const noexcept { return steps_; }

private:
    // The current token: the = after a split >=.
    [[nodiscard]] Token current() const noexcept {
        const Token token = tokens_[index_];
        if (split_) {
            return Token{.kind = Kind::equal, .begin = token.begin + 1, .end = token.end};
        }
        return token;
    }

    std::span<const Token> tokens_;
    std::size_t index_ = 0;
    bool split_ = false;
    std::uint32_t last_end_ = 0;
    std::uint64_t steps_ = 0;
};

// The elements of one list that a function is gathering. Every list of one element type is
// gathered on one stack that the parser owns and reuses, so a list that holds a nested parent (the
// arguments of a type are types, which have arguments) takes the elements above its base, and no
// list allocates for itself. When the list is finished, the tree takes one copy of the elements
// (add_list). The destructor takes the elements off the stack on every way out of the function,
// the error returns included, so a failed parse leaves nothing behind for the next list.
//
// The contract, for a function that gathers:
//   - One Gathered for each element type in a function, declared where the list starts and kept
//     until the function returns. A nested list of the same type is gathered by a function that
//     the first one calls, which takes its own Gathered above the first one's elements and ends
//     before the first one pushes again: the lifetimes nest like the calls do.
//   - elements() is read at the point of add_list, and no later. The span points into the stack,
//     so any push (by this list or by one that is nested in it) can move it. add_list copies it.
//   - Only push() adds to the list, and nothing but the destructor removes from it. Error recovery
//     (step 10) must not clear, resize or erase from a scratch stack either: a recovery path that
//     leaves a function ends it through the destructors, like any other return.
template <typename Element> class Gathered {
public:
    explicit Gathered(std::vector<Element>& stack) : stack_{stack}, base_{stack.size()} {}

    Gathered(const Gathered&) = delete;
    Gathered& operator=(const Gathered&) = delete;
    Gathered(Gathered&&) = delete;
    Gathered& operator=(Gathered&&) = delete;

    ~Gathered() {
        std::vector<Element>& stack = stack_.get();
        stack.erase(std::next(stack.begin(), static_cast<std::ptrdiff_t>(base_)), stack.end());
    }

    void push(const Element& element) { stack_.get().push_back(element); }

    // The elements pushed so far by this list, and not those of a parent that is still gathering.
    [[nodiscard]] std::span<const Element> elements() const noexcept {
        return std::span<const Element>{stack_.get()}.subspan(base_);
    }

private:
    std::reference_wrapper<std::vector<Element>> stack_;
    std::size_t base_;
};

// Sets what the parser is directly inside while it exists, and puts back what it was: a block
// inside a type body is a function body, and the type body is back after it.
class BodyScope {
public:
    BodyScope(Body& slot, Body now) noexcept : slot_{slot}, before_{slot} { slot = now; }

    BodyScope(const BodyScope&) = delete;
    BodyScope& operator=(const BodyScope&) = delete;
    BodyScope(BodyScope&&) = delete;
    BodyScope& operator=(BodyScope&&) = delete;

    ~BodyScope() { slot_.get() = before_; }

private:
    std::reference_wrapper<Body> slot_;
    Body before_;
};

// The parts of a constant after its keyword: the name, the optional type and the initializer. A
// constant declaration and a constant statement each keep them in their own node.
struct ConstParts {
    LocalSpan name;
    std::optional<TypeId> type;
    ExprId init;
};

// What a struct or an enum declares before its body: IDENT [ generics ] [ ":" path ].
struct TypeHead {
    LocalSpan name;
    GenericListId generics;
    ConstraintListId conformances;
};

// One "if" of a chain of "else if": where it begins, its condition and its block. The chain is
// gathered on a stack while it is read, and its If nodes are built from the last one back (the
// nested If of an else must exist before the If that holds it).
struct IfPart {
    std::uint32_t begin{};
    ExprId condition;
    StmtId then_block;
};

// What a parse of the tokens gives. Its diagnostics go to the list that the parser is given.
struct Outcome {
    SyntaxTree tree;
    ParseStats stats;
};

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

// What a function body may begin with, given the parts of its signature that came before it: the
// message of a missing body lists the parts that could still come.
[[nodiscard]] constexpr std::string_view body_expected(bool result, bool from,
                                                       bool throws) noexcept {
    if (throws) {
        return "`{` or `=>`";
    }
    if (from) {
        return "`throws`, `{` or `=>`";
    }
    if (result) {
        return "`from`, `throws`, `{` or `=>`";
    }
    return "`->`, `throws`, `{` or `=>`";
}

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
}  // namespace nex::detail
