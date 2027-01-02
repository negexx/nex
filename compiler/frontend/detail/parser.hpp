// The parser's class. parser.hpp is what the rest of the compiler includes; this header is for
// the files that define the parser's members.
#pragma once

#include "frontend/detail/parser_state.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/parser_recovery.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::detail {
// Private to the one translation unit, parser.cpp: with external linkage the parser is slower.
// NOLINTNEXTLINE(misc-anonymous-namespace-in-header): included by parser.cpp alone
namespace {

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

    // Defined in parser.cpp.
    [[nodiscard]] Outcome run();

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

    // Defined in parser.cpp.
    [[nodiscard]] std::string describe(const Token& token, bool item_start = false) const;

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

    // Defined in parser.cpp.
    [[nodiscard]] FailureKind failure_of(Problem problem, const Token& token,
                                         std::string_view expected) const noexcept;
    [[nodiscard]] std::unexpected<Stop> fail_silently();
    [[nodiscard]] std::unexpected<Stop> report_unclosed_body();
    [[nodiscard]] std::unexpected<Stop> report(Problem problem, const Token& token,
                                               std::string_view expected = {},
                                               bool ends_body = false);
    [[nodiscard]] Diagnostic syntax_diagnostic(Problem problem, const Token& token,
                                               std::string_view expected, bool ends_body) const;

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

    // Defined in parser.cpp.
    [[nodiscard]] bool parse_next_item();
    void report_separator(const Token& next, std::uint64_t regions_before, std::string_view wanted);
    void add_error_item(const LocalSpan& span);

    // Where a region starts: its first token, the offset that its span begins at (the begin of the
    // token, or of the = that a split >= left), what to roll the tree back to, and the tokens
    // skipped before it, which the rollback takes back.
    struct Region {
        std::size_t first_index = 0;
        std::uint32_t begin = 0;
        SyntaxTree::Mark mark;
        std::uint64_t skipped_before = 0;
    };

    // Defined in parser.cpp.
    [[nodiscard]] LocalSpan recover_region(RegionKind kind, const Region& region);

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

