#include "frontend/parser.hpp"

#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/parser_recovery.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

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
constexpr std::string_view kExpectedExpression = "an expression";
constexpr std::string_view kExpectedType = "a type";
constexpr std::string_view kExpectedPattern = "a pattern";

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
enum class Problem { unexpected_token, not_a_place, nesting_too_deep, expression_statement };

// The message of an expression statement that is not a call (NX0103): the forms the reference
// allows for one.
constexpr std::string_view kExpressionStatementMessage =
    "an expression statement must be a call, a call followed by `?` or `catch`, or a `match`";

// Where a path ends. An import path stops before a "." that is followed by "{", which opens the
// import list. Every other path takes every ".name" it can.
enum class PathEnd { whole, before_import_list };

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

// True for a token that continues an expression as a suffix of the one before it.
[[nodiscard]] constexpr bool starts_suffix(Kind kind) noexcept {
    return kind == Kind::l_paren || kind == Kind::l_bracket || kind == Kind::dot ||
           kind == Kind::question;
}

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
    std::optional<Path> conformance;
};

// One "if" of a chain of "else if": where it begins, its condition and its block. The chain is
// gathered on a stack while it is read, and its If nodes are built from the last one back (the
// nested If of an else must exist before the If that holds it).
struct IfPart {
    std::uint32_t begin{};
    ExprId condition;
    StmtId then_block;
};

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

// What a parse of the tokens gives. Its diagnostics go to the list that the parser is given.
struct Outcome {
    SyntaxTree tree;
    ParseStats stats;
};

// A recursive descent parser for the grammar of the reference: the source file, imports, type
// aliases, constants, functions, structs, enums, interfaces and impls (with their members, methods
// and attributes), tests, compile-time asserts, types, expressions (match and the block of a catch
// included), patterns, and blocks with their statements (if and for included).
//
// A function takes a DepthGuard where a level of nesting opens, and each recursive function
// carries the misc-no-recursion suppression line that cpp-style.md lists. The convention is in
// parser_depth.hpp.
//
// Stack frames. A nest of 256 levels keeps one frame of each function of its cycle alive for each
// level, so the size of those frames is the stack that a deep input takes. A Debug build gives
// every local and every temporary of a function its own slot, and a slot is there for the whole
// call, whichever branch runs. So the recursive functions hold only what must live across the
// recursive call (the guard, the list being gathered, the results of the calls) and the code that
// does not recurse is in small functions that they call: the node a construct ends with, the
// report of an error, the separator of a list. A helper that called a function of a cycle would be
// in the cycle itself and would need the suppression and a row in kSuppressedFunctions: these call
// none. The depth tests parse nests of the limit on the default stack, so a frame that grows too
// much crashes them.
class Parser {
public:
    Parser(std::string_view text, std::span<const Token> tokens, FileId file,
           DiagnosticList& diagnostics)
        : text_{text}, file_{file}, cursor_{tokens}, tokens_{text, tokens}, tree_{file},
          diagnostics_{diagnostics} {}

    // Parses the whole file: the items one after the other, each with the recovery of a syntax
    // error in it (recover_region), until the end of the file.
    [[nodiscard]] Outcome run() {
        while (parse_next_item()) {
        }
        const ParseStats stats{.cursor_steps = cursor_.steps(),
                               .nodes_created = nodes_created(),
                               .tokens_skipped = tokens_skipped_,
                               .error_regions = error_regions_,
                               .silent_regions = silent_regions_};
        return Outcome{.tree = std::move(tree_), .stats = stats};
    }

private:
    // ----- Helpers -----

    [[nodiscard]] constexpr Span token_span(const Token& token) const noexcept {
        return Span{.file = file_, .begin = token.begin, .end = token.end};
    }

    // From begin to the end of the last token consumed.
    [[nodiscard]] constexpr Span span_from(std::uint32_t begin) const noexcept {
        return Span{.file = file_, .begin = begin, .end = cursor_.last_end()};
    }

    // The span of a token, and the span from begin to the last token consumed, as a node or a
    // payload of the tree holds them: the offsets, whose file is the tree's.
    [[nodiscard]] static constexpr LocalSpan token_range(const Token& token) noexcept {
        return LocalSpan{.begin = token.begin, .end = token.end};
    }

    [[nodiscard]] constexpr LocalSpan range_from(std::uint32_t begin) const noexcept {
        return LocalSpan{.begin = begin, .end = cursor_.last_end()};
    }

    // The nodes in the tree and those that a rollback removed.
    [[nodiscard]] std::uint64_t nodes_created() const noexcept {
        return tree_.node_count() + rolled_back_;
    }

    // How a token reads in a message: the spelling of a keyword or punctuation token, the kind of
    // thing for a name or a literal. A malformed token (whose bytes may not be valid UTF-8) is
    // never described: no syntax diagnostic is made at one, its NX0101 is the diagnostic.
    [[nodiscard]] std::string describe(const Token& token, bool item_start = false) const {
        switch (token.kind) {
            case Kind::ident:
                // `test` before a string starts an item, as a keyword does, where one ends a body.
                return item_start && tokens_.starts_test(cursor_.index()) ? "`test`" : "a name";
            case Kind::int_lit:
            case Kind::float_lit:
            case Kind::string_lit:
                return "a literal";
            case Kind::nl:
                return "a line break";
            case Kind::eof:
                return "the end of the file";
            default:
                return std::format("`{}`", text_.substr(token.begin, token.end - token.begin));
        }
    }

    // Whether the token at the cursor, by its kind, cannot belong to the body that is open, and
    // starts an item or a member that the body cannot hold (parser_recovery.hpp): it ends the
    // body where an operand is wanted. A split token is not one.
    [[nodiscard]] bool ends_body_here() const noexcept {
        switch (body_) {
            case Body::function_body:
            case Body::module_brace:
                return tokens_.ends_function_body(cursor_.index());
            case Body::type_body:
                return tokens_.ends_type_body(cursor_.index());
            case Body::none:
                // Recovery rule R gives a line break before every other item start, not this one.
                return test_item_here();
        }
        std::unreachable();
    }

    // What the parser is inside after the `{` of a struct literal or a match: the body that holds
    // it, and for a constant (outside every body) a module brace.
    [[nodiscard]] Body brace_body() const noexcept {
        return body_ == Body::none ? Body::module_brace : body_;
    }

    // The word `test` and a string where an operand is wanted: the item that starts there ends
    // what is open. Outside every body only one that begins a line does. `test` alone is a name,
    // and `f(\n test)` is a call.
    [[nodiscard]] bool test_item_here() const noexcept {
        return tokens_.starts_test(cursor_.index()) &&
               (body_ != Body::none || tokens_.starts_line(cursor_.index()));
    }

    // Whether the token at the cursor begins a line and starts an item, with what that item needs,
    // that the open body cannot hold. The brace of a module holds no `const` or `comptime` either.
    [[nodiscard]] bool item_line_ends_body() const noexcept {
        const std::size_t index = cursor_.index();
        if (!tokens_.starts_line(index) || !tokens_.has_item_shape(index)) {
            return false;
        }
        return body_ == Body::module_brace ? tokens_.starts_item(index) : ends_body_here();
    }

    // Whether the token at the cursor ends the body at the start of a statement, a member, a field
    // or an arm: in the middle of a line by its kind, at the start of one only as an item.
    [[nodiscard]] bool ends_body_at_start() const noexcept {
        return tokens_.starts_line(cursor_.index()) ? item_line_ends_body() : ends_body_here();
    }

    // The failure that a problem at the token at the cursor is: the end of the file, a token that
    // ends the open body where an operand is wanted (inside an open ( or [, the lexer emitted no
    // line break before it), and an item at the start of a line wherever it is, end the body.
    // Everything else is recovered by skipping, so a keyword used as a name (`let fn = 3`,
    // `g(1 fn)`, `type: u8` on its own line) is a statement that is wrong, not a body that is not
    // closed.
    [[nodiscard]] FailureKind failure_of(Problem problem, const Token& token,
                                         std::string_view expected) const noexcept {
        if (token.kind == Kind::eof) {
            return FailureKind::end_of_body;
        }
        const bool unclosed =
            problem == Problem::unexpected_token &&
            (item_line_ends_body() || (is_operand_text(expected) && ends_body_here()));
        return unclosed ? FailureKind::end_of_body : FailureKind::skip;
    }

    // A failure with no diagnostic, for a region that a malformed token of the lexer started or
    // ruined: its NX0101 is the diagnostic.
    [[nodiscard]] std::unexpected<Stop> fail_silently() {
        failure_ = FailureKind::skip;
        failed_body_ = body_;
        return stop();
    }

