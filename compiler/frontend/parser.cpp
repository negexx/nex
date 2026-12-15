#include "frontend/parser.hpp"

#include "frontend/lexer.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

namespace {

using Kind = TokenKind;

// A syntax error has been reported, and the parse unwinds to the item loop, which skips the rest of
// the file (until recovery exists, step 10 of the slice 3 plan). It holds nothing: the diagnostic
// is already in the list.
struct Stop {};

// The result of a parsing function: what it parsed, or that an error was reported.
template <typename T> using Parsed = std::expected<T, Stop>;

[[nodiscard]] constexpr std::unexpected<Stop> stop() noexcept {
    return std::unexpected<Stop>{Stop{}};
}

// What kind of problem report describes. Each has one code.
enum class Problem { unexpected_token, nesting_too_deep };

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

// What a parse of the tokens gives, before parse merges the lexical diagnostics in.
struct Outcome {
    SyntaxTree tree;
    std::vector<Diagnostic> diagnostics;
    ParseStats stats;
};

// A recursive descent parser for the grammar of the reference, as far as this step has it: the
// source file, imports, type aliases, types and, for an array length, a stub expression.
//
// A function takes a DepthGuard where a level of nesting opens, and each recursive function
// carries the misc-no-recursion suppression line that cpp-style.md lists. The convention is in
// parser_depth.hpp.
class Parser {
public:
    Parser(std::string_view text, std::span<const Token> tokens, FileId file)
        : text_{text}, file_{file}, cursor_{tokens}, tree_{file} {}

