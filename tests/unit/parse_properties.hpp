// The properties that every parse of any text must have, as one function, analyse (slice 3, step 9,
// moved here at step 10c). generated_program_test.cpp checks them on generated programs and their
// mutants, and recovery_fuzz_test.cpp on random bytes and shuffled token soups, so that one
// definition holds the bounds and the checks.
//
// analyse parses a text twice with a parser that the caller gives (the real one, or a stub that
// breaks one property, to show that the check reports it) and returns every problem as a message:
//   - two parses agree: the same tree and the same diagnostics (the digests);
//   - the tree validates (validate_syntax), the diagnostics lie in the text on token boundaries
//     (validate_diagnostics), and the error nodes and the diagnostics of the recovery are
//     consistent (validate_recovery);
//   - the work is linear: at most kStepsPerToken cursor steps and kNodesPerToken nodes created for
//     each token, plus a constant, and the lexer's own counts are linear in the bytes and the
//     tokens; the recovery breaks of the lexer are no more than the line breaks of the text;
//   - progress: every error node (ErrorDecl, ErrorStmt) covers at least one token that is not a
//     line break, so there are no more error nodes than skipped tokens;
//   - the diagnostics are NX0101 to NX0104, in ascending order, and no more syntax diagnostics
//     than error regions;
//   - both renderers give a text that holds the code of the first diagnostic.
#pragma once

#include "file_text.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "repo_root.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"
#include "support/utf8.hpp"
#include "syntax_check.hpp"

#include <nlohmann/json-schema.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex_test {

// The bounds of the parser's own work, in units of tokens (the tokens of the lexer, the eof
// included). The step counter is linear in the tokens, each token being looked at a small fixed
// number of times; the bounds are a little above the largest ratio measured on these programs and
// their mutants (printed by the tests), plus a constant for tiny inputs. Step 10b re-measured them
// with recovery: the programs gave 4.00 steps and 0.71 nodes for a token at most, and the 10,000
// mutants 4.81 steps and 0.71 nodes at most (an error region scans its tokens once more, and a
// node of a rolled-back item is counted again).
constexpr std::uint64_t kStepsPerToken = 6;
constexpr std::uint64_t kNodesPerToken = 1;
constexpr std::uint64_t kWorkSlack = 64;
// The lexer's counts: scan steps at most this many times the bytes, and bracket operations at most
// the tokens, each plus the slack. The 2 for a byte is what the generated programs and their
// mutants of this file meet (a non-ASCII byte is read twice). It is not a bound on every valid
// text: step 14a measured 3.5 (binary chains) to 4.0 (call arguments) scan steps a byte on valid
// families, which scaling_test.cpp gates for growth only. Bytes that are not UTF-8 cost more: a
// malformed byte is read, then read by the UTF-8 adapter, then given an error token, up to 3.7 a
// byte in the fuzz of step 10c. So the fuzz, which feeds any bytes, may spend up to 4 for each byte
// inside a malformed (`error`) token and 2 for every other byte: still linear, and a quadratic
// lexer is far above it. A quote with no closing quote on its line looks to the end of the line for
// one, and the lexer then reads those bytes again, so they may cost 4 too (costly_bytes_of). A
// later quote would have closed it, so a line pays this once.
constexpr std::uint64_t kScanStepsPerByte = 2;
constexpr std::uint64_t kScanStepsPerMalformedByte = 4;

// Which bytes a text may have: the generated programs and their mutants (valid_text: the strict
// bound for every byte), or any bytes (malformed tokens get the higher bound).
enum class ScanBound { valid_text, any_bytes };

// ----- The properties -----

struct Analysis {
    std::vector<std::string> problems;
    std::vector<std::uint16_t> codes;
    std::string first_diagnostic;
    std::uint64_t tokens = 0;
    std::uint64_t steps = 0;
    std::uint64_t nodes = 0;
    std::uint64_t skipped = 0;
    std::uint64_t regions = 0;
    std::uint64_t bytes = 0;
    std::uint64_t scan_steps = 0;
    std::uint64_t error_nodes = 0;
    std::uint64_t recovery_breaks = 0;
    std::size_t items = 0;
};

