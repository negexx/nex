// Rows of programs shared by the statement tests (slice 3, steps 6 and 7): an accepted program
// parses with no diagnostic and has the given number of items, and a rejected one has exactly one
// diagnostic with a code, a message, an offset (a needle of the program) and the number of items.
// Every program is checked in the four forms of the text: LF or CR LF, with or without a byte
// order mark.
#pragma once

#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace nex_test {

// The four forms of a program: LF or CR LF, with or without a byte order mark.
struct Form {
    bool crlf;
    bool bom;
};

inline constexpr std::array kForms{
    Form{.crlf = false, .bom = false},
    Form{.crlf = true, .bom = false},
    Form{.crlf = false, .bom = true},
    Form{.crlf = true, .bom = true},
};

// The text of an LF program in one form.
[[nodiscard]] inline std::string in_form(std::string_view lf, Form form) {
    std::string text = form.bom ? "\xEF\xBB\xBF" : "";
    for (const char character : lf) {
        if (character == '\n' && form.crlf) {
            text += "\r\n";
        } else {
            text += character;
        }
    }
    return text;
}

// The offset, in a form, of the byte at offset in the LF program. A CR LF form has one more byte
// for each line break before it, and a byte order mark has three.
[[nodiscard]] inline std::uint32_t offset_in(std::string_view lf, std::size_t offset, Form form) {
    std::size_t shifted = offset + (form.bom ? 3U : 0U);
    if (form.crlf) {
        shifted += static_cast<std::size_t>(std::ranges::count(lf.substr(0, offset), '\n'));
    }
    return static_cast<std::uint32_t>(shifted);
}

// The line of an offset in a text, 1 for the first line. A CR LF line break counts once, as an LF.
[[nodiscard]] inline std::uint64_t line_of(std::string_view text, std::size_t offset) {
    return static_cast<std::uint64_t>(std::ranges::count(text.substr(0, offset), '\n')) + 1U;
}

// The offset of the occurrence (from 0) of a needle in the LF program, or npos.
[[nodiscard]] inline std::size_t needle_at(std::string_view lf, std::string_view needle,
                                           std::size_t occurrence) {
    std::size_t at = lf.find(needle);
    for (std::size_t seen = 0; seen < occurrence && at != std::string_view::npos; ++seen) {
        at = lf.find(needle, at + 1);
    }
    return at;
}

// A program that parses with no diagnostic, and its item count.
struct Accepted {
    // Owned: a row may hold a program that is built by a call (in_body), which is a temporary.
    std::string program;
    std::size_t items;
};

// Every form of the program parses with no diagnostic and the given number of items, and the
// lexer's recovery rule never acts.
inline void expect_accepted(const Accepted& row) {
    for (const Form form : kForms) {
        SCOPED_TRACE(std::string{row.program});
        const nex_test::Parsed parsed = nex_test::parse_checked(in_form(row.program, form));
        for (const nex::Diagnostic& diagnostic : parsed.result.diagnostics) {
            ADD_FAILURE() << "unexpected diagnostic: " << diagnostic.message;
        }
        EXPECT_EQ(parsed.result.tree.items().size(), row.items);
        // A valid program never meets the lexer's recovery rule R (ADR 0005, step 10a).
        EXPECT_EQ(parsed.result.lex_stats.recovery_breaks, 0U);
    }
}

// A program with one diagnostic. The needle names the token it is reported at.
struct Rejected {
    // Owned, as in Accepted.
    std::string program;
    std::string_view needle;
    std::size_t occurrence;
    std::size_t items;
    nex::DiagnosticCode code;
    std::string_view message;
};

// The code and the message of a row's diagnostic.
inline void expect_diagnostic_of(const Rejected& row, const nex::Diagnostic& diagnostic) {
    EXPECT_EQ(diagnostic.code, row.code);
    EXPECT_EQ(diagnostic.message, row.message);
}

// The diagnostic is at the needle's offset in the text of the form, and on the needle's line.
inline void expect_at_needle(const Rejected& row, std::string_view text, Form form,
                             const nex::Diagnostic& diagnostic) {
    const std::size_t at = needle_at(row.program, row.needle, row.occurrence);
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    ASSERT_NE(span, nullptr);
    EXPECT_EQ(span->begin, offset_in(row.program, at, form));
    EXPECT_EQ(line_of(text, span->begin), line_of(row.program, at));
}

// One form of a rejected program: the one diagnostic, then the items.
inline void expect_rejected_in(const Rejected& row, Form form) {
    SCOPED_TRACE(std::string{row.program});
    const std::string text = in_form(row.program, form);
    const nex_test::Parsed parsed = nex_test::parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U) << row.program;
    expect_diagnostic_of(row, parsed.result.diagnostics.front());
    expect_at_needle(row, text, form, parsed.result.diagnostics.front());
    EXPECT_EQ(parsed.result.tree.items().size(), row.items);
}

// Every form of the program has the one diagnostic at the needle's offset, on its line, with the
// code and message of the row, and the given number of items.
inline void expect_rejected(const Rejected& row) {
    const std::size_t at = needle_at(row.program, row.needle, row.occurrence);
    ASSERT_NE(at, std::string_view::npos) << "the needle is not in " << row.program;
    for (const Form form : kForms) {
        expect_rejected_in(row, form);
    }
}

inline constexpr nex::DiagnosticCode kNx0102 = nex::kUnexpectedToken;
inline constexpr nex::DiagnosticCode kNx0103 = nex::kExpressionStatement;

inline constexpr std::string_view kNx0103Message =
    "an expression statement must be a call, a call followed by `?` or `catch`, or a `match`";

// One statement in the body of a function. The function is named host, so that a call in the
// statement is the only f() of the program, and the needles of the rows stay unambiguous.
[[nodiscard]] inline std::string in_body(std::string_view statement) {
    return "fn host() {\n    " + std::string{statement} + "\n}\n";
}

// The lexer's diagnostic of a malformed token: NX0101.
inline void expect_lexical_malformed_token(const nex::Diagnostic& diagnostic) {
    EXPECT_EQ(diagnostic.code, nex::codes::kMalformedToken);
}

// The parser's diagnostic at the same token: NX0102 with the message.
inline void expect_syntax_error_at_token(const nex::Diagnostic& diagnostic,
                                         std::string_view message) {
    EXPECT_EQ(diagnostic.code, nex::kUnexpectedToken);
    EXPECT_EQ(diagnostic.message, message);
}

// The diagnostic begins at the offset.
inline void expect_begins_at(const nex::Diagnostic& diagnostic, std::size_t offset) {
    EXPECT_EQ(std::get<nex::Span>(diagnostic.primary).begin, offset);
}

// A malformed token at the end of a statement: the lexer's diagnostic, then the parser's, both at
// the token (the "$" of the text), with the message of the parser's.
inline void expect_malformed_token_twice(const std::string& text, std::string_view message) {
    const Parsed parsed = parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    const nex::Diagnostic& lexical = parsed.result.diagnostics[0];
    const nex::Diagnostic& syntax = parsed.result.diagnostics[1];
    expect_lexical_malformed_token(lexical);
    expect_syntax_error_at_token(syntax, message);
    const std::size_t at = text.find('$');
    ASSERT_NE(at, std::string::npos);
    expect_begins_at(lexical, at);
    expect_begins_at(syntax, at);
}

}  // namespace nex_test