    // Parses the whole file. The first syntax error is reported, and the rest of the file, from the
    // first token that no completed item holds, becomes one error declaration.
    [[nodiscard]] Outcome run() {
        while (true) {
            const Token first = cursor_.peek();
            if (first.kind == Kind::eof) {
                break;
            }
            const std::size_t first_index = cursor_.index();
            const SyntaxTree::Mark mark = tree_.mark();
            const Parsed<DeclId> item = parse_item();
            if (!item) {
                // The failed item's nodes are removed: the error declaration stands for them.
                rolled_back_ += tree_.rollback(mark);
                skip_rest_of_file(first_index, first.begin);
                break;
            }
            tree_.add_item(*item);
            // Items are separated by one line break, which the lexer emits only where a line ends
            // an item. A break is never last in the file, so the end of the file needs none.
            const Token next = cursor_.peek();
            if (next.kind == Kind::eof) {
                break;
            }
            if (next.kind != Kind::nl) {
                static_cast<void>(
                    report(Problem::unexpected_token, next, "a line break or the end of the file"));
                skip_rest_of_file(cursor_.index(), next.begin);
                break;
            }
            cursor_.advance();
        }
        const ParseStats stats{.cursor_steps = cursor_.steps(),
                               .nodes_created = nodes_created(),
                               .tokens_skipped = tokens_skipped_};
        return Outcome{
            .tree = std::move(tree_), .diagnostics = std::move(diagnostics_), .stats = stats};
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

    // The nodes in the tree and those that a rollback removed.
    [[nodiscard]] std::uint64_t nodes_created() const noexcept {
        return tree_.node_count() + rolled_back_;
    }

    // How a token reads in a message: the spelling of a keyword or punctuation token, the kind of
    // thing for a name, a literal or a malformed run (whose bytes may not be valid UTF-8).
    [[nodiscard]] std::string describe(const Token& token) const {
        switch (token.kind) {
            case Kind::ident:
                return "a name";
            case Kind::int_lit:
            case Kind::float_lit:
            case Kind::string_lit:
                return "a literal";
            case Kind::nl:
                return "a line break";
            case Kind::eof:
                return "the end of the file";
            case Kind::error:
                return "a malformed token";
            default:
                return std::format("`{}`", text_.substr(token.begin, token.end - token.begin));
        }
    }

    // The one place that makes a syntax diagnostic: its code from the problem, at the token. For
    // unexpected_token, expected says what the grammar wanted there. Returns the failure to hand
    // up.
    [[nodiscard]] std::unexpected<Stop> report(Problem problem, const Token& token,
                                               std::string_view expected = {}) {
        const bool too_deep = problem == Problem::nesting_too_deep;
        std::string message = too_deep
                                  ? std::format("nesting too deep: more than {} levels", kMaxDepth)
                                  : std::format("expected {}, found {}", expected, describe(token));
        diagnostics_.push_back(Diagnostic{.code = too_deep ? kNestingTooDeep : kUnexpectedToken,
                                          .severity = Severity::error,
                                          .message = std::move(message),
                                          .primary = token_span(token),
                                          .related = {},
                                          .help = std::nullopt});
        return stop();
    }

    // Consumes a token of the kind, or reports that what was wanted is missing.
    [[nodiscard]] Parsed<Token> expect(Kind kind, std::string_view what) {
        const Token token = cursor_.peek();
        if (token.kind != kind) {
            return report(Problem::unexpected_token, token, what);
        }
        return cursor_.advance();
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

    // Until recovery exists: the failed item, or the token that no item could follow, and
    // everything after it, is one error declaration up to the last token before the eof. The
    // tokens from first_index on are skipped, those that the failed item had read included. The
    // span begins at begin_offset, which is that token's own begin, or the begin of the = that a
    // split left. first_index is before the eof: an item starts at a token, and a separator error
    // is at a token that is not the eof.
    void skip_rest_of_file(std::size_t first_index, std::uint32_t begin_offset) {
        const Token last = cursor_.token_at(cursor_.eof_index() - 1);
        tokens_skipped_ = cursor_.eof_index() - first_index;
        while (cursor_.advance().kind != Kind::eof) {
        }
        const Span span{.file = file_, .begin = begin_offset, .end = last.end};
        tree_.add_item(tree_.add(DeclNode{.span = span, .data = ErrorDecl{}}));
    }

    // ----- Items -----

    // item = [ "pub" ] ( import_decl | type_decl ) in this step.
    [[nodiscard]] Parsed<DeclId> parse_item() {
        const Token first = cursor_.peek();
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
            default:
                return report(Problem::unexpected_token, head, "an item");
        }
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
            const Parsed<Token> name = expect(Kind::ident, "a name");
            if (!name) {
                return stop();
            }
            tail = ImportAlias{.name = token_span(*name)};
        } else if (next.kind == Kind::dot) {
            // The path stopped before this dot only because a { follows it.
            cursor_.advance();
            const Parsed<ImportList> list = parse_import_list();
            if (!list) {
                return stop();
            }
            tail = *list;
        }
        return tree_.add(DeclNode{.span = span_from(begin),
                                  .data = ImportDecl{.pub = pub, .path = *path, .tail = tail}});
    }

