#include "frontend/parser.hpp"

#include "frontend/detail/parser.hpp"
// The six area headers hold the definitions of the parser's members, which detail/parser.hpp
// only declares: without them the program does not link. No name in this file comes from them,
// so each is kept by hand.
#include "frontend/detail/parser_expressions.hpp"  // IWYU pragma: keep
#include "frontend/detail/parser_items.hpp"        // IWYU pragma: keep
#include "frontend/detail/parser_members.hpp"      // IWYU pragma: keep
#include "frontend/detail/parser_patterns.hpp"     // IWYU pragma: keep
#include "frontend/detail/parser_state.hpp"
#include "frontend/detail/parser_statements.hpp"  // IWYU pragma: keep
#include "frontend/detail/parser_types.hpp"       // IWYU pragma: keep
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
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace nex {
namespace detail {

namespace {

// The message of an expression statement that is not a call (NX0103): the forms the reference
// allows for one.
constexpr std::string_view kExpressionStatementMessage =
    "an expression statement must be a call, a call followed by `?` or `catch`, or a `match`";

}  // namespace

// Parses the whole file: the items one after the other, each with the recovery of a syntax
// error in it (recover_region), until the end of the file.
inline Outcome Parser::run() {
    while (parse_next_item()) {
    }
    const ParseStats stats{.cursor_steps = cursor_.steps(),
                           .nodes_created = nodes_created(),
                           .tokens_skipped = tokens_skipped_,
                           .error_regions = error_regions_,
                           .silent_regions = silent_regions_};
    return Outcome{.tree = std::move(tree_), .stats = stats};
}

// How a token reads in a message: the spelling of a keyword or punctuation token, the kind of
// thing for a name or a literal. A malformed token (whose bytes may not be valid UTF-8) is
// never described: no syntax diagnostic is made at one, its NX0101 is the diagnostic.
inline std::string Parser::describe(const Token& token, bool item_start) const {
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

// The failure that a problem at the token at the cursor is: the end of the file, a token that
// ends the open body where an operand is wanted (inside an open ( or [, the lexer emitted no
// line break before it), and an item at the start of a line wherever it is, end the body.
// Everything else is recovered by skipping, so a keyword used as a name (`let fn = 3`,
// `g(1 fn)`, `type: u8` on its own line) is a statement that is wrong, not a body that is not
// closed.
inline FailureKind Parser::failure_of(Problem problem, const Token& token,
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
inline std::unexpected<Stop> Parser::fail_silently() {
    failure_ = FailureKind::skip;
    failed_body_ = body_;
    return stop();
}

// The failure of a body that is not closed where an item or the end of the file comes: at the
// start of a statement or a member, or where an expression of the body cannot go on.
inline std::unexpected<Stop> Parser::report_unclosed_body() {
    const std::unexpected<Stop> failure =
        report(Problem::unexpected_token, cursor_.peek(), "`}`", true);
    failure_ = FailureKind::end_of_body;
    return failure;
}

// The one place that makes a syntax diagnostic: its code from the problem, at the token. For
// unexpected_token, expected says what the grammar wanted there. Returns the failure to hand
// up. No diagnostic is made at a malformed token (the lexer reported it), nor at the end of the
// file when one is there already, so a region has at most one diagnostic.
inline std::unexpected<Stop> Parser::report(Problem problem, const Token& token,
                                            std::string_view expected, bool ends_body) {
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
inline Diagnostic Parser::syntax_diagnostic(Problem problem, const Token& token,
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
inline bool Parser::parse_next_item() {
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
inline void Parser::report_separator(const Token& next, std::uint64_t regions_before,
                                     std::string_view wanted) {
    if (error_regions_ != regions_before && next.kind != Kind::eof) {
        ++silent_regions_;
        static_cast<void>(fail_silently());
        return;
    }
    static_cast<void>(report(Problem::unexpected_token, next, wanted));
}

inline void Parser::add_error_item(const LocalSpan& span) {
    tree_.add_item(tree_.add(DeclNode{.span = span, .data = ErrorDecl{}}));
}

// Recovers from the failure that was just reported: rolls the tree back to the region's mark,
// skips the tokens, and returns the span of the error node. The cursor ends at the first token
// that is not in the region. A failure that ends the body skips nothing: the region is what was
// consumed. The region has its first token, which is not a line break, and the span ends at the
// last of its tokens that is not a line break. After a region at the item level, the next item
// needs no line break before it, and a line break that ends the region is taken here.
inline LocalSpan Parser::recover_region(RegionKind kind, const Region& region) {
    rolled_back_ += tree_.rollback(region.mark);
    const std::size_t error_index = cursor_.index();
    std::size_t resume = error_index;
    if (failure_ == FailureKind::skip) {
        const RegionKind scanned = kind == RegionKind::item && failed_body_ == Body::module_brace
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
    while (end_index > region.first_index + 1 && cursor_.token_at(end_index - 1).kind == Kind::nl) {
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

}  // namespace detail

namespace {

// Nothing checks the ownership rules of a `drop` block until task 6.2, so each one is NX0102, at
// the word. From the finished tree: a block that recovery rolled back is not in it, so its region
// keeps its one diagnostic.
void report_drop_blocks(const SyntaxTree& tree, DiagnosticList& diagnostics) {
    constexpr std::string_view kWord = "drop";
    for (std::uint32_t index = 0; index < tree.member_count(); ++index) {
        const MemberNode& member = tree.member(MemberId{.index = index});
        if (!std::holds_alternative<DropBlock>(member.data)) {
            continue;
        }
        Span at = tree.span(member.span);
        at.end = at.begin + static_cast<std::uint32_t>(kWord.size());
        if (diagnostics.admit(at)) {
            diagnostics.add(Diagnostic{.code = kUnexpectedToken,
                                       .severity = Severity::error,
                                       .message = "a `drop` block is not accepted yet",
                                       .primary = at,
                                       .related = {},
                                       .help = std::nullopt});
        }
    }
}

}  // namespace

std::expected<ParseResult, SourceError> parse(const SourceMap& map, FileId file,
                                              std::size_t max_diagnostics, DropBlocks drop_blocks) {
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
    detail::Outcome outcome = detail::Parser{*text, lexed->tokens, file, diagnostics}.run();
    if (drop_blocks == DropBlocks::refused) {
        report_drop_blocks(outcome.tree, diagnostics);
    }

    // Stably sorted by begin offset, so an equal offset keeps the lexical one first. The parser can
    // find one before an earlier offset: an NX0103 after the errors inside its statement.
    diagnostics.sort_by_offset();
    return ParseResult{.tree = std::move(outcome.tree),
                       .diagnostics = std::move(diagnostics).take(),
                       .lex_stats = lexed->stats,
                       .parse_stats = outcome.stats};
}

}  // namespace nex