    // Defined in detail/parser_items.hpp.
    [[nodiscard]] Parsed<DeclId> parse_item();
    [[nodiscard]] Parsed<DeclId> parse_plain_item(const Token& first);
    [[nodiscard]] Parsed<DeclId> parse_import(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<ImportList> parse_import_list();
    [[nodiscard]] Parsed<DeclId> parse_type_alias(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<std::optional<TypeId>> parse_annotation();
    [[nodiscard]] Parsed<ConstParts> parse_const_binding();
    [[nodiscard]] Parsed<DeclId> parse_const(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<DeclId> parse_fn(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<FnId> parse_fn_declaration(bool pub);
    [[nodiscard]] Parsed<FnSignature> parse_fn_signature();
    [[nodiscard]] bool take_signature_token(Kind kind);
    [[nodiscard]] Parsed<FromClause> parse_from_clause();
    [[nodiscard]] Parsed<FnBody> parse_fn_body(std::string_view expected);
    [[nodiscard]] Parsed<GenericListId> parse_generics();
    [[nodiscard]] Parsed<ConstraintListId> parse_path_sum();
    [[nodiscard]] Parsed<GenericParam> parse_generic_param();
    [[nodiscard]] Parsed<ParamListId> parse_params();
    [[nodiscard]] Parsed<Param> parse_param();
    [[nodiscard]] Parsed<DeclId> parse_test(std::uint32_t begin);
    [[nodiscard]] Parsed<ExprId> parse_comptime_condition();
    [[nodiscard]] Parsed<DeclId> parse_comptime_item(std::uint32_t begin);
    [[nodiscard]] Parsed<AttributeListId> parse_attributes();
    [[nodiscard]] Parsed<Attribute> parse_attribute();
    [[nodiscard]] Parsed<AttrArgListId> parse_attribute_arguments();
    [[nodiscard]] Parsed<AttrArg> parse_attribute_argument();

    // Defined in detail/parser_members.hpp.
    [[nodiscard]] Parsed<TypeHead> parse_type_head();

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

    // Defined in detail/parser_members.hpp.
    [[nodiscard]] std::optional<Receiver> take_receiver();
    [[nodiscard]] std::optional<Receiver> receiver_of(const Token& token) const noexcept;
    [[nodiscard]] Parsed<DeclId> parse_struct(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<MemberId> parse_struct_member();
    [[nodiscard]] Parsed<MemberId> parse_drop_block(std::uint32_t begin);
    [[nodiscard]] Parsed<MemberId> parse_method(std::uint32_t begin, AttributeListId attributes,
                                                bool pub, Receiver receiver);
    [[nodiscard]] Parsed<DeclId> parse_enum(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<EnumCase> parse_enum_case();
    [[nodiscard]] Parsed<DeclId> parse_interface(std::uint32_t begin, bool pub);
    [[nodiscard]] Parsed<SigId> parse_method_sig();
    [[nodiscard]] Parsed<DeclId> parse_impl(std::uint32_t begin);
    [[nodiscard]] Parsed<MemberId> parse_impl_method();
    [[nodiscard]] bool starts_enum_method() noexcept;
    [[nodiscard]] Parsed<MemberId> parse_enum_method();
    [[nodiscard]] Parsed<MemberId> parse_method_decl(std::uint32_t begin,
                                                     AttributeListId attributes);

    // Defined in detail/parser_types.hpp.
    [[nodiscard]] Parsed<Path> parse_path(PathEnd end);
    [[nodiscard]] Parsed<TypeId> parse_type();
    [[nodiscard]] Parsed<TypeId> parse_leaf_type(const Token& first);
    [[nodiscard]] TypeId make_named_type(std::uint32_t begin, const Path& path,
                                         std::span<const TypeId> type_args);
    [[nodiscard]] Parsed<TypeId> finish_array_type(std::uint32_t begin, TypeId element);

    // Defined in detail/parser_expressions.hpp.
    [[nodiscard]] Parsed<ExprId> parse_expression(StructLiterals literals);
    [[nodiscard]] Parsed<ExprId> parse_binary(StructLiterals literals);

    // What the loop of parse_binary does next, after an operand.
    enum class BinaryStep : std::uint8_t { finished, failed, operator_waits, catch_waits };

    // Defined in detail/parser_expressions.hpp.
    [[nodiscard]] BinaryStep binary_step(PendingOperators& pending, ExprId& operand,
                                         bool closed_by_block);
    [[nodiscard]] ExprId combine(const Pending& waiting, ExprId rhs);
    [[nodiscard]] Parsed<ExprId> reduce_for(PendingOperators& pending, ExprId operand,
                                            const Infix& next, const Token& token);
    [[nodiscard]] ExprId reduce_all(PendingOperators& pending, ExprId operand);
    [[nodiscard]] Parsed<std::optional<LocalSpan>> parse_catch_capture();
    [[nodiscard]] Parsed<std::optional<ExprId>> parse_catch_head(Pending& waiting);
    [[nodiscard]] Parsed<ExprId> parse_block_expression();
    [[nodiscard]] Parsed<ExprId> parse_unary(StructLiterals literals);
    [[nodiscard]] ExprId make_unary(std::uint32_t begin, UnaryOp op, ExprId operand);
    [[nodiscard]] Parsed<ExprId> parse_postfix(StructLiterals literals);
    [[nodiscard]] Parsed<ExprId> parse_suffix(std::uint32_t begin, ExprId base);
    [[nodiscard]] Parsed<ExprId> parse_call(std::uint32_t begin, ExprId callee);
    [[nodiscard]] Parsed<ExprId> finish_call(std::uint32_t begin, ExprId callee,
                                             std::span<const CallArg> arguments);
    [[nodiscard]] bool take_mode_marker(const Token& word, AccessMode mode);
    [[nodiscard]] Parsed<ExprId> parse_index(std::uint32_t begin, ExprId base);
    [[nodiscard]] Parsed<Subscript> parse_subscript();
    [[nodiscard]] Parsed<SubscriptBound> parse_bound();
    [[nodiscard]] Parsed<ExprId> parse_member(std::uint32_t begin, ExprId base);
    [[nodiscard]] Parsed<ExprId> parse_primary(StructLiterals literals);
    [[nodiscard]] Parsed<ExprId> parse_leaf_primary(const Token& first);
    [[nodiscard]] Parsed<ExprId> parse_context_case();
    [[nodiscard]] Parsed<ExprId> parse_path_or_struct_literal(StructLiterals literals);
    [[nodiscard]] ExprId make_path_expr(std::uint32_t begin, const Path& path);
    [[nodiscard]] Parsed<ExprId> parse_struct_literal(std::uint32_t begin, const Path& path);
    [[nodiscard]] Parsed<Token> parse_field_label();
    [[nodiscard]] Parsed<ExprId> finish_struct_literal(std::uint32_t begin, const Path& path,
                                                       std::span<const FieldInit> fields);
    [[nodiscard]] Parsed<ExprId> parse_paren();
    [[nodiscard]] ExprId make_paren(std::uint32_t begin, ExprId inner);
    [[nodiscard]] Parsed<ExprId> parse_array_literal();
    [[nodiscard]] bool take_spread();
    [[nodiscard]] bool take_comma();
    [[nodiscard]] Parsed<ExprId> finish_array_literal(std::uint32_t begin,
                                                      std::span<const ArrayElement> elements);

    // Defined in detail/parser_patterns.hpp.
    [[nodiscard]] Parsed<ExprId> parse_match();
    [[nodiscard]] bool take_arm_separator();
    [[nodiscard]] std::optional<AccessMode> take_match_mode(const Token& word);
    [[nodiscard]] ExprId finish_match(std::uint32_t begin, ExprId scrutinee,
                                      std::optional<AccessMode> mode, std::span<const Arm> arms);
    [[nodiscard]] Parsed<Arm> parse_arm();
    [[nodiscard]] Parsed<PatternId> parse_pattern();
    [[nodiscard]] Parsed<PatternId> parse_leaf_pattern(const Token& first);
    [[nodiscard]] Parsed<PatternId> parse_case_pattern(std::uint32_t begin);
    [[nodiscard]] Parsed<Path> parse_context_case_path();
    [[nodiscard]] Parsed<PatternListId> parse_pattern_payload();

    // Defined in detail/parser_statements.hpp.
    [[nodiscard]] Parsed<StmtId> parse_block();
    [[nodiscard]] StmtId finish_block(std::uint32_t begin, std::span<const StmtId> statements);
    [[nodiscard]] bool parse_block_step(Gathered<StmtId>& statements);
    [[nodiscard]] bool pass_block_step(const Token& first);
    [[nodiscard]] Region region_at(const Token& first) const;
    [[nodiscard]] bool end_statement(Gathered<StmtId>& statements, StmtId statement,
                                     std::uint64_t regions_before);
    [[nodiscard]] bool recover_statement(Gathered<StmtId>& statements, const Region& region);
    [[nodiscard]] Parsed<StmtId> parse_statement();
    [[nodiscard]] Parsed<StmtId> parse_binding(const Token& first);
    [[nodiscard]] Parsed<StmtId> parse_const_statement(std::uint32_t begin);
    [[nodiscard]] Parsed<StmtId> parse_discard(const Token& first);
    [[nodiscard]] Parsed<StmtId> parse_return(const Token& first);
    [[nodiscard]] Parsed<StmtId> parse_throw(const Token& first);
    [[nodiscard]] Parsed<StmtId> parse_if();
    [[nodiscard]] StmtId make_if_chain(std::span<const IfPart> chain,
                                       std::optional<StmtId> last_else);
    [[nodiscard]] Parsed<IfPart> parse_if_part();
    [[nodiscard]] Parsed<StmtId> parse_else_block();
    [[nodiscard]] Parsed<StmtId> parse_for();

    // The part of a for before its first expression: "for", the name or "_", and "in".
    struct ForHead {
        std::uint32_t begin{};
        Token binding;
    };

    // Defined in detail/parser_statements.hpp.
    [[nodiscard]] Parsed<ForHead> parse_for_head();
    [[nodiscard]] StmtId make_for(const ForHead& head, ExprId from, ExprId to, StmtId body);
    [[nodiscard]] Parsed<StmtId> parse_expression_statement(const Token& first);
    [[nodiscard]] bool take_assignment_operator(ExprId place, std::uint64_t error_operands_before);
    [[nodiscard]] StmtId make_assignment(std::uint32_t begin, ExprId place, AssignOp op,
                                         ExprId value);
    [[nodiscard]] Parsed<StmtId> end_expression_statement(const Token& first, ExprId expression,
                                                          std::uint64_t error_operands_before);
    [[nodiscard]] bool is_place(ExprId expression) const noexcept;
    [[nodiscard]] bool is_call_statement(ExprId expression) const noexcept;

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
    std::vector<CallArg> scratch_call_args_;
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
}  // namespace nex::detail