    // The failure of a body that is not closed where an item or the end of the file comes: at the
    // start of a statement or a member, or where an expression of the body cannot go on.
    [[nodiscard]] std::unexpected<Stop> report_unclosed_body() {
        const std::unexpected<Stop> failure =
            report(Problem::unexpected_token, cursor_.peek(), "`}`", true);
        failure_ = FailureKind::end_of_body;
        return failure;
    }

    // The one place that makes a syntax diagnostic: its code from the problem, at the token. For
    // unexpected_token, expected says what the grammar wanted there. Returns the failure to hand
    // up. No diagnostic is made at a malformed token (the lexer reported it), nor at the end of the
    // file when one is there already, so a region has at most one diagnostic.
    [[nodiscard]] std::unexpected<Stop> report(Problem problem, const Token& token,
                                               std::string_view expected = {},
                                               bool ends_body = false) {
        failure_ = failure_of(problem, token, expected);
        failed_body_ = body_;
        if (token.kind == Kind::error || (token.kind == Kind::eof && eof_reported_)) {
            return stop();
        }
        eof_reported_ = eof_reported_ || token.kind == Kind::eof;
        // Built only when the list admits it: a diagnostic past the limit allocates nothing.
        if (diagnostics_.get().admit(token_span(token))) {
            diagnostics_.get().add(syntax_diagnostic(problem, token, expected, ends_body));
        }
        return stop();
    }

    // The diagnostic that report gives the list. failure_ is that of this problem.
    [[nodiscard]] Diagnostic syntax_diagnostic(Problem problem, const Token& token,
                                               std::string_view expected, bool ends_body) const {
        DiagnosticCode code = kUnexpectedToken;
        std::string message;
        switch (problem) {
            case Problem::unexpected_token:
                message =
                    std::format("expected {}, found {}", expected,
                                describe(token, ends_body || failure_ == FailureKind::end_of_body));
                break;
            case Problem::not_a_place:
                // The token is the assignment operator: the left side is the place it assigns to.
                message = std::format("the left side of {} is not a place", describe(token));
                break;
            case Problem::nesting_too_deep:
                code = kNestingTooDeep;
                message = std::format("nesting too deep: more than {} levels", kMaxDepth);
                break;
            case Problem::expression_statement:
                code = kExpressionStatement;
                message = std::string{kExpressionStatementMessage};
                break;
        }
        return Diagnostic{.code = code,
                          .severity = Severity::error,
                          .message = std::move(message),
                          .primary = token_span(token),
                          .related = {},
                          .help = std::nullopt};
    }

    // The failure of a nest that has more than the limit of levels, at the token at the cursor or
    // at a token that was read before.
    [[nodiscard]] std::unexpected<Stop> report_too_deep() {
        return report(Problem::nesting_too_deep, cursor_.peek());
    }

    [[nodiscard]] std::unexpected<Stop> report_too_deep(const Token& token) {
        return report(Problem::nesting_too_deep, token);
    }

    // The text of a token, from the source.
    [[nodiscard]] std::string_view spelling(const Token& token) const noexcept {
        return text_.substr(token.begin, token.end - token.begin);
    }

    // The access mode that a word is. A word is a mode only before a name, which the caller checks.
    [[nodiscard]] std::optional<AccessMode> access_mode_of(const Token& token) const noexcept {
        if (token.kind != Kind::ident) {
            return std::nullopt;
        }
        const std::string_view word = spelling(token);
        if (word == "read") {
            return AccessMode::read;
        }
        if (word == "edit") {
            return AccessMode::edit;
        }
        if (word == "take") {
            return AccessMode::take;
        }
        return std::nullopt;
    }

    // Consumes a token of the kind, or reports that what was wanted is missing.
    [[nodiscard]] Parsed<Token> expect(Kind kind, std::string_view what) {
        const Token token = cursor_.peek();
        if (token.kind != kind) {
            return report(Problem::unexpected_token, token, what);
        }
        return cursor_.advance();
    }

    // expect() for a caller that needs nothing but whether the token was there, so that the token
    // is not a slot of its frame.
    [[nodiscard]] bool consume(Kind kind, std::string_view what) {
        return expect(kind, what).has_value();
    }

    // Consumes the > that closes a type argument list. A >= is split: its > closes the list and
    // the = is the next token.
    [[nodiscard]] Parsed<Token> expect_close_angle() {
        const Token token = cursor_.peek();
        if (token.kind == Kind::greater) {
            return cursor_.advance();
        }
        if (token.kind == Kind::greater_equal) {
            return cursor_.split_greater_equal();
        }
        return report(Problem::unexpected_token, token, "`,` or `>`");
    }

    // Consumes a name: an identifier, or a malformed token, which stands for one name.
    [[nodiscard]] Parsed<Token> expect_name() {
        const Token token = cursor_.peek();
        if (token.kind != Kind::ident && token.kind != Kind::error) {
            return report(Problem::unexpected_token, token, "a name");
        }
        return cursor_.advance();
    }

    // ----- Recovery -----
    //
    // A syntax error unwinds to the item loop (parse_next_item) or to the statement loop of the
    // nearest block (parse_block_step). That loop rolls the failed item or statement back out of
    // the tree (every arena and every pool), skips the tokens of the region, and puts one error
    // node in its place: an ErrorDecl or an ErrorStmt over the skipped tokens. The scratch stacks
    // are not touched: the Gathered of every function that the failure left ends with its function,
    // as for any return. How the region ends is in parser_recovery.hpp, and whether it ends where
    // it is or is skipped is the failure_ that report set.

    // Parses the item at the cursor with its separator, or recovers from the error in it. False at
    // the end of the file. An error region needs no line break before the item that follows it
    // (lenient_items_): the lexer's line breaks may be missing after a bracket that was left open
    // inside a brace, and an item start after a region is an item start.
    [[nodiscard]] bool parse_next_item() {
        const Token first = cursor_.peek();
        if (first.kind == Kind::eof) {
            return false;
        }
        if (first.kind == Kind::nl) {
            cursor_.advance();
            return true;
        }
        const std::size_t first_index = cursor_.index();
        const SyntaxTree::Mark mark = tree_.mark();
        const std::uint64_t skipped = tokens_skipped_;
        const std::uint64_t regions_before = error_regions_;
        const Parsed<DeclId> item = parse_item();
        if (!item) {
            add_error_item(recover_region(RegionKind::item, Region{.first_index = first_index,
                                                                   .begin = first.begin,
                                                                   .mark = mark,
                                                                   .skipped_before = skipped}));
            return true;
        }
        tree_.add_item(*item);
        const Token next = cursor_.peek();
        if (next.kind == Kind::eof) {
            return false;
        }
        if (next.kind == Kind::nl) {
            cursor_.advance();
            lenient_items_ = false;
            return true;
        }
        if (lenient_items_ && tokens_.starts_item(cursor_.index())) {
            return true;
        }
        // Items are separated by one line break, which the lexer emits only where a line ends an
        // item. The item is complete, so it stays: the region starts at the token that follows it.
        // An item that held an error region of its own already has its diagnostic, and what follows
        // it is the same mess: the region is silent.
        report_separator(next, regions_before, "a line break or the end of the file");
        add_error_item(recover_region(RegionKind::item, Region{.first_index = cursor_.index(),
                                                               .begin = next.begin,
                                                               .mark = tree_.mark(),
                                                               .skipped_before = tokens_skipped_}));
        return true;
    }

    // The failure of a token that cannot follow a complete item or statement. It has no diagnostic
    // when what it follows held an error region of its own (error_regions_ moved since it started):
    // that region has the diagnostic, and the token is the rest of the same mistake, as the `{`
    // after `if a == B { x: 1 }`, whose body the first error ended early. The end of the file is no
    // such token: it ends the body, and the body that it leaves open is reported.
    void report_separator(const Token& next, std::uint64_t regions_before,
                          std::string_view wanted) {
        if (error_regions_ != regions_before && next.kind != Kind::eof) {
            ++silent_regions_;
            static_cast<void>(fail_silently());
            return;
        }
        static_cast<void>(report(Problem::unexpected_token, next, wanted));
    }

    void add_error_item(const LocalSpan& span) {
        tree_.add_item(tree_.add(DeclNode{.span = span, .data = ErrorDecl{}}));
    }