    // import_list = "{" import_item { "," import_item } [ "," ] "}". The "." is consumed.
    [[nodiscard]] Parsed<ImportList> parse_import_list() {
        if (!expect(Kind::l_brace, "`{`")) {
            return stop();
        }
        Gathered<ImportItem> items{scratch_items_};
        while (true) {
            const Parsed<Token> name = expect(Kind::ident, "a name");
            if (!name) {
                return stop();
            }
            ImportItem item{.name = token_span(*name), .alias = std::nullopt};
            if (cursor_.peek().kind == Kind::kw_as) {
                cursor_.advance();
                const Parsed<Token> alias = expect(Kind::ident, "a name");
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
        const Parsed<Token> name = expect(Kind::ident, "a name");
        if (!name || !expect(Kind::equal, "`=`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        return tree_.add(
            DeclNode{.span = span_from(begin),
                     .data = TypeAlias{.pub = pub, .name = token_span(*name), .type = *type}});
    }

    // ----- Paths -----

    // path = IDENT { "." IDENT }
    [[nodiscard]] Parsed<Path> parse_path(PathEnd end) {
        const Parsed<Token> first = expect(Kind::ident, "a name");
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
            const Parsed<Token> segment = expect(Kind::ident, "a name");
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
        if (first.kind == Kind::l_bracket) {
            cursor_.advance();
            const Parsed<TypeId> element = parse_type();
            if (!element) {
                return stop();
            }
            return finish_array_type(first.begin, *element);
        }
        if (first.kind != Kind::ident) {
            return report(Problem::unexpected_token, first, "a type");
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
        return tree_.add(TypeNode{
            .span = span_from(first.begin),
            .data = NamedType{.path = *path,
                              .type_args = tree_.add_list<TypeArgKind>(type_args.elements())}});
    }

    // The rest of an array type after its element: ";" expr "]".
    [[nodiscard]] Parsed<TypeId> finish_array_type(std::uint32_t begin, TypeId element) {
        if (!expect(Kind::semicolon, "`;`")) {
            return stop();
        }
        const Parsed<ExprId> length = parse_expression();
        if (!length) {
            return stop();
        }
        if (!expect(Kind::r_bracket, "`]`")) {
            return stop();
        }
        return tree_.add(TypeNode{.span = span_from(begin),
                                  .data = ArrayType{.element = element, .length = *length}});
    }

    // ----- Expressions -----

    // The entry point for an expression. This step has a stub that reads a literal or a path, which
    // is enough for an array length. Step 5 of the slice 3 plan replaces this one function with the
    // Pratt parser, and nothing that calls it changes.
    [[nodiscard]] Parsed<ExprId> parse_expression() {
        const Token first = cursor_.peek();
        if (const std::optional<LiteralKind> kind = literal_kind(first.kind)) {
            cursor_.advance();
            return tree_.add(ExprNode{.span = token_span(first), .data = Literal{.kind = *kind}});
        }
        if (first.kind != Kind::ident) {
            return report(Problem::unexpected_token, first, "an expression");
        }
        const Parsed<Path> path = parse_path(PathEnd::whole);
        if (!path) {
            return stop();
        }
        return tree_.add(ExprNode{.span = span_from(first.begin), .data = PathExpr{.path = *path}});
    }

    std::string_view text_;
    FileId file_;
    Cursor cursor_;
    SyntaxTree tree_;
    std::vector<Diagnostic> diagnostics_;
    DepthState depth_;
    // The stacks on which lists are gathered, one for each element type (see Gathered).
    std::vector<Span> scratch_segments_;
    std::vector<TypeId> scratch_types_;
    std::vector<ImportItem> scratch_items_;
    std::uint64_t tokens_skipped_ = 0;
    std::uint64_t rolled_back_ = 0;
};

// The begin offset of a diagnostic, for the merge: every diagnostic of this slice has a span.
[[nodiscard]] constexpr std::uint32_t begin_offset(const Diagnostic& diagnostic) noexcept {
    const Span* span = std::get_if<Span>(&diagnostic.primary);
    return span != nullptr ? span->begin : 0;
}

}  // namespace

std::expected<ParseResult, SourceError> parse(const SourceMap& map, FileId file) {
    const std::expected<std::string_view, SourceError> text = map.text(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    std::expected<LexResult, SourceError> lexed = lex(map, file);
    if (!lexed) {
        return std::unexpected(lexed.error());
    }
    Outcome outcome = Parser{*text, lexed->tokens, file}.run();

    // The lexical diagnostics, then the syntax ones, stably sorted by begin offset, so an equal
    // offset keeps the lexical one first.
    std::vector<Diagnostic> diagnostics = std::move(lexed->diagnostics);
    diagnostics.insert(diagnostics.end(), std::make_move_iterator(outcome.diagnostics.begin()),
                       std::make_move_iterator(outcome.diagnostics.end()));
    std::ranges::stable_sort(diagnostics, {}, begin_offset);

    return ParseResult{.tree = std::move(outcome.tree),
                       .diagnostics = std::move(diagnostics),
                       .lex_stats = lexed->stats,
                       .parse_stats = outcome.stats};
}

}  // namespace nex