// The ranges of the error declarations and error statements of the tree: the nodes that recovery
// makes.
[[nodiscard]] inline std::vector<nex::LocalSpan> error_node_ranges(const nex::SyntaxTree& tree) {
    std::vector<nex::LocalSpan> ranges;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        const nex::DeclNode& node = tree.decl(nex::DeclId{.index = index});
        if (std::holds_alternative<nex::ErrorDecl>(node.data)) {
            ranges.push_back(node.span);
        }
    }
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        const nex::StmtNode& node = tree.stmt(nex::StmtId{.index = index});
        if (std::holds_alternative<nex::ErrorStmt>(node.data)) {
            ranges.push_back(node.span);
        }
    }
    return ranges;
}

[[nodiscard]] inline std::uint64_t error_nodes_of(const nex::SyntaxTree& tree) {
    return error_node_ranges(tree).size();
}

// Every error node covers a token that is not a line break (and no end of file): a region that was
// entered always took its first token, and a node never begins at a line break.
inline void check_error_nodes(const nex::ParseResult& first, std::span<const nex::Token> tokens,
                              Analysis& analysis) {
    for (const nex::LocalSpan range : error_node_ranges(first.tree)) {
        auto token = std::ranges::lower_bound(tokens, range.begin, {}, &nex::Token::begin);
        bool covers = false;
        for (; !covers && token != tokens.end() && token->begin < range.end; ++token) {
            covers = token->kind != nex::TokenKind::nl && token->kind != nex::TokenKind::eof;
        }
        if (!covers) {
            analysis.problems.push_back(std::format(
                "the error node {}..{} covers no token but line breaks", range.begin, range.end));
        }
    }
}

// The line breaks of a text, as the lexer sees them: the LF bytes (a CR LF is one, ended by its
// LF). A CR that no LF follows is a malformed token, not a line break. The lexer's recovery breaks
// (rule R) are at most this many.
[[nodiscard]] inline std::uint64_t line_breaks_of(std::string_view text) noexcept {
    return static_cast<std::uint64_t>(std::ranges::count(text, '\n'));
}

inline void check_recovery_breaks(std::string_view text, const nex::LexStats& stats,
                                  Analysis& analysis) {
    if (stats.recovery_breaks > line_breaks_of(text)) {
        analysis.problems.push_back(std::format("{} recovery breaks for {} line breaks",
                                                stats.recovery_breaks, line_breaks_of(text)));
    }
}

inline void check_agreement(const nex::ParseResult& first, const nex::ParseResult& second,
                            Analysis& analysis) {
    if (digest(first.tree) != digest(second.tree)) {
        analysis.problems.emplace_back("two parses of the same text give different trees");
    }
    if (diagnostics_digest(first.diagnostics) != diagnostics_digest(second.diagnostics)) {
        analysis.problems.emplace_back("two parses of the same text give different diagnostics");
    }
}

inline void check_ranges(const nex::ParseResult& first, const Fixture& fixture,
                         std::span<const nex::Token> tokens, Analysis& analysis) {
    const std::string_view source = fixture.map.text(fixture.id).value();
    for (std::string& problem : validate_syntax(first.tree, source, tokens, fixture.id)) {
        analysis.problems.push_back("tree: " + std::move(problem));
    }
    for (std::string& problem : validate_diagnostics(source, tokens, first.diagnostics)) {
        analysis.problems.push_back("diagnostic: " + std::move(problem));
    }
    // The error nodes and the diagnostics of the recovery: disjoint nodes that stand for the tokens
    // counted as skipped, and each syntax diagnostic in or at the start of one, none at a
    // malformed token; and the inverse: each error node has a diagnostic, a malformed token, or is
    // a counted silent region.
    for (std::string& problem :
         validate_recovery(first.tree, tokens, first.diagnostics, first.parse_stats)) {
        analysis.problems.push_back("recovery: " + std::move(problem));
    }
}