    // Where a region starts: its first token, the offset that its span begins at (the begin of the
    // token, or of the = that a split >= left), what to roll the tree back to, and the tokens
    // skipped before it, which the rollback takes back.
    struct Region {
        std::size_t first_index = 0;
        std::uint32_t begin = 0;
        SyntaxTree::Mark mark;
        std::uint64_t skipped_before = 0;
    };

    // Recovers from the failure that was just reported: rolls the tree back to the region's mark,
    // skips the tokens, and returns the span of the error node. The cursor ends at the first token
    // that is not in the region. A failure that ends the body skips nothing: the region is what was
    // consumed. The region has its first token, which is not a line break, and the span ends at the
    // last of its tokens that is not a line break. After a region at the item level, the next item
    // needs no line break before it, and a line break that ends the region is taken here.
    [[nodiscard]] LocalSpan recover_region(RegionKind kind, const Region& region) {
        rolled_back_ += tree_.rollback(region.mark);
        const std::size_t error_index = cursor_.index();
        std::size_t resume = error_index;
        if (failure_ == FailureKind::skip) {
            const RegionKind scanned =
                kind == RegionKind::item && failed_body_ == Body::module_brace
                    ? RegionKind::braced_item
                    : kind;
            const Scan scan = scanner_.scan(tokens_, scanned, region.first_index, error_index);
            cursor_.charge(scan.looks);
            resume = scan.resume;
        }
        // The first token is in the region, so the cursor always moves (the first token is not the
        // eof).
        resume = std::max(resume, region.first_index + 1);
        cursor_.skip_to(resume);
        std::size_t end_index = resume;
        while (end_index > region.first_index + 1 &&
               cursor_.token_at(end_index - 1).kind == Kind::nl) {
            --end_index;
        }
        tokens_skipped_ = region.skipped_before + (end_index - region.first_index);
        ++error_regions_;
        const bool took_break = take_line_break();
        if (kind == RegionKind::item) {
            lenient_items_ = !took_break;
        }
        return LocalSpan{.begin = region.begin, .end = cursor_.token_at(end_index - 1).end};
    }

    // Consumes the line break that ends a region, if the cursor is at one, and says whether it was.
    bool take_line_break() {
        if (cursor_.peek().kind != Kind::nl) {
            return false;
        }
        cursor_.advance();
        return true;
    }

    // Whether a body that is being read cannot go on at the token at the cursor: the end of the
    // file, or a token that ends the body (a function body or a type body, whichever is open).
    [[nodiscard]] bool at_body_end() const noexcept {
        return cursor_.eof_index() == cursor_.index() || ends_body_at_start();
    }

    // ----- Items -----

    // item = { attribute [ NL ] } ( import_decl | const_decl | type_decl | struct_decl | enum_decl
    //        | interface_decl | impl_decl | fn_decl | test_decl | comptime_assert ). The attributes
    // make an AttributedDecl that holds the declaration, and a declaration with none is itself the
    // item: the span of the wrapper begins at the first attribute.
    [[nodiscard]] Parsed<DeclId> parse_item() {
        const Token first = cursor_.peek();
        if (first.kind != Kind::at) {
            return parse_plain_item(first);
        }
        const Parsed<AttributeListId> attributes = parse_attributes();
        if (!attributes) {
            return stop();
        }
        const Parsed<DeclId> inner = parse_plain_item(cursor_.peek());
        if (!inner) {
            return stop();
        }
        const AttributedDecl wrapper{.attributes = *attributes, .inner = *inner};
        return tree_.add(DeclNode{.span = range_from(first.begin), .data = wrapper});
    }

    // An item without attributes: [ "pub" ] ( import_decl | type_decl | const_decl | struct_decl |
    // enum_decl | interface_decl | fn_decl ) | impl_decl | test_decl | comptime_assert. A test, an
    // impl and a compile-time assert take no pub. first is the token that begins it.
    [[nodiscard]] Parsed<DeclId> parse_plain_item(const Token& first) {
        bool pub = false;
        Token head = first;
        if (first.kind == Kind::kw_pub) {
            cursor_.advance();
            pub = true;
            head = cursor_.peek();
        }
        switch (head.kind) {
            case Kind::kw_import:
                return parse_import(first.begin, pub);
            case Kind::kw_type:
                return parse_type_alias(first.begin, pub);
            case Kind::kw_const:
                return parse_const(first.begin, pub);
            case Kind::kw_fn:
                return parse_fn(first.begin, pub);
            case Kind::kw_struct:
                return parse_struct(first.begin, pub);
            case Kind::kw_enum:
                return parse_enum(first.begin, pub);
            case Kind::kw_interface:
                return parse_interface(first.begin, pub);
            case Kind::kw_impl:
                if (!pub) {
                    return parse_impl(first.begin);
                }
                break;
            case Kind::kw_comptime:
                if (!pub) {
                    return parse_comptime_item(first.begin);
                }
                break;
            case Kind::ident:
                // "test" is a name everywhere else, so it starts an item only before a string.
                if (!pub && spelling(head) == "test" && cursor_.peek(1).kind == Kind::string_lit) {
                    return parse_test(first.begin);
                }
                break;
            default:
                break;
        }
        return report(Problem::unexpected_token, head, "an item");
    }

    // import_decl = [ "pub" ] "import" path [ "as" IDENT | "." import_list ]. At "import".
    [[nodiscard]] Parsed<DeclId> parse_import(std::uint32_t begin, bool pub) {
        cursor_.advance();
        const Parsed<Path> path = parse_path(PathEnd::before_import_list);
        if (!path) {
            return stop();
        }
        std::variant<ImportPlain, ImportAlias, ImportList> tail = ImportPlain{};
        const Token next = cursor_.peek();
        if (next.kind == Kind::kw_as) {
            cursor_.advance();
            const Parsed<Token> name = expect_name();
            if (!name) {
                return stop();
            }
            tail = ImportAlias{.name = token_range(*name)};
        } else if (next.kind == Kind::dot) {
            // The path stopped before this dot only because a { follows it.
            cursor_.advance();
            const Parsed<ImportList> list = parse_import_list();
            if (!list) {
                return stop();
            }
            tail = *list;
        }
        return tree_.add(DeclNode{.span = range_from(begin),
                                  .data = ImportDecl{.pub = pub, .path = *path, .tail = tail}});
    }

    // import_list = "{" import_item { "," import_item } [ "," ] "}". The "." is consumed.
    [[nodiscard]] Parsed<ImportList> parse_import_list() {
        if (!expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        const BodyScope scope{body_, Body::module_brace};
        Gathered<ImportItem> items{scratch_items_};
        while (true) {
            // `test` is a name, but not where it begins a line and a string follows: an item.
            if (test_item_here() && tokens_.starts_line(cursor_.index())) {
                return report(Problem::unexpected_token, cursor_.peek(), "a name");
            }
            const Parsed<Token> name = expect_name();
            if (!name) {
                return stop();
            }
            ImportItem item{.name = token_span(*name), .alias = std::nullopt};
            if (cursor_.peek().kind == Kind::kw_as) {
                cursor_.advance();
                const Parsed<Token> alias = expect_name();
                if (!alias) {
                    return stop();
                }
                item.alias = token_span(*alias);
            }
            items.push(item);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
            if (cursor_.peek().kind == Kind::r_brace) {
                break;
            }
        }
        if (!expect(Kind::r_brace, "`,` or `}`")) {
            return stop();
        }
        return ImportList{.items = tree_.add_list<ImportItemKind>(items.elements())};
    }

    // type_decl = [ "pub" ] "type" IDENT "=" type. At "type".
    [[nodiscard]] Parsed<DeclId> parse_type_alias(std::uint32_t begin, bool pub) {
        cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name || !expect(Kind::equal, "`=`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        return tree_.add(
            DeclNode{.span = range_from(begin),
                     .data = TypeAlias{.pub = pub, .name = token_range(*name), .type = *type}});
    }

    // [ ":" type ]: the optional type of a constant or a binding.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<std::optional<TypeId>> parse_annotation() {
        if (cursor_.peek().kind != Kind::colon) {
            return std::optional<TypeId>{};
        }
        cursor_.advance();
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        return std::optional<TypeId>{*type};
    }

    // const_binding = "const" IDENT [ ":" type ] "=" expr, without a pub. At "const". The item and
    // the statement share it.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ConstParts> parse_const_binding() {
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
        return ConstParts{.name = token_range(*name), .type = *type, .init = *init};
    }

    // const_decl = [ "pub" ] const_binding. At the token after pub, which is "const".
    [[nodiscard]] Parsed<DeclId> parse_const(std::uint32_t begin, bool pub) {
        const Parsed<ConstParts> parts = parse_const_binding();
        if (!parts) {
            return stop();
        }
        return tree_.add(DeclNode{
            .span = range_from(begin),
            .data = ConstDecl{
                .pub = pub, .name = parts->name, .type = parts->type, .init = parts->init}});
    }

    // ----- Functions, tests and compile-time asserts -----

    // fn_decl = [ "pub" ] "fn" fn_sig fn_body, as an item. At "fn" (or at the pub before it, which
    // begin is).
    [[nodiscard]] Parsed<DeclId> parse_fn(std::uint32_t begin, bool pub) {
        const Parsed<FnId> fn = parse_fn_declaration(pub);
        if (!fn) {
            return stop();
        }
        return tree_.add(DeclNode{.span = range_from(begin), .data = *fn});
    }

    // "fn" fn_sig fn_body. At "fn". The item and the method of a struct or an impl share it.
    [[nodiscard]] Parsed<FnId> parse_fn_declaration(bool pub) {
        cursor_.advance();
        const Parsed<FnSignature> signature = parse_fn_signature();
        if (!signature) {
            return stop();
        }
        const Parsed<FnBody> body =
            parse_fn_body(body_expected(signature->result.has_value(), signature->from.has_value(),
                                        signature->throws.has_value()));
        if (!body) {
            return stop();
        }
        return tree_.add(FnDecl{.pub = pub, .signature = *signature, .body = *body});
    }

    // fn_sig = IDENT [ generics ] params [ [ NL ] "->" type [ from ] ] [ [ NL ] "throws" "(" type
    // ")" ], after the "fn". A line break is allowed only before "->" and "throws", never before
    // the body. A function, a method and the method signature of an interface share it: the
    // signature ends where the body or the separator of a signature list would begin.
    [[nodiscard]] Parsed<FnSignature> parse_fn_signature() {
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        const Parsed<GenericListId> generics = parse_generics();
        if (!generics) {
            return stop();
        }
        const Parsed<ParamListId> params = parse_params();
        if (!params) {
            return stop();
        }
        std::optional<TypeId> result;
        std::optional<FromClause> from;
        if (take_signature_token(Kind::arrow)) {
            const Parsed<TypeId> type = parse_type();
            if (!type) {
                return stop();
            }
            result = *type;
            if (cursor_.peek().kind == Kind::kw_from) {
                const Parsed<FromClause> clause = parse_from_clause();
                if (!clause) {
                    return stop();
                }
                from = *clause;
            }
        }
        std::optional<TypeId> throws;
        if (take_signature_token(Kind::kw_throws)) {
            if (!expect(Kind::l_paren, "`(`")) {
                return stop();
            }
            const Parsed<TypeId> type = parse_type();
            if (!type || !expect(Kind::r_paren, "`)`")) {
                return stop();
            }
            throws = *type;
        }
        return FnSignature{.name = token_range(*name),
                           .generics = *generics,
                           .params = *params,
                           .result = result,
                           .from = from,
                           .throws = throws};
    }

    // Consumes the token of a signature that is kind, when it comes next or after one line break
    // (the break is part of the signature then). Returns whether it did. Otherwise nothing is
    // consumed.
    [[nodiscard]] bool take_signature_token(Kind kind) {
        if (cursor_.peek().kind == Kind::nl && cursor_.peek(1).kind == kind) {
            cursor_.advance();
        }
        if (cursor_.peek().kind != kind) {
            return false;
        }
        cursor_.advance();
        return true;
    }

    // "from" ( IDENT | "self" ), after the result type. At "from".
    [[nodiscard]] Parsed<FromClause> parse_from_clause() {
        cursor_.advance();
        const Token name = cursor_.peek();
        if (name.kind == Kind::kw_self) {
            cursor_.advance();
            return FromClause{.name = token_range(name), .self = true};
        }
        if (name.kind != Kind::ident && name.kind != Kind::error) {
            return report(Problem::unexpected_token, name, "a name or `self`");
        }
        cursor_.advance();
        return FromClause{.name = token_range(name), .self = false};
    }

    // fn_body = block | "=>" expr. The expected text names what could have come, for a body that
    // is missing.
    [[nodiscard]] Parsed<FnBody> parse_fn_body(std::string_view expected) {
        const Token token = cursor_.peek();
        if (token.kind == Kind::l_brace) {
            const Parsed<StmtId> block = parse_block();
            if (!block) {
                return stop();
            }
            return FnBody{*block};
        }
        if (token.kind == Kind::fat_arrow) {
            cursor_.advance();
            const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
            if (!value) {
                return stop();
            }
            return FnBody{*value};
        }
        return report(Problem::unexpected_token, token, expected);
    }

    // generics = "<" generic_param { "," generic_param } [ "," ] ">", or nothing. At "<" or at the
    // token after the name.
    [[nodiscard]] Parsed<GenericListId> parse_generics() {
        if (cursor_.peek().kind != Kind::less) {
            return GenericListId{};
        }
        cursor_.advance();
        Gathered<GenericParam> generics{scratch_generics_};
        while (true) {
            const Parsed<GenericParam> generic = parse_generic_param();
            if (!generic) {
                return stop();
            }
            generics.push(*generic);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
            if (cursor_.peek().kind == Kind::greater) {
                break;
            }
        }
        if (!expect_close_angle()) {
            return stop();
        }
        return tree_.add_list<GenericParamKind>(generics.elements());
    }

    // generic_param = IDENT [ ":" constraint { "+" constraint } ], constraint = path.
    [[nodiscard]] Parsed<GenericParam> parse_generic_param() {
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        Gathered<Path> constraints{scratch_constraints_};
        if (cursor_.peek().kind == Kind::colon) {
            cursor_.advance();
            while (true) {
                const Parsed<Path> constraint = parse_path(PathEnd::whole);
                if (!constraint) {
                    return stop();
                }
                constraints.push(*constraint);
                if (cursor_.peek().kind != Kind::plus) {
                    break;
                }
                cursor_.advance();
            }
        }
        return GenericParam{.name = token_span(*name),
                            .constraints = tree_.add_list<ConstraintKind>(constraints.elements())};
    }

    // params = "(" [ param { "," param } [ "," ] ] ")". At "(".
    [[nodiscard]] Parsed<ParamListId> parse_params() {
        if (!expect(Kind::l_paren, "`(`")) {
            return stop();
        }
        Gathered<Param> params{scratch_params_};
        while (cursor_.peek().kind != Kind::r_paren) {
            const Parsed<Param> param = parse_param();
            if (!param) {
                return stop();
            }
            params.push(*param);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
        }
        if (!expect(Kind::r_paren, "`,` or `)`")) {
            return stop();
        }
        return tree_.add_list<ParamKind>(params.elements());
    }

    // param = [ access_mode ] IDENT ":" type. A word is a mode only before a name, so a parameter
    // named read is still a name.
    [[nodiscard]] Parsed<Param> parse_param() {
        AccessMode mode = AccessMode::implicit_read;
        const Token first = cursor_.peek();
        if (const std::optional<AccessMode> written = access_mode_of(first);
            written && cursor_.peek(1).kind == Kind::ident) {
            cursor_.advance();
            mode = *written;
        }
        const Parsed<Token> name = expect_name();
        if (!name || !expect(Kind::colon, "`:`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        return Param{.mode = mode, .name = token_span(*name), .type = *type};
    }

    // test_decl = "test" STRING_LIT block. At "test". The caller has seen the string after it.
    [[nodiscard]] Parsed<DeclId> parse_test(std::uint32_t begin) {
        cursor_.advance();
        const Token name = cursor_.advance();
        const Parsed<StmtId> body = parse_block();
        if (!body) {
            return stop();
        }
        return tree_.add(DeclNode{.span = range_from(begin),
                                  .data = TestDecl{.name = token_range(name), .body = *body}});
    }

    // comptime_assert = "comptime" "assert" "(" expr ")". At "comptime". Returns the condition. The
    // item and the statement share it.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_comptime_condition() {
        cursor_.advance();
        const Token word = cursor_.peek();
        if (word.kind != Kind::ident || spelling(word) != "assert") {
            return report(Problem::unexpected_token, word, "`assert`");
        }
        cursor_.advance();
        if (!expect(Kind::l_paren, "`(`")) {
            return stop();
        }
        const Parsed<ExprId> condition = parse_expression(StructLiterals::allowed);
        if (!condition || !expect(Kind::r_paren, "`)`")) {
            return stop();
        }
        return *condition;
    }

    // The compile-time assert as an item. At "comptime".
    [[nodiscard]] Parsed<DeclId> parse_comptime_item(std::uint32_t begin) {
        const Parsed<ExprId> condition = parse_comptime_condition();
        if (!condition) {
            return stop();
        }
        return tree_.add(
            DeclNode{.span = range_from(begin), .data = ComptimeAssert{.condition = *condition}});
    }

    // ----- Attributes -----

    // { attribute [ NL ] }: the attributes before an item or a member, as a list (empty when the
    // next token is no "@"). A line break may follow each attribute (the lexer emits one where the
    // attribute ends a line).
    [[nodiscard]] Parsed<AttributeListId> parse_attributes() {
        Gathered<Attribute> attributes{scratch_attributes_};
        while (cursor_.peek().kind == Kind::at) {
            const Parsed<Attribute> attribute = parse_attribute();
            if (!attribute) {
                return stop();
            }
            attributes.push(*attribute);
            if (cursor_.peek().kind == Kind::nl) {
                cursor_.advance();
            }
        }
        return tree_.add_list<AttributeKind>(attributes.elements());
    }

    // attribute = "@" IDENT [ "(" [ attr_arg { "," attr_arg } [ "," ] ] ")" ]. At "@". Any name
    // parses: resolution decides whether the attribute exists.
    [[nodiscard]] Parsed<Attribute> parse_attribute() {
        const Token at = cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        const bool has_parens = cursor_.peek().kind == Kind::l_paren;
        AttrArgListId args;
        if (has_parens) {
            const Parsed<AttrArgListId> list = parse_attribute_arguments();
            if (!list) {
                return stop();
            }
            args = *list;
        }
        return Attribute{.span = span_from(at.begin),
                         .name = token_span(*name),
                         .args = args,
                         .has_parens = has_parens};
    }

    // "(" [ attr_arg { "," attr_arg } [ "," ] ] ")". At "(".
    [[nodiscard]] Parsed<AttrArgListId> parse_attribute_arguments() {
        cursor_.advance();
        Gathered<AttrArg> args{scratch_attr_args_};
        while (cursor_.peek().kind != Kind::r_paren) {
            const Parsed<AttrArg> arg = parse_attribute_argument();
            if (!arg) {
                return stop();
            }
            args.push(*arg);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
        }
        if (!expect(Kind::r_paren, "`,` or `)`")) {
            return stop();
        }
        return tree_.add_list<AttrArgKind>(args.elements());
    }

    // attr_arg = path | INT_LIT | STRING_LIT
    [[nodiscard]] Parsed<AttrArg> parse_attribute_argument() {
        const Token first = cursor_.peek();
        switch (first.kind) {
            case Kind::int_lit:
            case Kind::string_lit:
                cursor_.advance();
                return AttrArg{.form = first.kind == Kind::int_lit ? AttrArgForm::integer
                                                                   : AttrArgForm::string,
                               .span = token_span(first),
                               .path = Path{}};
            case Kind::ident:
            case Kind::error: {
                const Parsed<Path> path = parse_path(PathEnd::whole);
                if (!path) {
                    return stop();
                }
                return AttrArg{
                    .form = AttrArgForm::path, .span = span_from(first.begin), .path = *path};
            }
            default:
                return report(Problem::unexpected_token, first, "a name, an integer or a string");
        }
    }

    // ----- Structs, enums, interfaces and impls -----

    // At the keyword. The brace of the body stays on this line: a line break before it is the
    // syntax error that the reference lists, found by the caller's expect.
    [[nodiscard]] Parsed<TypeHead> parse_type_head() {
        cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        const Parsed<GenericListId> generics = parse_generics();
        if (!generics) {
            return stop();
        }
        std::optional<Path> conformance;
        if (cursor_.peek().kind == Kind::colon) {
            cursor_.advance();
            const Parsed<Path> path = parse_path(PathEnd::whole);
            if (!path) {
                return stop();
            }
            conformance = *path;
        }
        return TypeHead{
            .name = token_range(*name), .generics = *generics, .conformance = conformance};
    }

    // Consumes the separator of a list that is written as list_sep, a comma or a line break, and
    // says whether there was one. The lexer emits no line break before "}" and none after a comma,
    // so one trailing separator is what the loops that call this allow, and no more.
    [[nodiscard]] bool take_list_separator() {
        const Kind separator = cursor_.peek().kind;
        if (separator != Kind::comma && separator != Kind::nl) {
            return false;
        }
        cursor_.advance();
        return true;
    }

    // The receiver that a method names before its "fn": nothing consumed when "fn" is next, the
    // word consumed for "static", "read", "edit" or "take" followed by "fn", and nothing for any
    // other token, which then is no method. A word that is not followed by "fn" is a name: a
    // field called take stays a field.
    [[nodiscard]] std::optional<Receiver> take_receiver() {
        const Token first = cursor_.peek();
        if (first.kind == Kind::kw_fn) {
            return Receiver::none;
        }
        if (cursor_.peek(1).kind != Kind::kw_fn) {
            return std::nullopt;
        }
        const std::optional<Receiver> receiver = receiver_of(first);
        if (receiver) {
            cursor_.advance();
        }
        return receiver;
    }

    // The receiver that a word is: "static", or "read", "edit" or "take" (names, spelled).
    [[nodiscard]] std::optional<Receiver> receiver_of(const Token& token) const noexcept {
        if (token.kind == Kind::kw_static) {
            return Receiver::static_fn;
        }
        switch (access_mode_of(token).value_or(AccessMode::implicit_read)) {
            case AccessMode::read:
                return Receiver::read;
            case AccessMode::edit:
                return Receiver::edit;
            case AccessMode::take:
                return Receiver::take;
            case AccessMode::implicit_read:
                return std::nullopt;
        }
        std::unreachable();
    }

    // struct_decl = [ "pub" ] "struct" IDENT [ generics ] [ ":" path ] struct_body. At "struct".
    [[nodiscard]] Parsed<DeclId> parse_struct(std::uint32_t begin, bool pub) {
        const Parsed<TypeHead> head = parse_type_head();
        if (!head) {
            return stop();
        }
        if (!expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        const BodyScope scope{body_, Body::type_body};
        Gathered<MemberId> members{scratch_members_};
        while (cursor_.peek().kind != Kind::r_brace) {
            if (at_body_end()) {
                return report_unclosed_body();
            }
            const Parsed<MemberId> member = parse_struct_member();
            if (!member) {
                return stop();
            }
            members.push(*member);
            if (!take_list_separator()) {
                break;
            }
        }
        if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
            return stop();
        }
        const StructId id =
            tree_.add(StructDecl{.pub = pub,
                                 .name = head->name,
                                 .generics = head->generics,
                                 .conformance = head->conformance,
                                 .members = tree_.add_list<StructMemberKind>(members.elements())});
        return tree_.add(DeclNode{.span = range_from(begin), .data = id});
    }

    // struct_member = { attribute [ NL ] } ( field | method_decl ), with the attributes kept in the
    // node. field = [ "pub" ] IDENT ":" type [ "=" expr ].
    [[nodiscard]] Parsed<MemberId> parse_struct_member() {
        const std::uint32_t begin = cursor_.peek().begin;
        const Parsed<AttributeListId> attributes = parse_attributes();
        if (!attributes) {
            return stop();
        }
        const bool pub = cursor_.peek().kind == Kind::kw_pub;
        if (pub) {
            cursor_.advance();
        }
        if (const std::optional<Receiver> receiver = take_receiver()) {
            return parse_method(begin, *attributes, pub, *receiver);
        }
        const Token name = cursor_.peek();
        if (name.kind != Kind::ident) {
            return report(Problem::unexpected_token, name, "a field or a method");
        }
        cursor_.advance();
        if (!expect(Kind::colon, "`:`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        std::optional<ExprId> default_value;
        if (cursor_.peek().kind == Kind::equal) {
            cursor_.advance();
            const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
            if (!value) {
                return stop();
            }
            default_value = *value;
        }
        return tree_.add(MemberNode{.span = range_from(begin),
                                    .attributes = *attributes,
                                    .data = Field{.pub = pub,
                                                  .name = token_range(name),
                                                  .type = *type,
                                                  .default_value = default_value}});
    }

    // A method of a struct or of an impl, after its receiver word: "fn" fn_sig fn_body. The pub is
    // that of the function.
    [[nodiscard]] Parsed<MemberId> parse_method(std::uint32_t begin, AttributeListId attributes,
                                                bool pub, Receiver receiver) {
        const Parsed<FnId> fn = parse_fn_declaration(pub);
        if (!fn) {
            return stop();
        }
        return tree_.add(MemberNode{.span = range_from(begin),
                                    .attributes = attributes,
                                    .data = MethodDecl{.receiver = receiver, .fn = *fn}});
    }

    // enum_decl = [ "pub" ] "enum" IDENT [ generics ] [ ":" path ] enum_body. At "enum".
    [[nodiscard]] Parsed<DeclId> parse_enum(std::uint32_t begin, bool pub) {
        const Parsed<TypeHead> head = parse_type_head();
        if (!head || !expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        const BodyScope scope{body_, Body::type_body};
        Gathered<EnumCase> cases{scratch_cases_};
        while (cursor_.peek().kind != Kind::r_brace) {
            if (at_body_end()) {
                return report_unclosed_body();
            }
            const Parsed<EnumCase> enum_case = parse_enum_case();
            if (!enum_case) {
                return stop();
            }
            cases.push(*enum_case);
            if (!take_list_separator()) {
                break;
            }
        }
        if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
            return stop();
        }
        const EnumId id =
            tree_.add(EnumDecl{.pub = pub,
                               .name = head->name,
                               .generics = head->generics,
                               .conformance = head->conformance,
                               .cases = tree_.add_list<EnumCaseKind>(cases.elements())});
        return tree_.add(DeclNode{.span = range_from(begin), .data = id});
    }

    // enum_case = IDENT [ "(" type { "," type } [ "," ] ")" ]
    [[nodiscard]] Parsed<EnumCase> parse_enum_case() {
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        PayloadTypeListId payload;
        if (cursor_.peek().kind == Kind::l_paren) {
            cursor_.advance();
            Gathered<TypeId> types{scratch_types_};
            while (true) {
                const Parsed<TypeId> type = parse_type();
                if (!type) {
                    return stop();
                }
                types.push(*type);
                if (cursor_.peek().kind != Kind::comma) {
                    break;
                }
                cursor_.advance();
                if (cursor_.peek().kind == Kind::r_paren) {
                    break;
                }
            }
            if (!expect(Kind::r_paren, "`,` or `)`")) {
                return stop();
            }
            payload = tree_.add_list<PayloadTypeKind>(types.elements());
        }
        return EnumCase{.name = token_span(*name), .payload = payload};
    }

    // interface_decl = [ "pub" ] "interface" IDENT "{" [ method_sig { list_sep method_sig }
    // [ list_sep ] ] "}". At "interface".
    [[nodiscard]] Parsed<DeclId> parse_interface(std::uint32_t begin, bool pub) {
        cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name || !expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        const BodyScope scope{body_, Body::type_body};
        Gathered<SigId> sigs{scratch_sigs_};
        while (cursor_.peek().kind != Kind::r_brace) {
            if (at_body_end()) {
                return report_unclosed_body();
            }
            const Parsed<SigId> sig = parse_method_sig();
            if (!sig) {
                return stop();
            }
            sigs.push(*sig);
            if (!take_list_separator()) {
                break;
            }
        }
        if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
            return stop();
        }
        const InterfaceId id =
            tree_.add(InterfaceDecl{.pub = pub,
                                    .name = token_range(*name),
                                    .sigs = tree_.add_list<SigListKind>(sigs.elements())});
        return tree_.add(DeclNode{.span = range_from(begin), .data = id});
    }

    // method_sig = [ receiver_mode ] "fn" fn_sig. There is no body: a "{" after it is not a
    // separator.
    [[nodiscard]] Parsed<SigId> parse_method_sig() {
        const Token first = cursor_.peek();
        const std::optional<Receiver> receiver = take_receiver();
        if (!receiver) {
            return report(Problem::unexpected_token, first, "a method signature");
        }
        cursor_.advance();
        const Parsed<FnSignature> signature = parse_fn_signature();
        if (!signature) {
            return stop();
        }
        return tree_.add(
            SigNode{.span = range_from(first.begin),
                    .data = MethodSig{.receiver = *receiver, .signature = *signature}});
    }

    // impl_decl = "impl" path "for" type "{" [ method_decl { list_sep method_decl } [ list_sep ] ]
    // "}". At "impl".
    [[nodiscard]] Parsed<DeclId> parse_impl(std::uint32_t begin) {
        cursor_.advance();
        const Parsed<Path> path = parse_path(PathEnd::whole);
        if (!path || !expect(Kind::kw_for, "`for`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type || !expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        const BodyScope scope{body_, Body::type_body};
        Gathered<MemberId> methods{scratch_members_};
        while (cursor_.peek().kind != Kind::r_brace) {
            if (at_body_end()) {
                return report_unclosed_body();
            }
            const Parsed<MemberId> method = parse_impl_method();
            if (!method) {
                return stop();
            }
            methods.push(*method);
            if (!take_list_separator()) {
                break;
            }
        }
        if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
            return stop();
        }
        const ImplId id =
            tree_.add(ImplDecl{.path = *path,
                               .type = *type,
                               .methods = tree_.add_list<ImplMethodKind>(methods.elements())});
        return tree_.add(DeclNode{.span = range_from(begin), .data = id});
    }

    // method_decl = [ "pub" ] [ receiver_mode ] "fn" fn_sig fn_body, with no attribute: the
    // grammar gives an attribute to an item and to a struct member only.
    [[nodiscard]] Parsed<MemberId> parse_impl_method() {
        const Token first = cursor_.peek();
        const bool pub = first.kind == Kind::kw_pub;
        if (pub) {
            cursor_.advance();
        }
        const std::optional<Receiver> receiver = take_receiver();
        if (!receiver) {
            return report(Problem::unexpected_token, cursor_.peek(), "a method");
        }
        return parse_method(first.begin, AttributeListId{}, pub, *receiver);
    }

    // ----- Paths -----

    // path = IDENT { "." IDENT }
    [[nodiscard]] Parsed<Path> parse_path(PathEnd end) {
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
    [[nodiscard]] Parsed<TypeId> parse_type() {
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
    [[nodiscard]] Parsed<TypeId> parse_leaf_type(const Token& first) {
        if (first.kind == Kind::error) {
            cursor_.advance();
            return tree_.add(TypeNode{.span = token_range(first), .data = ErrorType{}});
        }
        return report(Problem::unexpected_token, first, kExpectedType);
    }

    // The node of a named type with its arguments, which are the elements gathered so far.
    [[nodiscard]] TypeId make_named_type(std::uint32_t begin, const Path& path,
                                         std::span<const TypeId> type_args) {
        return tree_.add(TypeNode{
            .span = range_from(begin),
            .data = NamedType{.path = path, .type_args = tree_.add_list<TypeArgKind>(type_args)}});
    }

    // The rest of an array type after its element: ";" expr "]".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<TypeId> finish_array_type(std::uint32_t begin, TypeId element) {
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
    [[nodiscard]] Parsed<ExprId> parse_expression(StructLiterals literals) {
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
    [[nodiscard]] Parsed<ExprId> parse_binary(StructLiterals literals) {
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

    // What the loop of parse_binary does next, after an operand.
    enum class BinaryStep : std::uint8_t { finished, failed, operator_waits, catch_waits };

    // The part of a turn of the loop of parse_binary that reads no operand, so that its frame is
    // gone when the operand is parsed. At the token after an operand: the end of the expression
    // (the waiting operators are built, the result is the operand), an error, or an infix operator.
    // The operator has the operands that bind at least as tight built, is consumed, and waits in
    // the first free place of the stack, which parse_binary then takes in (operator_waits) or hands
    // to parse_catch_head first (catch_waits, a catch, whose block handler may complete it).
    [[nodiscard]] BinaryStep binary_step(PendingOperators& pending, ExprId& operand,
                                         bool closed_by_block) {
        const Token token = cursor_.peek();
        const std::optional<Infix> infix = infix_of(token.kind);
        if (!infix) {
            operand = reduce_all(pending, operand);
            return BinaryStep::finished;
        }
        if (closed_by_block && infix->level > Precedence::fallback) {
            static_cast<void>(
                report(Problem::unexpected_token, token,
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
    [[nodiscard]] ExprId combine(const Pending& waiting, ExprId rhs) {
        const LocalSpan span{.begin = tree_.expr(waiting.lhs).span.begin,
                             .end = tree_.expr(rhs).span.end};
        if (waiting.infix.op) {
            return tree_.add(
                ExprNode{.span = span,
                         .data = Binary{.op = *waiting.infix.op, .lhs = waiting.lhs, .rhs = rhs}});
        }
        return tree_.add(ExprNode{
            .span = span,
            .data = CatchExpr{.lhs = waiting.lhs, .capture = waiting.capture, .handler = rhs}});
    }

    // Builds the nodes of the waiting operators that bind at least as tight as the operator at the
    // token, and returns the operand that results. A comparison that meets a waiting comparison is
    // reported at the token: comparisons do not chain.
    [[nodiscard]] Parsed<ExprId> reduce_for(PendingOperators& pending, ExprId operand,
                                            const Infix& next, const Token& token) {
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
    [[nodiscard]] ExprId reduce_all(PendingOperators& pending, ExprId operand) {
        while (pending.size > 0) {
            --pending.size;
            operand = combine(pending.entries.at(pending.size), operand);
        }
        return operand;
    }

    // catch_capture = "|" IDENT "|", after the catch, or nothing.
    [[nodiscard]] Parsed<std::optional<LocalSpan>> parse_catch_capture() {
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
    [[nodiscard]] Parsed<std::optional<ExprId>> parse_catch_head(Pending& waiting) {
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
    [[nodiscard]] Parsed<ExprId> parse_block_expression() {
        const Parsed<StmtId> block = parse_block();
        if (!block) {
            return stop();
        }
        return tree_.add(
            ExprNode{.span = tree_.stmt(*block).span, .data = BlockExpr{.block = *block}});
    }

    // unary_expr = ( "-" | "!" ) unary_expr | postfix_expr. The operand of a prefix operator is a
    // level of nesting, so the guard of DepthSite::prefix is taken after the operator is seen.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_unary(StructLiterals literals) {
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
    [[nodiscard]] ExprId make_unary(std::uint32_t begin, UnaryOp op, ExprId operand) {
        return tree_.add(
            ExprNode{.span = range_from(begin), .data = Unary{.op = op, .operand = operand}});
    }

    // postfix_expr = primary { suffix }. A loop: each suffix wraps what came before.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_postfix(StructLiterals literals) {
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
    [[nodiscard]] Parsed<ExprId> parse_suffix(std::uint32_t begin, ExprId base) {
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
    [[nodiscard]] Parsed<ExprId> parse_call(std::uint32_t begin, ExprId callee) {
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
    [[nodiscard]] Parsed<ExprId> finish_call(std::uint32_t begin, ExprId callee,
                                             std::span<const ExprId> arguments) {
        if (!expect(Kind::r_paren, "`,` or `)`")) {
            return stop();
        }
        return tree_.add(ExprNode{
            .span = range_from(begin),
            .data = Call{.callee = callee, .args = tree_.add_list<CallArgKind>(arguments)}});
    }

    // "[" subscript "]". At "[".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_index(std::uint32_t begin, ExprId base) {
        cursor_.advance();
        const Parsed<Subscript> subscript = parse_subscript();
        if (!subscript || !expect(Kind::r_bracket, "`]`")) {
            return stop();
        }
        return tree_.add(ExprNode{.span = range_from(begin),
                                  .data = Index{.base = base, .subscript = *subscript}});
    }

    // subscript = [ bound ] ".." [ bound ] | bound. A second ".." is left for the "]" to reject.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<Subscript> parse_subscript() {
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
    [[nodiscard]] Parsed<SubscriptBound> parse_bound() {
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
    [[nodiscard]] Parsed<ExprId> parse_member(std::uint32_t begin, ExprId base) {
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
    [[nodiscard]] Parsed<ExprId> parse_primary(StructLiterals literals) {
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
    [[nodiscard]] Parsed<ExprId> parse_leaf_primary(const Token& first) {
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
    [[nodiscard]] Parsed<ExprId> parse_context_case() {
        const Token dot = cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        return tree_.add(ExprNode{.span = range_from(dot.begin),
                                  .data = ContextCase{.name = token_range(*name)}});
    }

    // A path, which is a struct literal when "{" follows it where a struct literal may be. At the
    // first name.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_path_or_struct_literal(StructLiterals literals) {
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

    [[nodiscard]] ExprId make_path_expr(std::uint32_t begin, const Path& path) {
        return tree_.add(ExprNode{.span = range_from(begin), .data = PathExpr{.path = path}});
    }

    // struct_literal = path "{" [ field_init { list_sep field_init } [ list_sep ] ] "}", after the
    // path. list_sep is a comma or a line break. At "{".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_struct_literal(std::uint32_t begin, const Path& path) {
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
    [[nodiscard]] Parsed<Token> parse_field_label() {
        const Parsed<Token> name = expect_name();
        if (!name || !expect(Kind::colon, "`:`")) {
            return stop();
        }
        return name;
    }

    // The "}" of a struct literal and its node, which holds the fields gathered.
    [[nodiscard]] Parsed<ExprId> finish_struct_literal(std::uint32_t begin, const Path& path,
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
    [[nodiscard]] Parsed<ExprId> parse_paren() {
        const std::uint32_t begin = cursor_.advance().begin;
        const Parsed<ExprId> inner = parse_expression(StructLiterals::allowed);
        if (!inner || !consume(Kind::r_paren, "`)`")) {
            return stop();
        }
        return make_paren(begin, *inner);
    }

    [[nodiscard]] ExprId make_paren(std::uint32_t begin, ExprId inner) {
        return tree_.add(ExprNode{.span = range_from(begin), .data = Paren{.inner = inner}});
    }

    // array_literal = "[" [ element { "," element } [ "," ] ] "]", element = expr | ".." expr. At
    // "[".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_array_literal() {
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
    [[nodiscard]] bool take_spread() {
        const bool spread = cursor_.peek().kind == Kind::dot_dot;
        if (spread) {
            cursor_.advance();
        }
        return spread;
    }

    // A comma that separates the elements of a list: whether there was one.
    [[nodiscard]] bool take_comma() {
        if (cursor_.peek().kind != Kind::comma) {
            return false;
        }
        cursor_.advance();
        return true;
    }

    // The "]" of an array literal and its node, which holds the elements gathered.
    [[nodiscard]] Parsed<ExprId> finish_array_literal(std::uint32_t begin,
                                                      std::span<const ArrayElement> elements) {
        if (!expect(Kind::r_bracket, "`,` or `]`")) {
            return stop();
        }
        return tree_.add(
            ExprNode{.span = range_from(begin),
                     .data = ArrayLiteral{.elements = tree_.add_list<ArrayElementKind>(elements)}});
    }

    // ----- Match and patterns -----

    // match_expr = "match" expr "{" [ arm { list_sep arm } [ list_sep ] ] "}", list_sep being a
    // comma or a line break. At "match". The head is an expression in which a struct literal is
    // forbidden (the head restriction), so the "{" after it opens the body. The arms are read in a
    // loop, so a match of any number of arms opens no level of its own: the expressions and blocks
    // of the arms are the levels, and each takes its guard.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<ExprId> parse_match() {
        const std::uint32_t begin = cursor_.advance().begin;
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
        return finish_match(begin, *scrutinee, arms.elements());
    }

    // What follows an arm: a comma or a line break, which is consumed, or the "}" that ends the
    // match. False after the report of anything else.
    [[nodiscard]] bool take_arm_separator() {
        const Token separator = cursor_.peek();
        if (separator.kind == Kind::comma || separator.kind == Kind::nl) {
            cursor_.advance();
            return true;
        }
        if (separator.kind != Kind::r_brace) {
            static_cast<void>(
                report(Problem::unexpected_token, separator, "`,`, a line break or `}`"));
            return false;
        }
        return true;
    }

    // The "}" of a match and its node, which holds the arms gathered.
    [[nodiscard]] ExprId finish_match(std::uint32_t begin, ExprId scrutinee,
                                      std::span<const Arm> arms) {
        cursor_.advance();
        return tree_.add(
            ExprNode{.span = range_from(begin),
                     .data = Match{.scrutinee = scrutinee, .arms = tree_.add_list<ArmKind>(arms)}});
    }

    // arm = pattern "=>" ( expr | block ). A block body is a BlockExpr. A struct literal is allowed
    // in the body: the body is not part of a head.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<Arm> parse_arm() {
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
    [[nodiscard]] Parsed<PatternId> parse_pattern() {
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
    [[nodiscard]] Parsed<PatternId> parse_leaf_pattern(const Token& first) {
        switch (first.kind) {
            case Kind::underscore:
                cursor_.advance();
                return tree_.add(
                    PatternNode{.span = token_range(first), .data = WildcardPattern{}});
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
    [[nodiscard]] Parsed<PatternId> parse_case_pattern(std::uint32_t begin) {
        const bool leading_dot = cursor_.peek().kind == Kind::dot;
        const Parsed<Path> path =
            leading_dot ? parse_context_case_path() : parse_path(PathEnd::whole);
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
    [[nodiscard]] Parsed<Path> parse_context_case_path() {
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
    [[nodiscard]] Parsed<PatternListId> parse_pattern_payload() {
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

    // ----- Statements -----

    // block = "{" [ statement { NL statement } ] "}". At "{". A block is a level of nesting, so the
    // guard of DepthSite::block is here, and a block in a block takes one more.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_block() {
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
    [[nodiscard]] StmtId finish_block(std::uint32_t begin, std::span<const StmtId> statements) {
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
    [[nodiscard]] bool parse_block_step(Gathered<StmtId>& statements) {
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
    [[nodiscard]] bool pass_block_step(const Token& first) {
        if (first.kind == Kind::nl) {
            cursor_.advance();
            return true;
        }
        static_cast<void>(report_unclosed_body());
        return false;
    }

    // The region that starts at a token, which the failed statement that starts there is rolled
    // back to.
    [[nodiscard]] Region region_at(const Token& first) const {
        return Region{.first_index = cursor_.index(),
                      .begin = first.begin,
                      .mark = tree_.mark(),
                      .skipped_before = tokens_skipped_};
    }

    // What follows a statement that was parsed: the statement is kept, and a line break or the
    // closing brace of the block must follow it. Anything else is recovered from a region that
    // starts at the token that follows the statement.
    [[nodiscard]] bool end_statement(Gathered<StmtId>& statements, StmtId statement,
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
    [[nodiscard]] bool recover_statement(Gathered<StmtId>& statements, const Region& region) {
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
    [[nodiscard]] Parsed<StmtId> parse_statement() {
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
    [[nodiscard]] Parsed<StmtId> parse_binding(const Token& first) {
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
            .data =
                Binding{.kind = first.kind == Kind::kw_let ? BindingKind::let : BindingKind::var,
                        .name = token_range(*name),
                        .type = *type,
                        .init = *init}});
    }

    // The constant of a block: const_binding, as a statement. At "const".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_const_statement(std::uint32_t begin) {
        const Parsed<ConstParts> parts = parse_const_binding();
        if (!parts) {
            return stop();
        }
        return tree_.add(StmtNode{
            .span = range_from(begin),
            .data = ConstStmt{.name = parts->name, .type = parts->type, .init = parts->init}});
    }

    // discard_stmt = "_" "=" expr. At "_".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_discard(const Token& first) {
        cursor_.advance();
        if (!expect(Kind::equal, "`=`")) {
            return stop();
        }
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        return tree_.add(
            StmtNode{.span = range_from(first.begin), .data = Discard{.expr = *value}});
    }

    // return_stmt = "return" [ expr ]. A bare return is followed by a line break or "}". At
    // "return".
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_return(const Token& first) {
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
    [[nodiscard]] Parsed<StmtId> parse_throw(const Token& first) {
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
    [[nodiscard]] Parsed<StmtId> parse_if() {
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
    [[nodiscard]] StmtId make_if_chain(std::span<const IfPart> chain,
                                       std::optional<StmtId> last_else) {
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
    [[nodiscard]] Parsed<IfPart> parse_if_part() {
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
    [[nodiscard]] Parsed<StmtId> parse_else_block() {
        const Token next = cursor_.peek();
        if (next.kind != Kind::l_brace) {
            return report(Problem::unexpected_token, next, "`if` or `{`");
        }
        return parse_block();
    }

    // for_stmt = "for" ( IDENT | "_" ) "in" expr ".." expr block. At "for". The two expressions are
    // the head: a struct literal is forbidden in both.
    // NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_for() {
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

    // The part of a for before its first expression: "for", the name or "_", and "in".
    struct ForHead {
        std::uint32_t begin{};
        Token binding;
    };

    [[nodiscard]] Parsed<ForHead> parse_for_head() {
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

    [[nodiscard]] StmtId make_for(const ForHead& head, ExprId from, ExprId to, StmtId body) {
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
    [[nodiscard]] Parsed<StmtId> parse_expression_statement(const Token& first) {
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
    [[nodiscard]] bool take_assignment_operator(ExprId place, std::uint64_t error_operands_before) {
        const Token op_token = cursor_.advance();
        if (is_place(place)) {
            return true;
        }
        static_cast<void>(error_operands_ != error_operands_before
                              ? fail_silently()
                              : report(Problem::not_a_place, op_token));
        return false;
    }

    [[nodiscard]] StmtId make_assignment(std::uint32_t begin, ExprId place, AssignOp op,
                                         ExprId value) {
        return tree_.add(StmtNode{.span = range_from(begin),
                                  .data = Assignment{.place = place, .op = op, .value = value}});
    }

    // The end of a statement that is an expression and no assignment: a line break or "}" must
    // follow, and the expression must be a call.
    [[nodiscard]] Parsed<StmtId> end_expression_statement(const Token& first, ExprId expression,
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
    [[nodiscard]] bool is_place(ExprId expression) const noexcept {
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
    [[nodiscard]] bool is_call_statement(ExprId expression) const noexcept {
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

    std::string_view text_;
    FileId file_;
    Cursor cursor_;
    // The tokens with the questions of parser_recovery.hpp.
    RecoveryTokens tokens_;
    SyntaxTree tree_;
    std::reference_wrapper<DiagnosticList> diagnostics_;
    DepthState depth_;
    // The stacks on which lists are gathered, one for each element type (see Gathered).
    std::vector<Span> scratch_segments_;
    std::vector<TypeId> scratch_types_;
    std::vector<ImportItem> scratch_items_;
    std::vector<ExprId> scratch_exprs_;
    std::vector<ArrayElement> scratch_elements_;
    std::vector<FieldInit> scratch_fields_;
    std::vector<Param> scratch_params_;
    std::vector<GenericParam> scratch_generics_;
    std::vector<Path> scratch_constraints_;
    std::vector<StmtId> scratch_stmts_;
    std::vector<Arm> scratch_arms_;
    std::vector<PatternId> scratch_patterns_;
    std::vector<IfPart> scratch_ifs_;
    std::vector<Attribute> scratch_attributes_;
    std::vector<AttrArg> scratch_attr_args_;
    std::vector<MemberId> scratch_members_;
    std::vector<EnumCase> scratch_cases_;
    std::vector<SigId> scratch_sigs_;
    std::uint64_t tokens_skipped_ = 0;
    std::uint64_t rolled_back_ = 0;
    std::uint64_t error_regions_ = 0;
    std::uint64_t silent_regions_ = 0;
    // Recovery: the scanner that finds where a region ends, how the last failure ends, and what the
    // parser is directly inside.
    RegionScanner scanner_;
    FailureKind failure_ = FailureKind::skip;
    Body body_ = Body::none;
    // What the parser was inside at the last failure: the scan of the region depends on it.
    Body failed_body_ = Body::none;
    // Set when a diagnostic was reported at the end of the file, so no second one comes there.
    bool eof_reported_ = false;
    // Set from an error region at the item level to the next line break that the item loop takes:
    // an item that starts where a token starts one needs no line break before it.
    bool lenient_items_ = false;
    // The malformed tokens that stood for an operand so far: a statement that held one is not
    // reported as an expression statement that is no call, or as an assignment to a non-place.
    std::uint64_t error_operands_ = 0;
};

}  // namespace

std::expected<ParseResult, SourceError> parse(const SourceMap& map, FileId file,
                                              std::size_t max_diagnostics) {
    const std::expected<std::string_view, SourceError> text = map.text(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    // The lexical diagnostics, then the syntax ones, in one list with one limit.
    DiagnosticList diagnostics{max_diagnostics};
    const std::expected<LexResult, SourceError> lexed =
        lex_into(map, file, LexOptions{}.recovery, diagnostics);
    if (!lexed) {
        return std::unexpected(lexed.error());
    }
    Outcome outcome = Parser{*text, lexed->tokens, file, diagnostics}.run();

    // Stably sorted by begin offset, so an equal offset keeps the lexical one first. The parser can
    // find one before an earlier offset: an NX0103 after the errors inside its statement.
    diagnostics.sort_by_offset();
    return ParseResult{.tree = std::move(outcome.tree),
                       .diagnostics = std::move(diagnostics).take(),
                       .lex_stats = lexed->stats,
                       .parse_stats = outcome.stats};
}

}  // namespace nex