inline void check_work(const nex::ParseResult& first, Analysis& analysis) {
    const nex::ParseStats& stats = first.parse_stats;
    if (stats.cursor_steps > (kStepsPerToken * analysis.tokens) + kWorkSlack) {
        analysis.problems.push_back(
            std::format("{} cursor steps for {} tokens", stats.cursor_steps, analysis.tokens));
    }
    if (stats.nodes_created > (kNodesPerToken * analysis.tokens) + kWorkSlack) {
        analysis.problems.push_back(
            std::format("{} nodes created for {} tokens", stats.nodes_created, analysis.tokens));
    }
    if (stats.tokens_skipped > analysis.tokens) {
        analysis.problems.emplace_back("more tokens skipped than there are");
    }
    // Progress: every error node stands for one token or more, so there are no more of them than
    // skipped tokens, and a region that was entered ended with a token past its first.
    const std::uint64_t error_nodes = error_nodes_of(first.tree);
    if (error_nodes > stats.tokens_skipped) {
        analysis.problems.push_back(std::format("{} error nodes stand for {} skipped tokens",
                                                error_nodes, stats.tokens_skipped));
    }
    if (first.tree.node_count() > stats.nodes_created) {
        analysis.problems.emplace_back("the tree holds more nodes than were created");
    }
    analysis.steps = stats.cursor_steps;
    analysis.nodes = stats.nodes_created;
    analysis.skipped = stats.tokens_skipped;
    analysis.regions = stats.error_regions;
    analysis.error_nodes = error_nodes;
    analysis.recovery_breaks = first.lex_stats.recovery_breaks;
    analysis.items = first.tree.items().size();
}

// The bytes that may cost kScanStepsPerMalformedByte, each counted once: those inside the malformed
// (`error`) tokens of the tokens of source, and those on the line of an unclosed quote, which is an
// error token of the quote alone, from the quote on.
[[nodiscard]] inline std::uint64_t costly_bytes_of(std::string_view source,
                                                   std::span<const nex::Token> tokens) noexcept {
    std::uint64_t bytes = 0;
    std::size_t counted_to = 0;
    for (const nex::Token& token : tokens) {
        if (token.kind != nex::TokenKind::error || token.end <= counted_to) {
            continue;
        }
        const std::size_t begin = std::max<std::size_t>(token.begin, counted_to);
        const bool unclosed_quote = token.end - token.begin == 1 && source[token.begin] == '\'';
        counted_to = unclosed_quote
                         ? std::min(source.find_first_of("\r\n", token.begin), source.size())
                         : token.end;
        bytes += counted_to - begin;
    }
    return bytes;
}

// The lexer's own work: scan steps linear in the bytes (the bound per byte class: the strict one
// for the bytes that are not costly), bracket operations in the tokens. costly_bytes is 0 for a
// text that must have no malformed byte.
inline void check_lex_work(const nex::LexStats& stats, std::uint64_t bytes,
                           std::uint64_t costly_bytes, Analysis& analysis) {
    analysis.bytes = bytes;
    analysis.scan_steps = stats.bytes_examined;
    const std::uint64_t bound = (kScanStepsPerByte * (bytes - std::min(bytes, costly_bytes))) +
                                (kScanStepsPerMalformedByte * std::min(bytes, costly_bytes)) +
                                kWorkSlack;
    if (stats.bytes_examined > bound) {
        analysis.problems.push_back(
            std::format("{} scan steps for {} bytes", stats.bytes_examined, bytes));
    }
    if (stats.bracket_operations > analysis.tokens + kWorkSlack) {
        analysis.problems.push_back(std::format("{} bracket operations for {} tokens",
                                                stats.bracket_operations, analysis.tokens));
    }
}

[[nodiscard]] inline std::uint32_t begin_of(const nex::Diagnostic& diagnostic) {
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    return span == nullptr ? 0U : span->begin;
}

// The diagnostics of the parser: codes NX0101 to NX0104, in ascending order of offset, and no more
// syntax diagnostics (the codes after NX0101) than error regions: a region has at most one, and
// none when a malformed token or the end of the file that already has one ended it. Where the
// diagnostics lie is checked by validate_recovery.
inline void check_diagnostics(const nex::ParseResult& first, Analysis& analysis) {
    std::uint64_t syntax = 0;
    std::uint32_t previous = 0;
    for (const nex::Diagnostic& diagnostic : first.diagnostics) {
        const std::uint16_t number = diagnostic.code.number();
        analysis.codes.push_back(number);
        if (number < 101 || number > 104) {
            analysis.problems.push_back("a diagnostic with the code " +
                                        std::string{diagnostic.code.text()});
        }
        syntax += number == 101 ? 0U : 1U;
        if (begin_of(diagnostic) < previous) {
            analysis.problems.emplace_back("the diagnostics are not in ascending order");
        }
        previous = begin_of(diagnostic);
    }
    if (syntax > first.parse_stats.error_regions) {
        analysis.problems.push_back(std::format("{} syntax diagnostics for {} error regions",
                                                syntax, first.parse_stats.error_regions));
    }
    if (!first.diagnostics.empty()) {
        const nex::Diagnostic& head = first.diagnostics.front();
        analysis.first_diagnostic =
            std::format("{} at {}: {}", head.code.text(), begin_of(head), head.message);
    }
}

// The two renderers of the diagnostics. A test may give others, to show that a renderer that leaves
// something out is reported.
using Render = std::string (*)(const nex::SourceMap&, std::span<const nex::Diagnostic>);

struct Renderers {
    Render text = &nex::render_text;
    Render json = &nex::render_json;
};

// The validator of docs/diagnostics.schema.json, built once, or nullptr when the schema
// cannot be read or is not JSON.
[[nodiscard]] inline const nlohmann::json_schema::json_validator* schema_validator() {
    static const std::unique_ptr<nlohmann::json_schema::json_validator> validator = [] {
        const std::optional<std::string> schema =
            read_file_text(repo_root() / "docs" / "diagnostics.schema.json");
        if (!schema.has_value()) {
            return std::unique_ptr<nlohmann::json_schema::json_validator>{};
        }
        const nlohmann::json document = nlohmann::json::parse(*schema, nullptr, false);
        if (document.is_discarded()) {
            return std::unique_ptr<nlohmann::json_schema::json_validator>{};
        }
        auto built = std::make_unique<nlohmann::json_schema::json_validator>();
        built->set_root_schema(document);
        return built;
    }();
    return validator.get();
}

// Counts the errors that the schema validator reports; a count is enough to report a problem.
class CountingErrors final : public nlohmann::json_schema::basic_error_handler {
public:
    // The base class fixes this signature, so the message is a const std::string&.
    void error(const nlohmann::json::json_pointer& /*pointer*/, const nlohmann::json& /*instance*/,
               const std::string& /*message*/) override {
        ++count_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::size_t count_ = 0;
};

// The schema is checked for one document in this many, chosen by a hash of its text (so the choice
// is the same on every run and every machine). Checking one costs about 1.5 ms in a Debug build,
// which over 20,000 fuzz inputs is half a minute. The structure of every document (it is JSON, one
// entry for each diagnostic, each with the code of its diagnostic, one LF at the end) is checked
// whatever its hash; json_render_test.cpp checks the schema against the shapes of the renderer.
constexpr std::uint64_t kSchemaSample = 8;

constexpr std::uint64_t kFnvOffsetBasis = 0xCBF29CE484222325ULL;

// The FNV-1a hash of the bytes, continuing from `hash` (the offset basis for a first text).
[[nodiscard]] constexpr std::uint64_t fnv1a_of(std::string_view text,
                                               std::uint64_t hash = kFnvOffsetBasis) noexcept {
    constexpr std::uint64_t kPrime = 0x100000001B3ULL;
    for (const char character : text) {
        hash = (hash ^ static_cast<unsigned char>(character)) * kPrime;
    }
    return hash;
}

// Whether a JSON entry of the document holds the code, as a string; an entry that is no object or
// has no code is a problem to report, not an exception.
[[nodiscard]] inline bool entry_has_code(const nlohmann::json& entry, std::string_view code) {
    if (!entry.is_object()) {
        return false;
    }
    const auto found = entry.find("code");
    return found != entry.end() && found->is_string() && found->get<std::string>() == code;
}

// Whether the JSON document is well formed: JSON, valid against the schema (checked for one
// document in schema_sample, by a hash of the text; 1 checks every document), with one entry for
// each diagnostic, each with the code of its diagnostic, and ending with one LF.
[[nodiscard]] inline bool json_is_well_formed(std::string_view json,
                                              std::span<const nex::Diagnostic> diagnostics,
                                              std::uint64_t schema_sample = kSchemaSample) {
    const nlohmann::json document = nlohmann::json::parse(json, nullptr, false);
    const nlohmann::json_schema::json_validator* const validator = schema_validator();
    if (document.is_discarded() || validator == nullptr || !json.ends_with('\n')) {
        return false;
    }
    CountingErrors errors;
    if (fnv1a_of(json) % schema_sample == 0) {
        static_cast<void>(validator->validate(document, errors));
    }
    const auto entries = document.find("diagnostics");
    if (errors.count() != 0 || entries == document.end() || !entries->is_array() ||
        entries->size() != diagnostics.size()) {
        return false;
    }
    for (std::size_t index = 0; index < diagnostics.size(); ++index) {
        if (!entry_has_code(entries->at(index), diagnostics[index].code.text())) {
            return false;
        }
    }
    return true;
}

// Whether the text rendering is well formed: nothing for no diagnostic, else valid UTF-8 with no
// control character but LF and tab, ending with one LF, and holding the code of each diagnostic.
[[nodiscard]] inline bool text_is_well_formed(std::string_view text,
                                              std::span<const nex::Diagnostic> diagnostics) {
    if (diagnostics.empty()) {
        return text.empty();
    }
    const auto is_control = [](char character) {
        const auto byte = static_cast<unsigned char>(character);
        return (byte < 0x20U && byte != '\n' && byte != '\t') || byte == 0x7FU;
    };
    const bool every_code = std::ranges::all_of(diagnostics, [&text](const nex::Diagnostic& one) {
        return text.contains(one.code.text());
    });
    return text.ends_with('\n') && !nex::first_invalid_utf8(text).has_value() &&
           std::ranges::none_of(text, is_control) && every_code;
}

inline void check_renders(const Fixture& fixture, const nex::ParseResult& first,
                          const Renderers& renderers, Analysis& analysis) {
    const std::string text = renderers.text(fixture.map, first.diagnostics);
    const std::string json = renderers.json(fixture.map, first.diagnostics);
    if (!first.diagnostics.empty()) {
        const std::string code{first.diagnostics.front().code.text()};
        if (!text.contains(code) || !json.contains(code)) {
            analysis.problems.emplace_back("a renderer left out the code of the first diagnostic");
        }
    }
    if (!text_is_well_formed(text, first.diagnostics)) {
        analysis.problems.emplace_back("the text renderer's output is not well formed");
    }
    if (!json_is_well_formed(json, first.diagnostics)) {
        analysis.problems.emplace_back("the JSON renderer's document is not well formed");
    }
}

// Parses the text twice with parse_once and reports every property that fails, as problems. The
// codes of the diagnostics of the first parse are returned too.
template <typename ParseOnce>
[[nodiscard]] Analysis analyse(std::string text, ParseOnce parse_once,
                               const Renderers& renderers = Renderers{},
                               ScanBound scan_bound = ScanBound::valid_text) {
    Analysis analysis;
    const Fixture fixture = make_fixture(std::move(text));
    const nex::ParseResult first = parse_once(fixture.map, fixture.id).value();
    const nex::ParseResult second = parse_once(fixture.map, fixture.id).value();
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    const std::vector<nex::Token>& tokens = lexed.tokens;
    analysis.tokens = tokens.size();
    check_agreement(first, second, analysis);
    check_ranges(first, fixture, tokens, analysis);
    check_error_nodes(first, tokens, analysis);
    check_recovery_breaks(fixture.map.text(fixture.id).value(), lexed.stats, analysis);
    check_work(first, analysis);
    const std::string_view source = fixture.map.text(fixture.id).value();
    check_lex_work(lexed.stats, source.size(),
                   scan_bound == ScanBound::any_bytes ? costly_bytes_of(source, tokens) : 0U,
                   analysis);
    check_diagnostics(first, analysis);
    check_renders(fixture, first, renderers, analysis);
    return analysis;
}

[[nodiscard]] inline Analysis analyse(std::string text,
                                      ScanBound scan_bound = ScanBound::valid_text) {
    return analyse(
        std::move(text),
        [](const nex::SourceMap& map, nex::FileId id) {
            return nex::parse(map, id, nex::kNoDiagnosticLimit, nex::DropBlocks::accepted);
        },
        Renderers{}, scan_bound);
}

[[nodiscard]] inline std::string joined(std::span<const std::string> problems) {
    std::string text;
    for (const std::string& problem : problems) {
        text += problem + "\n";
    }
    return text;
}

[[nodiscard]] inline bool reports(const Analysis& analysis, std::string_view part) {
    return std::ranges::any_of(analysis.problems,
                               [part](std::string_view problem) { return problem.contains(part); });
}

}  // namespace nex_test
