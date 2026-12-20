// The inventory of the recursive functions of the parser (slice 3, step 11).
//
// THIS IS A SOURCE SCAN. It reads the parser files that kGrammarFiles lists as text, as one set,
// and compares what it finds with the two machine-readable tables of
// compiler/frontend/parser_depth.hpp:
//   kSuppressedFunctions  each function that carries the misc-no-recursion suppression, with the
//                         DepthSite whose guard bounds its cycle (bounded_by);
//   kDepthSites           each DepthSite value.
// What the scan counts, by line and never by substring:
//   - a suppression is a line whose `//` comment is a clang-tidy suppression (the NEXTLINE form, or
//     the form for its own line; the BEGIN and END forms are refused) with misc-no-recursion in its
//     check list. The function is the identifier before the first `(` on the line below, or on the
//     same line for the form for its own line;
//   - a guard construction is a line whose code (comments and the contents of string and character
//     literals removed) holds the word DepthGuard followed by an optional name and `{` or `(`, and
//     the site is the identifier after `DepthSite::` on that line;
//   - a function body runs from the signature line to the brace that closes it. A suppression over
//     a declaration, which ends with ";" before any body, is a problem: it belongs on the
//     definition.
// It requires: every suppressed function is in kSuppressedFunctions and the other way round (so the
// two counts are equal); every DepthSite has a guard and every guard names a DepthSite; every guard
// is inside a suppressed function (a recursive one: only those take a guard); and, by the calls
// between the suppressed functions that the scan sees, no cycle of them is without a function that
// holds a guard. A recursive function that is added with a suppression and no row, or a row and no
// guard, fails here. The number of guards is not compared with the number of sites: the rule is
// the set equality above (each site has a guard, each guard names a listed site).
//
// What bounded_by means and what is checked of it. It is the site of the guard that bounds the
// cycle that the function is in. For a function that holds a guard, the site of that guard must be
// its bounded_by (parse_unary is the one exception, listed in kSecondGuards: its guard is the
// prefix one, taken after an operator, on top of the expression guard of its callers that bounds
// the cycle). For a function that holds no guard, which a guard held by a caller bounds,
// bounded_by is checked only to be the site of some guard held in its cycle: when the cycle holds
// guards and none is of that site, the row is reported. A cycle with no guard at all is reported
// by the cycle check, not twice. Which of several guards of a cycle really bounds a given path is
// information for the reader, not something the scan decides.
//
// The scan above starts at the suppressions, so a recursive function with none is not in it. A
// second check starts at the definitions: it reads every function of the grammar files and of the
// recovery files, builds the graph of the names that each body calls (or names as
// `Parser::name`), and requires the functions that can reach themselves to be exactly those of
// kSuppressedFunctions. Functions of one name are one node, whatever their class, so it can report
// a recursion that is not there, and never hides one by that.
//
// Which files are read is written down, not found: kGrammarFiles and kRecoveryFiles. A listed file
// that is missing or listed twice, and a file of compiler/ or tools/ that is part of the parser
// (its name starts with "parser", or its code names Parser as a class) and is not listed, fail the
// scan.
//
// What neither sees: a call through a pointer, a std::function or a stored lambda (a reference
// written `Parser::name` is seen); recursion through an operator, a constructor written with
// braces, a conversion or a destructor; a cycle through a file that is not listed; a macro; and
// a definition that the scan does not recognize (an operator, or a requires clause after the
// parameters), which matters only for a function with no suppression. misc-no-recursion in `tidy`
// stays the gate that reads the compiler's own graph. The scan also cannot tell that a guard sits
// on the path that recurses, so the call check is only as good as the rule that a function that
// holds a guard is bounded by it. Its other blind spots, none of which the listed files have today
// (one test pins the calls and lines below):
//   - a bare NOLINTNEXTLINE with no check list is read as no suppression;
//   - a suppression in a block comment is ignored, and block comments are removed from the code;
//   - preprocessor lines are read as code, so a macro that expands to a guard or a call is not seen
//     as one, and a #define body is scanned like a function body;
//   - a digit separator in a character literal is read as a quote (a quote after a digit is taken
//     as a separator, never as a character literal);
//   - a call through a pointer, a std::function or a lambda is invisible to the call check, and
//     the body of a lambda is read as part of the function around it.
//
// The scanner takes text, not a path, so the tests of the scanner itself feed it synthetic source.
#include "file_text.hpp"
#include "frontend/parser_depth.hpp"
#include "parse_fixture.hpp"
#include "repo_root.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using nex::DepthSite;
using nex::SuppressedFunction;

constexpr std::string_view kNoRecursion = "misc-no-recursion";
// The word that starts a clang-tidy suppression. It is written in two pieces so that clang-tidy
// does not read this file's own text as a suppression, and the same holds for the synthetic sources
// below, which spell it SUPPRESS and have it put in place by realize().
constexpr std::string_view kMarker = "NO"
                                     "LINT";
constexpr std::string_view kGuardWord = "DepthGuard";
constexpr std::string_view kSitePrefix = "DepthSite::";

// The parser's files, from the repository root. The grammar files may hold recursive functions and
// guards. The recovery files are in the call graph and may hold neither.
constexpr std::array<std::string_view, 10> kGrammarFiles{
    "compiler/frontend/parser.cpp",
    "compiler/frontend/parser.hpp",
    "compiler/frontend/detail/parser.hpp",
    "compiler/frontend/detail/parser_state.hpp",
    "compiler/frontend/detail/parser_items.hpp",
    "compiler/frontend/detail/parser_members.hpp",
    "compiler/frontend/detail/parser_types.hpp",
    "compiler/frontend/detail/parser_expressions.hpp",
    "compiler/frontend/detail/parser_patterns.hpp",
    "compiler/frontend/detail/parser_statements.hpp",
};
constexpr std::array<std::string_view, 2> kRecoveryFiles{
    "compiler/frontend/parser_recovery.cpp",
    "compiler/frontend/parser_recovery.hpp",
};
// The tables and DepthGuard itself: read by its own tests, and no part of the scan.
constexpr std::string_view kDepthHeader = "compiler/frontend/parser_depth.hpp";

[[nodiscard]] constexpr std::string_view site_name(DepthSite site) noexcept {
    switch (site) {
        case DepthSite::type:
            return "type";
        case DepthSite::expression:
            return "expression";
        case DepthSite::prefix:
            return "prefix";
        case DepthSite::block:
            return "block";
        case DepthSite::pattern:
            return "pattern";
    }
    std::unreachable();
}

[[nodiscard]] constexpr bool is_identifier_char(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

// ----- Reading lines -----

// A line of source split into its code and its `//` comment. The contents of string and character
// literals are not code, and a block comment is neither.
struct Parts {
    std::string code;
    std::string comment;
};

[[nodiscard]] bool opens_literal(std::string_view line, std::size_t index) noexcept {
    if (line[index] == '"') {
        return true;
    }
    // A quote after a digit is a digit separator (100'000), not a character literal.
    const bool after_digit = index > 0 && line[index - 1] >= '0' && line[index - 1] <= '9';
    return line[index] == '\'' && !after_digit;
}

// The index after the literal that opens at index.
[[nodiscard]] std::size_t after_literal(std::string_view line, std::size_t index) noexcept {
    const char quote = line[index];
    std::size_t cursor = index + 1;
    while (cursor < line.size() && line[cursor] != quote) {
        cursor += line[cursor] == '\\' ? 2U : 1U;
    }
    return std::min(cursor + 1, line.size());
}

class LineReader {
public:
    [[nodiscard]] Parts read(std::string_view line) {
        Parts parts;
        std::size_t index = 0;
        while (index < line.size()) {
            if (in_block_comment_) {
                const std::size_t end = line.find("*/", index);
                in_block_comment_ = end == std::string_view::npos;
                index = in_block_comment_ ? line.size() : end + 2;
            } else if (line.substr(index).starts_with("//")) {
                parts.comment.assign(line.substr(index + 2));
                break;
            } else if (line.substr(index).starts_with("/*")) {
                in_block_comment_ = true;
                index += 2;
            } else if (opens_literal(line, index)) {
                parts.code += "\"\"";
                index = after_literal(line, index);
            } else {
                parts.code += line[index];
                ++index;
            }
        }
        return parts;
    }

private:
    bool in_block_comment_ = false;
};

[[nodiscard]] std::vector<Parts> read_lines(std::string_view text) {
    std::vector<Parts> lines;
    LineReader reader;
    for (const auto piece : text | std::views::split('\n')) {
        std::string_view line{piece};
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(reader.read(line));
    }
    return lines;
}

// ----- What a line says -----

enum class Suppress { none, same_line, next_line, block };

// What a comment says about misc-no-recursion: a suppression for its own line or for the next one,
// or a block form, with the check in the list. A suppression of another check, or with no list,
// says nothing here.
[[nodiscard]] Suppress suppression_in(std::string_view comment) {
    const std::size_t at = comment.find(kMarker);
    if (at == std::string_view::npos) {
        return Suppress::none;
    }
    const std::string_view rest = comment.substr(at + kMarker.size());
    const std::size_t open = rest.find('(');
    const std::size_t close = rest.find(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open ||
        !rest.substr(open, close - open).contains(kNoRecursion)) {
        return Suppress::none;
    }
    const std::string_view kind = rest.substr(0, open);
    if (kind.empty()) {
        return Suppress::same_line;
    }
    return kind == "NEXTLINE" ? Suppress::next_line : Suppress::block;
}

// The identifier before the first `(` of the code of a line: the name of the function whose
// signature it is, or empty.
[[nodiscard]] std::string signature_name(std::string_view code) {
    const std::size_t paren = code.find('(');
    if (paren == std::string_view::npos) {
        return {};
    }
    std::size_t end = paren;
    while (end > 0 && code[end - 1] == ' ') {
        --end;
    }
    std::size_t begin = end;
    while (begin > 0 && is_identifier_char(code[begin - 1])) {
        --begin;
    }
    return std::string{code.substr(begin, end - begin)};
}

// The position of the word in the code at or after from, or no value: not part of a longer name.
[[nodiscard]] std::optional<std::size_t> find_word(std::string_view code, std::string_view word,
                                                   std::size_t from) noexcept {
    for (std::size_t at = code.find(word, from); at != std::string_view::npos;
         at = code.find(word, at + 1)) {
        const bool starts = at == 0 || !is_identifier_char(code[at - 1]);
        const std::size_t after = at + word.size();
        if (starts && (after >= code.size() || !is_identifier_char(code[after]))) {
            return at;
        }
    }
    return std::nullopt;
}

// Whether what follows the word DepthGuard (from, the index after it) is a construction: an
// optional name, then `{` or `(`.
[[nodiscard]] bool is_construction(std::string_view code, std::size_t from) noexcept {
    std::size_t cursor = from;
    const auto skip_spaces = [&] {
        while (cursor < code.size() && code[cursor] == ' ') {
            ++cursor;
        }
    };
    skip_spaces();
    while (cursor < code.size() && is_identifier_char(code[cursor])) {
        ++cursor;
    }
    skip_spaces();
    return cursor < code.size() && (code[cursor] == '{' || code[cursor] == '(');
}

// The site named after `DepthSite::` at or after from, or empty.
[[nodiscard]] std::string site_after(std::string_view code, std::size_t from) {
    const std::size_t at = code.find(kSitePrefix, from);
    if (at == std::string_view::npos) {
        return {};
    }
    const std::size_t begin = at + kSitePrefix.size();
    std::size_t end = begin;
    while (end < code.size() && is_identifier_char(code[end])) {
        ++end;
    }
    return std::string{code.substr(begin, end - begin)};
}

// The names that the code calls: each identifier that is followed by `(`.
[[nodiscard]] std::vector<std::string> called_names(std::string_view code) {
    std::vector<std::string> names;
    std::size_t index = 0;
    while (index < code.size()) {
        if (!is_identifier_char(code[index])) {
            ++index;
            continue;
        }
        const std::size_t begin = index;
        while (index < code.size() && is_identifier_char(code[index])) {
            ++index;
        }
        std::size_t next = index;
        while (next < code.size() && code[next] == ' ') {
            ++next;
        }
        if (next < code.size() && code[next] == '(') {
            names.emplace_back(code.substr(begin, index - begin));
        }
    }
    return names;
}

// ----- The scan -----

// One file for the scan: the name that its messages give, and its text. A test of the scanner gives
// no name, and its messages name the line only.
struct Source {
    std::string name;
    std::string text;
};

[[nodiscard]] std::string at_line(std::string_view file, std::size_t line) {
    return file.empty() ? std::format("line {}", line) : std::format("{} line {}", file, line);
}

struct Function {
    std::string name;
    std::string file;
    // The lines of its signature and of the brace that ends its body.
    std::size_t line = 0;
    std::size_t last_line = 0;
    // The guard constructions inside it, and the suppressed functions it calls.
    std::size_t guards = 0;
    std::vector<std::string> guard_sites;
    std::vector<std::string> callees;
};

struct Guard {
    std::string site;
    std::string file;
    std::size_t line = 0;
    // The suppressed function that it is in, or empty.
    std::string function;
};

struct Scan {
    std::vector<Function> functions;
    std::vector<Guard> guards;
    // What the scan itself could not read: a suppression with no function under it, a guard with
    // no site, a body that does not end.
    std::vector<std::string> problems;
};

void find_suppressed_functions(std::string_view file, std::span<const Parts> lines, Scan& scan) {
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const Suppress kind = suppression_in(lines[index].comment);
        if (kind == Suppress::none) {
            continue;
        }
        if (kind == Suppress::block) {
            scan.problems.push_back(
                std::format("{}: a block suppression of misc-no-recursion is not supported",
                            at_line(file, index + 1)));
            continue;
        }
        const std::size_t target = kind == Suppress::next_line ? index + 1 : index;
        std::string name =
            target < lines.size() ? signature_name(lines[target].code) : std::string{};
        if (name.empty()) {
            scan.problems.push_back(std::format(
                "{}: the misc-no-recursion suppression has no function signature on its "
                "line or the line below",
                at_line(file, index + 1)));
            continue;
        }
        scan.functions.push_back(Function{.name = std::move(name),
                                          .file = std::string{file},
                                          .line = target + 1,
                                          .last_line = 0,
                                          .guards = 0,
                                          .guard_sites = {},
                                          .callees = {}});
    }
}

// How far the braces and parentheses of a function have got, from its signature on.
struct Nesting {
    std::ptrdiff_t braces = 0;
    std::ptrdiff_t parentheses = 0;
    bool opened = false;
    // A ";" before the body opens, outside parentheses: the signature is a declaration.
    bool declaration = false;
};

void read(Nesting& nesting, char character) noexcept {
    nesting.braces += character == '{' ? 1 : 0;
    nesting.braces -= character == '}' ? 1 : 0;
    nesting.parentheses += character == '(' ? 1 : 0;
    nesting.parentheses -= character == ')' ? 1 : 0;
    nesting.declaration =
        nesting.declaration || (!nesting.opened && nesting.parentheses == 0 && character == ';');
    nesting.opened = nesting.opened || (nesting.parentheses == 0 && character == '{');
}

// Sets the last line of the body of the function: where the braces that it opened are closed.
void find_body_end(std::span<const Parts> lines, Function& function,
                   std::vector<std::string>& problems) {
    Nesting nesting;
    for (std::size_t index = function.line - 1; index < lines.size(); ++index) {
        for (const char character : lines[index].code) {
            read(nesting, character);
            if (nesting.declaration) {
                problems.push_back(
                    std::format("{} ({}): the suppression is on a declaration, not on a body",
                                function.name, at_line(function.file, function.line)));
                return;
            }
        }
        if (nesting.opened && nesting.braces <= 0) {
            function.last_line = index + 1;
            return;
        }
    }
    problems.push_back(std::format("{} ({}): its body has no end", function.name,
                                   at_line(function.file, function.line)));
}

// The suppressed function of the file that holds the line: the innermost one, or none.
[[nodiscard]] Function* enclosing_function(Scan& scan, std::string_view file, std::size_t line) {
    Function* found = nullptr;
    for (Function& function : scan.functions) {
        const bool inside =
            function.file == file && function.line <= line && line <= function.last_line;
        if (inside && (found == nullptr || function.line > found->line)) {
            found = &function;
        }
    }
    return found;
}

void find_guards(std::string_view file, std::span<const Parts> lines, Scan& scan) {
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const std::string_view code = lines[index].code;
        for (std::optional<std::size_t> found = find_word(code, kGuardWord, 0); found;
             found = find_word(code, kGuardWord, *found + 1)) {
            const std::size_t after = *found + kGuardWord.size();
            if (!is_construction(code, after)) {
                continue;
            }
            Function* holder = enclosing_function(scan, file, index + 1);
            Guard guard{.site = site_after(code, after),
                        .file = std::string{file},
                        .line = index + 1,
                        .function = holder != nullptr ? holder->name : std::string{}};
            if (holder != nullptr) {
                ++holder->guards;
                holder->guard_sites.push_back(guard.site);
            }
            if (guard.site.empty()) {
                scan.problems.push_back(
                    std::format("{}: a DepthGuard construction that names no DepthSite on its line",
                                at_line(file, index + 1)));
            }
            scan.guards.push_back(std::move(guard));
        }
    }
}

// Each suppressed function of the file and the suppressed functions, of any file, that its body
// calls (a call to its own name on its signature line is the signature). The lines are a vector,
// not a span: they are read with at(), which std::span does not have.
void find_callees(std::string_view file, const std::vector<Parts>& lines, Scan& scan) {
    for (Function& function : scan.functions) {
        if (function.file != file) {
            continue;
        }
        bool signature_seen = false;
        for (std::size_t line = function.line; line <= function.last_line; ++line) {
            for (std::string& name : called_names(lines.at(line - 1).code)) {
                const bool own_signature =
                    line == function.line && name == function.name && !signature_seen;
                signature_seen = signature_seen || own_signature;
                const bool suppressed =
                    std::ranges::contains(scan.functions, name, &Function::name);
                if (!own_signature && suppressed &&
                    !std::ranges::contains(function.callees, name)) {
                    function.callees.push_back(std::move(name));
                }
            }
        }
    }
}

// The files read as one set: every suppressed function is found before any call is looked for, so a
// call into another file is seen.
[[nodiscard]] Scan scan_sources(std::span<const Source> sources) {
    std::vector<std::vector<Parts>> read;
    Scan scan;
    for (const Source& source : sources) {
        read.push_back(read_lines(source.text));
        const std::size_t first = scan.functions.size();
        find_suppressed_functions(source.name, read.back(), scan);
        for (std::size_t index = first; index < scan.functions.size(); ++index) {
            find_body_end(read.back(), scan.functions.at(index), scan.problems);
        }
        find_guards(source.name, read.back(), scan);
    }
    for (std::size_t index = 0; index < sources.size(); ++index) {
        find_callees(sources[index].name, read.at(index), scan);
    }
    return scan;
}

[[nodiscard]] Scan scan_source(std::string_view text) {
    const std::array sources{Source{.name = {}, .text = std::string{text}}};
    return scan_sources(sources);
}

// ----- The comparison with the tables -----

// The suppressed functions that are in a cycle of calls with no function that holds a guard in it:
// what remains when the functions that call nothing that remains are taken away again and again,
// the guarded functions being taken away first.
[[nodiscard]] std::vector<std::string> unguarded_cycle(const Scan& scan) {
    std::vector<bool> remains(scan.functions.size());
    for (std::size_t index = 0; index < scan.functions.size(); ++index) {
        remains.at(index) = scan.functions.at(index).guards == 0;
    }
    const auto calls_a_remaining = [&](const Function& function) {
        return std::ranges::any_of(function.callees, [&](std::string_view callee) {
            const auto found = std::ranges::find(scan.functions, callee, &Function::name);
            return found != scan.functions.end() &&
                   remains.at(static_cast<std::size_t>(found - scan.functions.begin()));
        });
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t index = 0; index < scan.functions.size(); ++index) {
            if (remains.at(index) && !calls_a_remaining(scan.functions.at(index))) {
                remains.at(index) = false;
                changed = true;
            }
        }
    }
    std::vector<std::string> names;
    for (std::size_t index = 0; index < scan.functions.size(); ++index) {
        if (remains.at(index)) {
            names.push_back(scan.functions.at(index).name);
        }
    }
    return names;
}

void compare_functions(const Scan& scan, std::span<const SuppressedFunction> rows,
                       std::vector<std::string>& problems) {
    for (const Function& function : scan.functions) {
        const auto count = std::ranges::count(scan.functions, function.name, &Function::name);
        if (count > 1) {
            problems.push_back(std::format("{} has {} suppressions", function.name, count));
        }
        if (!std::ranges::contains(rows, function.name, &SuppressedFunction::name)) {
            problems.push_back(
                std::format("{} ({}) has a misc-no-recursion suppression and no row in "
                            "kSuppressedFunctions",
                            function.name, at_line(function.file, function.line)));
        }
    }
    for (const SuppressedFunction& row : rows) {
        if (!std::ranges::contains(scan.functions, row.name, &Function::name)) {
            problems.push_back(std::format(
                "kSuppressedFunctions lists {}, which has no suppression in the source", row.name));
        }
        if (std::ranges::count(rows, row.name, &SuppressedFunction::name) > 1) {
            problems.push_back(std::format("kSuppressedFunctions lists {} twice", row.name));
        }
    }
    if (scan.functions.size() != rows.size()) {
        problems.push_back(std::format("{} suppressions in the source, {} rows in the table",
                                       scan.functions.size(), rows.size()));
    }
}

// The functions that hold a guard of a site other than the one in their row, with that site. The
// guard of parse_unary is the prefix one: it is taken after a prefix operator, and the expression
// guard of the callers is the one that bounds the cycle.
constexpr std::array kSecondGuards{
    SuppressedFunction{.name = "parse_unary", .bounded_by = DepthSite::prefix},
};

[[nodiscard]] std::string_view guard_site_expected_of(const SuppressedFunction& row) {
    const auto exception = std::ranges::find(kSecondGuards, row.name, &SuppressedFunction::name);
    return site_name(exception != kSecondGuards.end() ? exception->bounded_by : row.bounded_by);
}

// A function that holds a guard holds one of the site of its row.
void compare_own_guards(const Scan& scan, std::span<const SuppressedFunction> rows,
                        std::vector<std::string>& problems) {
    for (const Function& function : scan.functions) {
        const auto row = std::ranges::find(rows, function.name, &SuppressedFunction::name);
        if (row == rows.end()) {
            continue;
        }
        for (const std::string& site : function.guard_sites) {
            if (!site.empty() && site != guard_site_expected_of(*row)) {
                problems.push_back(
                    std::format("{} holds a DepthGuard of DepthSite::{}, and its row in "
                                "kSuppressedFunctions says {}",
                                function.name, site, guard_site_expected_of(*row)));
            }
        }
    }
}

// reaches[a][b]: the function b is called by a, directly or through other suppressed functions.
using Reach = std::vector<std::vector<bool>>;

[[nodiscard]] Reach direct_calls(const Scan& scan) {
    Reach reaches(scan.functions.size(), std::vector<bool>(scan.functions.size()));
    for (std::size_t caller = 0; caller < scan.functions.size(); ++caller) {
        for (const std::string& name : scan.functions.at(caller).callees) {
            const auto callee = std::ranges::find(scan.functions, name, &Function::name);
            reaches.at(caller).at(static_cast<std::size_t>(callee - scan.functions.begin())) = true;
        }
    }
    return reaches;
}

[[nodiscard]] Reach reachability(const Scan& scan) {
    Reach reaches = direct_calls(scan);
    const std::size_t count = scan.functions.size();
    for (std::size_t through = 0; through < count; ++through) {
        for (std::size_t from = 0; from < count; ++from) {
            if (!reaches.at(from).at(through)) {
                continue;
            }
            for (std::size_t to = 0; to < count; ++to) {
                reaches.at(from).at(to) = reaches.at(from).at(to) || reaches.at(through).at(to);
            }
        }
    }
    return reaches;
}

// The guard sites held in the cycle that a function is in: the functions that call it and that it
// calls, through the others, and itself.
[[nodiscard]] std::vector<std::string> guard_sites_of_cycle(const Scan& scan, const Reach& reaches,
                                                            std::size_t member) {
    std::vector<std::string> sites;
    for (std::size_t other = 0; other < scan.functions.size(); ++other) {
        const bool in_cycle =
            other == member || (reaches.at(member).at(other) && reaches.at(other).at(member));
        if (in_cycle) {
            const std::vector<std::string>& held = scan.functions.at(other).guard_sites;
            sites.insert(sites.end(), held.begin(), held.end());
        }
    }
    return sites;
}

// bounded_by is the site of some guard held in the cycle of the function. A cycle with no guard at
// all is the business of the cycle check.
void compare_cycle_sites(const Scan& scan, std::span<const SuppressedFunction> rows,
                         std::vector<std::string>& problems) {
    const Reach reaches = reachability(scan);
    for (const SuppressedFunction& row : rows) {
        const auto found = std::ranges::find(scan.functions, row.name, &Function::name);
        if (found == scan.functions.end()) {
            continue;
        }
        const std::vector<std::string> sites = guard_sites_of_cycle(
            scan, reaches, static_cast<std::size_t>(found - scan.functions.begin()));
        if (!sites.empty() && !std::ranges::contains(sites, site_name(row.bounded_by))) {
            problems.push_back(
                std::format("{} is bounded by DepthSite::{} in its row, and no function of its "
                            "cycle holds a guard of that site",
                            row.name, site_name(row.bounded_by)));
        }
    }
}

void compare_guards(const Scan& scan, std::span<const SuppressedFunction> rows,
                    std::span<const DepthSite> sites, std::vector<std::string>& problems) {
    const auto listed = [&](std::string_view name) {
        return std::ranges::any_of(sites, [&](DepthSite site) { return site_name(site) == name; });
    };
    const auto guards_of = [&](DepthSite site) {
        return std::ranges::count(scan.guards, site_name(site), &Guard::site);
    };
    for (const DepthSite site : sites) {
        if (guards_of(site) == 0) {
            problems.push_back(
                std::format("DepthSite::{} has no DepthGuard construction", site_name(site)));
        }
    }
    for (const Guard& guard : scan.guards) {
        if (!guard.site.empty() && !listed(guard.site)) {
            problems.push_back(
                std::format("{}: a DepthGuard names DepthSite::{}, which is not in kDepthSites",
                            at_line(guard.file, guard.line), guard.site));
        }
        if (guard.function.empty()) {
            problems.push_back(
                std::format("{}: a DepthGuard that is in no function with a misc-no-recursion "
                            "suppression",
                            at_line(guard.file, guard.line)));
        }
    }
    for (const SuppressedFunction& row : rows) {
        if (!std::ranges::contains(sites, row.bounded_by)) {
            problems.push_back(
                std::format("{} is bounded by a site that is not in kDepthSites", row.name));
        }
    }
    if (scan.guards.size() < sites.size()) {
        problems.push_back(std::format("{} DepthGuard constructions for {} DepthSite values",
                                       scan.guards.size(), sites.size()));
    }
}

// Every problem that the scan has against the tables, one message each. Empty means it agrees.
[[nodiscard]] std::vector<std::string> check_scan(const Scan& scan,
                                                  std::span<const SuppressedFunction> rows,
                                                  std::span<const DepthSite> sites) {
    std::vector<std::string> problems = scan.problems;
    compare_functions(scan, rows, problems);
    compare_guards(scan, rows, sites, problems);
    compare_own_guards(scan, rows, problems);
    compare_cycle_sites(scan, rows, problems);
    const std::vector<std::string> cycle = unguarded_cycle(scan);
    if (!cycle.empty()) {
        std::string names;
        for (const std::string& name : cycle) {
            names += names.empty() ? "" : ", ";
            names += name;
        }
        problems.push_back(
            std::format("these suppressed functions call each other in a cycle with no "
                        "DepthGuard in it: {}",
                        names));
    }
    return problems;
}

[[nodiscard]] std::vector<std::string> check_inventory(std::string_view source,
                                                       std::span<const SuppressedFunction> rows,
                                                       std::span<const DepthSite> sites) {
    return check_scan(scan_source(source), rows, sites);
}

// ----- The enumerators of DepthSite, read from the header -----

// The enumerators of `enum class DepthSite` in the text of parser_depth.hpp, in order, or none.
[[nodiscard]] std::vector<std::string> enumerators_of(std::string_view header) {
    std::string code;
    for (const Parts& line : read_lines(header)) {
        code += line.code;
        code += '\n';
    }
    const std::size_t keyword = code.find("enum class DepthSite");
    const std::size_t open = code.find('{', keyword);
    const std::size_t close = code.find('}', open);
    std::vector<std::string> names;
    if (keyword == std::string::npos || open == std::string::npos || close == std::string::npos) {
        return names;
    }
    const std::string body = code.substr(open + 1, close - open - 1);
    for (const auto piece : std::string_view{body} | std::views::split(',')) {
        const std::string_view text{piece};
        const std::size_t begin = text.find_first_not_of(" \n\t");
        if (begin == std::string_view::npos) {
            continue;
        }
        const std::size_t end = text.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", begin);
        names.emplace_back(text.substr(begin, end == std::string_view::npos ? end : end - begin));
    }
    return names;
}

[[nodiscard]] std::string listing(std::span<const std::string> problems) {
    std::string text;
    for (const std::string& problem : problems) {
        text += problem;
        text += '\n';
    }
    return text;
}

[[nodiscard]] bool mentions(std::span<const std::string> problems, std::string_view needle) {
    return std::ranges::any_of(problems,
                               [&](std::string_view problem) { return problem.contains(needle); });
}

// A synthetic source with its suppression words put in place: SUPPRESS_NEXT, SUPPRESS_BEGIN and
// SUPPRESS( stand for the three forms.
[[nodiscard]] std::string realize(std::string_view synthetic) {
    std::string text{synthetic};
    const auto put_in_place = [&text](std::string_view placeholder, std::string_view form) {
        for (std::size_t at = text.find(placeholder); at != std::string::npos;
             at = text.find(placeholder, at + form.size())) {
            text.replace(at, placeholder.size(), form);
        }
    };
    put_in_place("SUPPRESS_NEXT", std::string{kMarker} + "NEXTLINE");
    put_in_place("SUPPRESS_BEGIN", std::string{kMarker} + "BEGIN");
    put_in_place("SUPPRESS(", std::string{kMarker} + "(");
    return text;
}

[[nodiscard]] Scan scan_synthetic(std::string_view synthetic) {
    return scan_source(realize(synthetic));
}

[[nodiscard]] std::optional<std::string> read_repo_file(const std::filesystem::path& relative) {
    return nex_test::read_file_text(nex_test::repo_root() / relative);
}

// The listed files of the repository, or no value when one of them cannot be read.
[[nodiscard]] std::optional<std::vector<Source>>
read_sources(std::span<const std::string_view> files) {
    std::vector<Source> sources;
    for (const std::string_view file : files) {
        std::optional<std::string> text = read_repo_file(std::filesystem::path{file});
        if (!text.has_value()) {
            return std::nullopt;
        }
        sources.push_back(Source{.name = std::string{file}, .text = std::move(*text)});
    }
    return sources;
}

// ----- The real source -----

TEST(DepthInventory, TheSuppressionsAndTheGuardsOfTheParserAgreeWithTheTables) {
    const std::optional<std::vector<Source>> sources = read_sources(kGrammarFiles);
    ASSERT_TRUE(sources.has_value());
    const std::vector<std::string> problems =
        check_scan(scan_sources(*sources), nex::kSuppressedFunctions, nex::kDepthSites);
    EXPECT_TRUE(problems.empty()) << listing(problems);
}

TEST(DepthInventory, TheScanSeesTheSuppressionsAndTheGuardsThatAreThere) {
    // Not a pin of the numbers: a scan that finds nothing would agree with an empty table, so the
    // scan is shown to find the tables' own counts in the real source.
    const std::optional<std::vector<Source>> sources = read_sources(kGrammarFiles);
    ASSERT_TRUE(sources.has_value());
    const Scan scan = scan_sources(*sources);
    EXPECT_EQ(scan.functions.size(), nex::kSuppressedFunctions.size());
    EXPECT_GE(scan.guards.size(), nex::kDepthSites.size());
    EXPECT_GT(scan.functions.size(), 1U);
    for (const Function& function : scan.functions) {
        EXPECT_GT(function.last_line, function.line) << function.name;
    }
}

// The constructs of one line that the scan cannot see (see the header), by name.
[[nodiscard]] std::vector<std::string> blind_constructs_in(std::string_view line) {
    std::vector<std::string> found;
    const std::size_t first = line.find_first_not_of(" \t");
    const std::string_view text =
        first == std::string_view::npos ? std::string_view{} : line.substr(first);
    if (text.starts_with("//")) {
        return found;
    }
    for (const std::string_view blind : {"[&]", "[=]", "[this", "#define", "/*", "std::function"}) {
        if (text.contains(blind)) {
            found.emplace_back(blind);
        }
    }
    return found;
}

// A suppression of the next line with no check list: the marker and NEXTLINE, no parenthesis.
[[nodiscard]] bool has_bare_suppression(std::string_view line) {
    const std::string next{std::string{kMarker} + "NEXTLINE"};
    const std::size_t at = line.find(next);
    return at != std::string_view::npos && !line.substr(at + next.size()).starts_with('(');
}

// Every line of the text with a construct that the scan cannot see, one message each.
[[nodiscard]] std::vector<std::string> blind_lines_of(std::string_view text) {
    std::vector<std::string> found;
    std::size_t number = 0;
    for (std::size_t begin = 0; begin < text.size();) {
        const std::size_t end = std::min(text.find('\n', begin), text.size());
        const std::string_view line = text.substr(begin, end - begin);
        ++number;
        for (const std::string& blind : blind_constructs_in(line)) {
            found.push_back(std::format("line {}: {}", number, blind));
        }
        if (has_bare_suppression(line)) {
            found.push_back(std::format("line {}: a suppression with no check list", number));
        }
        begin = end + 1;
    }
    return found;
}

// The lines of the parser's files that the scan cannot see, and the files that cannot be read.
[[nodiscard]] std::vector<std::string> blind_lines_of_the_parser() {
    std::vector<std::string> found;
    for (const std::span<const std::string_view> files :
         {std::span<const std::string_view>{kGrammarFiles},
          std::span<const std::string_view>{kRecoveryFiles}}) {
        const std::optional<std::vector<Source>> sources = read_sources(files);
        if (!sources.has_value()) {
            found.emplace_back("a file of the parser cannot be read");
            continue;
        }
        for (const Source& source : *sources) {
            for (const std::string& line : blind_lines_of(source.text)) {
                found.push_back(std::format("{}: {}", source.name, line));
            }
        }
    }
    return found;
}

TEST(DepthInventory, TheParserHasNoneOfTheConstructsTheScanCannotSee) {
    // The calls and the lines that the scan is blind to: no lambda, no macro, no std::function, no
    // block comment, no suppression with no check list. (A function pointer is not looked for: the
    // call check would read the call through it as a call to nothing.)
    const std::vector<std::string> found = blind_lines_of_the_parser();
    EXPECT_TRUE(found.empty()) << listing(found);
    // The helpers see what they are for.
    EXPECT_EQ(blind_constructs_in("    auto f = [&] { return 1; };").size(), 1U);
    EXPECT_TRUE(blind_constructs_in("    // a [&] in a comment").empty());
    EXPECT_TRUE(has_bare_suppression(realize("// SUPPRESS_NEXT")));
    EXPECT_FALSE(has_bare_suppression(realize("// SUPPRESS_NEXT(misc-no-recursion)")));
}

TEST(DepthInventory, EveryDepthSiteIsAnEnumeratorAndEveryEnumeratorIsInTheList) {
    const std::optional<std::string> header = read_repo_file("compiler/frontend/parser_depth.hpp");
    ASSERT_TRUE(header.has_value());
    const std::vector<std::string> enumerators = enumerators_of(*header);
    const std::vector<std::string> listed =
        nex::kDepthSites |
        std::views::transform([](DepthSite site) { return std::string{site_name(site)}; }) |
        std::ranges::to<std::vector<std::string>>();
    EXPECT_EQ(enumerators, listed);
}

TEST(DepthInventory, TheRowsOfTheTableAreUniqueAndBoundedBySitesOfTheList) {
    for (const SuppressedFunction& row : nex::kSuppressedFunctions) {
        EXPECT_EQ(
            std::ranges::count(nex::kSuppressedFunctions, row.name, &SuppressedFunction::name), 1)
            << row.name;
        EXPECT_TRUE(std::ranges::contains(nex::kDepthSites, row.bounded_by)) << row.name;
    }
}

// The C++ files of compiler/ and tools/, as paths from the repository root with "/".
[[nodiscard]] std::vector<std::string> repo_sources() {
    std::vector<std::string> paths;
    for (const char* directory : {"compiler", "tools"}) {
        std::error_code error;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 nex_test::repo_root() / directory, error)) {
            const std::string name = entry.path().filename().string();
            if (name.ends_with(".cpp") || name.ends_with(".hpp")) {
                paths.push_back(
                    entry.path().lexically_relative(nex_test::repo_root()).generic_string());
            }
        }
    }
    return paths;
}

// Whether the inventory covers the file, so it may hold a suppression or a guard: the path from the
// root, never the name alone, so another file of the same name is not one.
[[nodiscard]] bool may_recurse(std::string_view path) {
    return path == kDepthHeader || std::ranges::contains(kGrammarFiles, path);
}

// What the scan finds in a file that holds no recursion: nothing, and nothing that it cannot read.
[[nodiscard]] std::string trace_in(const std::filesystem::path& path) {
    const std::optional<std::string> text = nex_test::read_file_text(path);
    if (!text.has_value()) {
        return std::format("{} cannot be read", path.string());
    }
    const Scan scan = scan_source(*text);
    const bool clean = scan.functions.empty() && scan.guards.empty() && scan.problems.empty();
    return clean ? std::string{} : std::format("{} holds a suppression or a guard", path.string());
}

// A recursive function added to another file (the lexer, the recovery scanner, the driver) with the
// same suppression is not in the inventory, so none may carry one.
TEST(DepthInventory, NoOtherFileOfTheCompilerOrTheToolsHoldsASuppressionOrAGuard) {
    std::vector<std::string> traces;
    std::size_t files = 0;
    for (const std::string& path : repo_sources()) {
        if (may_recurse(path)) {
            continue;
        }
        const std::string trace = trace_in(nex_test::repo_root() / path);
        if (!trace.empty()) {
            traces.push_back(trace);
        }
        ++files;
    }
    EXPECT_TRUE(traces.empty()) << listing(traces);
    EXPECT_GT(files, 15U);
}

TEST(DepthInventory, OnlyTheListedPathsMayHoldRecursion) {
    EXPECT_TRUE(may_recurse("compiler/frontend/parser.cpp"));
    EXPECT_FALSE(may_recurse("compiler/frontend/parser_recovery.cpp"));
    EXPECT_FALSE(may_recurse("compiler/frontend/detail/parser.cpp"));
    EXPECT_FALSE(may_recurse("tools/parser.cpp"));
}

// ----- The scanner on synthetic source -----

constexpr std::array kTwoSites{DepthSite::type, DepthSite::block};

constexpr std::array kTwoRows{
    SuppressedFunction{.name = "parse_type", .bounded_by = DepthSite::type},
    SuppressedFunction{.name = "parse_block", .bounded_by = DepthSite::block},
};

// Two functions that call each other, each with the suppression and a guard of its own site.
constexpr std::string_view kGoodSource = R"(class Parser {
    // SUPPRESS_NEXT(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<TypeId> parse_type() {
        const DepthGuard guard{depth_, DepthSite::type};
        return parse_block();
    }

    // SUPPRESS_NEXT(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<StmtId> parse_block() {
        const DepthGuard guard{depth_, DepthSite::block};
        return parse_type();
    }
};
)";

[[nodiscard]] std::vector<std::string>
check_two(std::string_view source, std::span<const SuppressedFunction> rows = kTwoRows,
          std::span<const DepthSite> sites = kTwoSites) {
    return check_inventory(realize(source), rows, sites);
}

// The good source with more text in the class, after its last function.
[[nodiscard]] std::string with_functions(std::string_view added) {
    std::string result{kGoodSource};
    result.insert(result.rfind("};"), added);
    return result;
}

[[nodiscard]] std::string replaced(std::string_view text, std::string_view from,
                                   std::string_view to) {
    std::string result{text};
    const std::size_t at = result.find(from);
    if (at != std::string::npos) {
        result.replace(at, from.size(), to);
    }
    return result;
}

TEST(DepthInventoryScanner, ASourceThatAgreesWithItsTablesHasNoProblem) {
    const std::vector<std::string> problems = check_two(kGoodSource);
    EXPECT_TRUE(problems.empty()) << listing(problems);
    const Scan scan = scan_synthetic(kGoodSource);
    ASSERT_EQ(scan.functions.size(), 2U);
    EXPECT_EQ(scan.functions.at(0).name, "parse_type");
    EXPECT_EQ(scan.functions.at(0).line, 3U);
    EXPECT_EQ(scan.functions.at(0).last_line, 6U);
    EXPECT_EQ(scan.functions.at(1).name, "parse_block");
    EXPECT_EQ(scan.functions.at(1).callees, std::vector<std::string>{"parse_type"});
    ASSERT_EQ(scan.guards.size(), 2U);
    EXPECT_EQ(scan.guards.at(1).site, "block");
    EXPECT_EQ(scan.guards.at(1).function, "parse_block");
}

TEST(DepthInventoryScanner, AGuardOfAnotherSiteThanItsRowIsReported) {
    // parse_block's row says block, and its guard names type: the guard is on the wrong site.
    const std::string source = replaced(kGoodSource, "DepthSite::block};", "DepthSite::type};");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "parse_block holds a DepthGuard of DepthSite::type, and its row "
                                   "in kSuppressedFunctions says block"))
        << listing(problems);
    // A guard on the right site, in a function whose row is the second guard of the list, is fine.
    const std::string unary = R"(class P {
    // SUPPRESS_NEXT(misc-no-recursion): x
    int parse_unary() {
        const DepthGuard guard{depth_, DepthSite::prefix};
        return parse_unary();
    }
};
)";
    const std::array rows{SuppressedFunction{.name = "parse_unary", .bounded_by = DepthSite::type}};
    const std::array sites{DepthSite::prefix, DepthSite::type};
    const std::vector<std::string> unary_problems = check_two(unary, rows, sites);
    EXPECT_FALSE(mentions(unary_problems, "holds a DepthGuard of")) << listing(unary_problems);
}

TEST(DepthInventoryScanner, ARowWhoseSiteHasNoGuardInItsCycleIsReported) {
    // parse_c and parse_d call each other, in a cycle of their own: parse_c holds a type guard and
    // parse_d's row says block, a site that nothing in that cycle holds (parse_block is in the
    // other one).
    const std::string source = with_functions(R"(    // SUPPRESS_NEXT(misc-no-recursion): x
    [[nodiscard]] int parse_c() {
        const DepthGuard guard{depth_, DepthSite::type};
        return parse_d();
    }
    // SUPPRESS_NEXT(misc-no-recursion): x
    [[nodiscard]] int parse_d() {
        return parse_c();
    }
)");
    std::array rows{kTwoRows[0], kTwoRows[1],
                    SuppressedFunction{.name = "parse_c", .bounded_by = DepthSite::type},
                    SuppressedFunction{.name = "parse_d", .bounded_by = DepthSite::block}};
    const std::vector<std::string> problems = check_two(source, rows);
    ASSERT_EQ(problems.size(), 1U) << listing(problems);
    EXPECT_TRUE(mentions(problems, "parse_d is bounded by DepthSite::block in its row, and no "
                                   "function of its cycle holds a guard of that site"));
    rows.at(3).bounded_by = DepthSite::type;
    EXPECT_TRUE(check_two(source, rows).empty());
}

TEST(DepthInventoryScanner, ASuppressionWithNoRowIsReported) {
    // A recursive function added with the suppression and not listed.
    const std::string source = with_functions(R"(    // SUPPRESS_NEXT(misc-no-recursion): x
    [[nodiscard]] int parse_new() {
        return parse_new();
    }
)");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "parse_new (line 14) has a misc-no-recursion suppression"))
        << listing(problems);
    EXPECT_TRUE(mentions(problems, "3 suppressions in the source, 2 rows")) << listing(problems);
}

TEST(DepthInventoryScanner, ASuppressedFunctionWithNoGuardAnywhereInItsCycleIsReported) {
    // Two new functions call each other, are suppressed, are in the table, and hold no guard. The
    // guards that exist are in other functions and are not in their cycle.
    const std::string source = with_functions(R"(    // SUPPRESS_NEXT(misc-no-recursion): x
    [[nodiscard]] int parse_a() {
        return parse_b();
    }
    // SUPPRESS_NEXT(misc-no-recursion): x
    [[nodiscard]] int parse_b() {
        return parse_a();
    }
)");
    std::array rows{kTwoRows[0], kTwoRows[1],
                    SuppressedFunction{.name = "parse_a", .bounded_by = DepthSite::type},
                    SuppressedFunction{.name = "parse_b", .bounded_by = DepthSite::type}};
    const std::vector<std::string> problems = check_two(source, rows);
    ASSERT_EQ(problems.size(), 1U) << listing(problems);
    EXPECT_TRUE(mentions(problems, "in a cycle with no DepthGuard in it: parse_a, parse_b"))
        << listing(problems);
}

TEST(DepthInventoryScanner, ASelfRecursiveFunctionWithNoGuardIsReportedAndAGuardedOneIsNot) {
    const std::string source = R"(class P {
    // SUPPRESS_NEXT(misc-no-recursion): x
    int parse_type() {
        return parse_type();
    }
    // SUPPRESS_NEXT(misc-no-recursion): x
    int parse_block() {
        const DepthGuard guard{depth_, DepthSite::block};
        return parse_block();
    }
};
)";
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "with no DepthGuard in it: parse_type")) << listing(problems);
    EXPECT_FALSE(mentions(problems, "parse_block")) << listing(problems);
    EXPECT_TRUE(mentions(problems, "DepthSite::type has no DepthGuard construction"));
}

TEST(DepthInventoryScanner, AGuardThatNamesNoSiteOfTheListIsReported) {
    const std::string source = replaced(kGoodSource, "DepthSite::block", "DepthSite::unlisted");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "names DepthSite::unlisted, which is not in kDepthSites"))
        << listing(problems);
    // The site that lost its guard is missing too.
    EXPECT_TRUE(mentions(problems, "DepthSite::block has no DepthGuard construction"));
}

TEST(DepthInventoryScanner, ARowWithNoFunctionIsReported) {
    std::array rows{kTwoRows[0], kTwoRows[1],
                    SuppressedFunction{.name = "parse_gone", .bounded_by = DepthSite::type}};
    const std::vector<std::string> problems = check_two(kGoodSource, rows);
    EXPECT_TRUE(
        mentions(problems, "kSuppressedFunctions lists parse_gone, which has no suppression"))
        << listing(problems);
    EXPECT_TRUE(mentions(problems, "2 suppressions in the source, 3 rows"));
}

TEST(DepthInventoryScanner, ASiteWithNoGuardIsReported) {
    // The guard of the block site is removed, and the site is still in the list.
    const std::string source =
        replaced(kGoodSource, "        const DepthGuard guard{depth_, DepthSite::block};\n", "");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "DepthSite::block has no DepthGuard construction"))
        << listing(problems);
}

TEST(DepthInventoryScanner, AGuardOutsideASuppressedFunctionIsReported) {
    const std::string source = with_functions(R"(    int helper() {
        const DepthGuard guard{depth_, DepthSite::type};
        return 0;
    }
)");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "a DepthGuard that is in no function with a misc-no-recursion"))
        << listing(problems);
}

TEST(DepthInventoryScanner, AGuardWithNoSiteOnItsLineIsReported) {
    const std::string source = replaced(kGoodSource, "DepthGuard guard{depth_, DepthSite::block}",
                                        "DepthGuard guard{depth_, site}");
    const std::vector<std::string> problems = check_two(source);
    EXPECT_TRUE(mentions(problems, "a DepthGuard construction that names no DepthSite"))
        << listing(problems);
}

TEST(DepthInventoryScanner, OnlyLinesOfCodeAreCountedNeverSubstringsOrComments) {
    // The guard of the block site is only in a comment, in a string, and in a type name that
    // contains the word: none counts, so the site has no guard. A suppression of another check is
    // no suppression of the recursion check, and a mention of the check name is no suppression.
    const std::string source = R"(class Parser {
    // SUPPRESS_NEXT(misc-no-recursion): bounded by the parser depth guard
    [[nodiscard]] Parsed<TypeId> parse_type() {
        const DepthGuard guard{depth_, DepthSite::type};
        // const DepthGuard guard{depth_, DepthSite::block};
        const char* text = "DepthGuard guard{depth_, DepthSite::block}";
        const MyDepthGuard other{depth_, DepthSite::block};
        /* const DepthGuard hidden{depth_, DepthSite::block}; */
        return parse_type();
    }
    // SUPPRESS_NEXT(misc-include-cleaner): another check
    int other() { return 0; }
    // the misc-no-recursion suppression lines are listed in the style guide
    int more() { return 0; }
};
)";
    const std::vector<std::string> problems = check_two(source, std::array{kTwoRows[0]}, kTwoSites);
    // The site that has no guard, and the count that follows from it: nothing else.
    EXPECT_EQ(problems.size(), 2U) << listing(problems);
    EXPECT_TRUE(mentions(problems, "DepthSite::block has no DepthGuard construction"));
    EXPECT_TRUE(mentions(problems, "1 DepthGuard constructions for 2 DepthSite values"));
    const Scan scan = scan_synthetic(source);
    EXPECT_EQ(scan.functions.size(), 1U);
    EXPECT_EQ(scan.guards.size(), 1U);
}

TEST(DepthInventoryScanner, ASuppressionWithNoFunctionUnderItIsReported) {
    const std::vector<std::string> problems =
        check_two("class P {\n    // SUPPRESS_NEXT(misc-no-recursion): x\n};\n");
    EXPECT_TRUE(mentions(problems, "line 2: the misc-no-recursion suppression has no function"))
        << listing(problems);
    const std::vector<std::string> block = check_two("// SUPPRESS_BEGIN(misc-no-recursion)\n");
    EXPECT_TRUE(mentions(block, "a block suppression of misc-no-recursion is not supported"));
}

TEST(DepthInventoryScanner, ASameLineSuppressionNamesTheFunctionOnItsLine) {
    const std::string source = R"(int parse_type() { // SUPPRESS(misc-no-recursion): x
    const DepthGuard guard{depth_, DepthSite::type};
    return parse_type();
}
)";
    const Scan scan = scan_synthetic(source);
    ASSERT_EQ(scan.functions.size(), 1U);
    EXPECT_EQ(scan.functions.at(0).name, "parse_type");
    EXPECT_EQ(scan.functions.at(0).line, 1U);
    EXPECT_EQ(scan.functions.at(0).last_line, 4U);
    EXPECT_EQ(scan.functions.at(0).guards, 1U);
}

TEST(DepthInventoryScanner, TheEnumeratorsAreReadFromTheEnumAndNotFromItsComments) {
    const std::vector<std::string> names = enumerators_of(R"(
// enum class DepthSite { not_this };
enum class DepthSite : std::ptrdiff_t {
    // one, two
    first,
    second = 5,  // third,
    third
};
enum class Other { fourth };
)");
    EXPECT_EQ(names, (std::vector<std::string>{"first", "second", "third"}));
}

// ----- The call graph of every function -----

// The code of the text as tokens: names and numbers, "::", "->" and single characters.
[[nodiscard]] std::vector<std::string> code_tokens(std::string_view text) {
    std::vector<std::string> tokens;
    for (const Parts& line : read_lines(text)) {
        const std::string_view code = line.code;
        for (std::size_t index = 0; index < code.size();) {
            std::size_t length = 1;
            if (is_identifier_char(code[index])) {
                while (index + length < code.size() && is_identifier_char(code[index + length])) {
                    ++length;
                }
            } else if (code.substr(index).starts_with("::") ||
                       code.substr(index).starts_with("->")) {
                length = 2;
            }
            if (code[index] != ' ' && code[index] != '\t') {
                tokens.emplace_back(code.substr(index, length));
            }
            index += length;
        }
    }
    return tokens;
}

using Tokens = std::span<const std::string>;

// The token at the index, or nothing past the end.
[[nodiscard]] std::string_view token_at(Tokens tokens, std::size_t index) noexcept {
    return index < tokens.size() ? std::string_view{tokens[index]} : std::string_view{};
}

// The index after the bracket that closes the ( or { at open, or the end.
[[nodiscard]] std::size_t after_group(Tokens tokens, std::size_t open) noexcept {
    const std::string_view opener = tokens[open];
    const std::string_view closer = opener == "(" ? ")" : "}";
    std::size_t depth = 0;
    for (std::size_t index = open; index < tokens.size(); ++index) {
        depth += tokens[index] == opener ? 1U : 0U;
        if (tokens[index] == closer && --depth == 0) {
            return index + 1;
        }
    }
    return tokens.size();
}

// The index after the template arguments that start at open, or open when no list of them does.
[[nodiscard]] std::size_t after_template_arguments(Tokens tokens, std::size_t open) noexcept {
    if (token_at(tokens, open) != "<") {
        return open;
    }
    std::size_t depth = 0;
    for (std::size_t index = open; index < tokens.size(); ++index) {
        const std::string_view token = tokens[index];
        if (token == "<") {
            ++depth;
        } else if (token == ">") {
            if (--depth == 0) {
                return index + 1;
            }
        } else if (!is_identifier_char(token.front()) && token != "::" && token != "," &&
                   token != "*" && token != "&") {
            break;
        }
    }
    return open;
}

// Past what may stand between the parameters of a function and its body or its initializers.
[[nodiscard]] std::size_t after_specifiers(Tokens tokens, std::size_t index) noexcept {
    constexpr std::array<std::string_view, 5> kSpecifiers{"const", "noexcept", "override", "final",
                                                          "&"};
    while (std::ranges::contains(kSpecifiers, token_at(tokens, index))) {
        const bool conditional = tokens[index] == "noexcept" && token_at(tokens, index + 1) == "(";
        index = conditional ? after_group(tokens, index + 1) : index + 1;
    }
    if (token_at(tokens, index) == "->") {
        while (index < tokens.size() && tokens[index] != "{" && tokens[index] != ";") {
            ++index;
        }
    }
    return index;
}

// Past the initializers of a constructor, from the token after its ":".
[[nodiscard]] std::size_t after_initializers(Tokens tokens, std::size_t index) noexcept {
    while (index < tokens.size()) {
        while (index < tokens.size() &&
               (is_identifier_char(tokens[index].front()) || tokens[index] == "::")) {
            index = after_template_arguments(tokens, index + 1);
        }
        if (token_at(tokens, index) != "{" && token_at(tokens, index) != "(") {
            break;
        }
        index = after_group(tokens, index);
        if (token_at(tokens, index) != ",") {
            break;
        }
        ++index;
    }
    return index;
}

struct Definition {
    std::string name;
    // The tokens from the one after the name to the end of the body, and the brace of the body.
    std::size_t begin = 0;
    std::size_t body = 0;
    std::size_t end = 0;
};

// The definition of the function whose name is at the index, if that is one.
[[nodiscard]] std::optional<Definition> definition_at(Tokens tokens, std::size_t name) {
    constexpr std::array<std::string_view, 12> kNotNames{
        "if",     "for",      "while",    "switch",        "catch",     "return",
        "sizeof", "decltype", "noexcept", "static_assert", "constexpr", "alignof"};
    if (!is_identifier_char(tokens[name].front()) || token_at(tokens, name + 1) != "(" ||
        std::ranges::contains(kNotNames, std::string_view{tokens[name]})) {
        return std::nullopt;
    }
    std::size_t next = after_specifiers(tokens, after_group(tokens, name + 1));
    if (token_at(tokens, next) == ":") {
        next = after_initializers(tokens, next + 1);
    }
    if (token_at(tokens, next) != "{") {
        return std::nullopt;
    }
    return Definition{
        .name = tokens[name], .begin = name + 1, .body = next, .end = after_group(tokens, next)};
}

// Whether the name at the index is a call of it, or a reference to the member of the parser.
[[nodiscard]] bool refers_to_function(Tokens tokens, std::size_t index) noexcept {
    return token_at(tokens, after_template_arguments(tokens, index + 1)) == "(" ||
           (index >= 2 && tokens[index - 1] == "::" && tokens[index - 2] == "Parser");
}

// Each function of the source, and the functions of the source that its bodies name.
using CallGraph = std::map<std::string, std::set<std::string>>;

[[nodiscard]] CallGraph call_graph(std::string_view source) {
    const std::vector<std::string> tokens = code_tokens(source);
    std::vector<Definition> definitions;
    CallGraph graph;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        if (std::optional<Definition> definition = definition_at(tokens, index)) {
            graph[definition->name];
            // Past the parameters and the initializers: `member(x) {` there is no definition.
            index = definition->body;
            definitions.push_back(std::move(*definition));
        }
    }
    for (const Definition& definition : definitions) {
        for (std::size_t index = definition.begin; index < definition.end; ++index) {
            if (graph.contains(tokens[index]) && refers_to_function(tokens, index)) {
                graph[definition.name].insert(tokens[index]);
            }
        }
    }
    return graph;
}

[[nodiscard]] bool reaches_itself(const CallGraph& graph, std::string_view start) {
    std::set<std::string> seen;
    std::vector<std::string> waiting{std::string{start}};
    while (!waiting.empty()) {
        const std::string name = std::move(waiting.back());
        waiting.pop_back();
        for (const std::string& callee : graph.at(name)) {
            if (callee == start) {
                return true;
            }
            if (seen.insert(callee).second) {
                waiting.push_back(callee);
            }
        }
    }
    return false;
}

// The functions that can reach themselves and are not in the table, and those of the table that
// cannot: the second shows a definition or a call that this scan did not read.
[[nodiscard]] std::vector<std::string>
recursion_problems(std::string_view source, std::span<const SuppressedFunction> rows) {
    const CallGraph graph = call_graph(source);
    std::vector<std::string> problems;
    for (const auto& [name, callees] : graph) {
        if (reaches_itself(graph, name) &&
            !std::ranges::contains(rows, name, &SuppressedFunction::name)) {
            problems.push_back(
                std::format("{} can reach itself and is not in kSuppressedFunctions", name));
        }
    }
    for (const SuppressedFunction& row : rows) {
        const std::string name{row.name};
        if (!graph.contains(name) || !reaches_itself(graph, name)) {
            problems.push_back(std::format(
                "{} is in kSuppressedFunctions and the call graph shows no way back to it", name));
        }
    }
    return problems;
}

// The text of the parser: the grammar files and the recovery scan that they call, one after the
// other.
[[nodiscard]] std::optional<std::string> parser_sources() {
    std::string text;
    for (const std::span<const std::string_view> files :
         {std::span<const std::string_view>{kGrammarFiles},
          std::span<const std::string_view>{kRecoveryFiles}}) {
        const std::optional<std::vector<Source>> sources = read_sources(files);
        if (!sources.has_value()) {
            return std::nullopt;
        }
        for (const Source& source : *sources) {
            text += source.text;
        }
    }
    return text;
}

TEST(DepthInventory, EveryFunctionOfTheParserThatCanReachItselfIsInTheInventory) {
    const std::optional<std::string> source = parser_sources();
    ASSERT_TRUE(source.has_value());
    const std::vector<std::string> problems =
        recursion_problems(*source, nex::kSuppressedFunctions);
    EXPECT_TRUE(problems.empty()) << listing(problems);
    // The graph holds the functions that are not recursive too.
    const CallGraph graph = call_graph(*source);
    EXPECT_GT(graph.size(), 2 * nex::kSuppressedFunctions.size());
    EXPECT_TRUE(graph.contains("parse_path"));
    EXPECT_TRUE(graph.contains("Parser"));
}

// The parser's text with two functions that have no suppression and no row. The one calls itself,
// and the other is called by parse_path and calls it back. Empty when the text could not be
// planted.
[[nodiscard]] std::string with_planted_recursion(std::string_view source) {
    constexpr std::string_view kPaths = "// ----- Paths -----\n";
    constexpr std::string_view kFirst = "const Parsed<Token> first = expect_name();";
    const std::string alone =
        replaced(source, kPaths,
                 "    int planted_alone(int left) {\n"
                 "        return left > 0 ? planted_alone(left - 1) : 0;\n"
                 "    }\n"
                 "    void planted_partner() { static_cast<void>(parse_path(\n"
                 "        PathEnd::whole)); }\n");
    const std::string planted = replaced(
        alone, kFirst, "planted_partner();\n        const Parsed<Token> first = expect_name();");
    return source.contains(kPaths) && source.contains(kFirst) ? planted : std::string{};
}

// The negative control. The scan of the suppressions sees nothing wrong with the planted parser.
TEST(DepthInventory, ARecursiveFunctionPlantedInTheParserWithNoSuppressionIsReported) {
    const std::optional<std::string> source = parser_sources();
    ASSERT_TRUE(source.has_value());
    const std::string planted = with_planted_recursion(*source);
    ASSERT_FALSE(planted.empty());
    EXPECT_TRUE(check_inventory(planted, nex::kSuppressedFunctions, nex::kDepthSites).empty());
    const std::vector<std::string> problems =
        recursion_problems(planted, nex::kSuppressedFunctions);
    EXPECT_EQ(problems.size(), 3U) << listing(problems);
    EXPECT_TRUE(mentions(problems, "planted_alone can reach itself")) << listing(problems);
    EXPECT_TRUE(mentions(problems, "planted_partner can reach itself")) << listing(problems);
    EXPECT_TRUE(mentions(problems, "parse_path can reach itself")) << listing(problems);
}

TEST(DepthInventoryGraph, TheCallsOfEveryKindOfDefinitionAreRead) {
    constexpr std::string_view kSource = R"code(class P {
    P(int x) noexcept : first_{make(x)}, second_(x) { start(); }
    [[nodiscard]] static constexpr int make(int x) noexcept(true) { return x; }
    void start() const { if (ready()) { helper<int, std::pair<a, b>>(); } }
    auto ready() -> bool { return std::ranges::any_of(all_, &Parser::start); }
    template <typename T, typename U> void helper() {
        // planted_in_a_comment() and "make(1)" in a string are no calls
        const char* text = "start()";
        other_.make(1);
    }
};
)code";
    const CallGraph graph = call_graph(kSource);
    const CallGraph expected{{"P", {"make", "start"}},
                             {"helper", {"make"}},
                             {"make", {}},
                             {"ready", {"start"}},
                             {"start", {"helper", "ready"}}};
    EXPECT_EQ(graph, expected);
    EXPECT_TRUE(reaches_itself(graph, "start"));
    EXPECT_FALSE(reaches_itself(graph, "make"));
}

TEST(DepthInventoryGraph, ARowThatTheGraphShowsNoWayBackToIsReported) {
    constexpr std::array kRows{
        SuppressedFunction{.name = "parse_type", .bounded_by = DepthSite::type}};
    EXPECT_TRUE(recursion_problems("int parse_type() { return parse_type(); }", kRows).empty());
    EXPECT_TRUE(mentions(recursion_problems("int parse_type() { return 0; }", kRows),
                         "parse_type is in kSuppressedFunctions and the call graph shows no way"));
}

// ----- Which files the scan reads -----

// Whether the file is part of the parser: by its name, or because its code declares the class
// Parser or defines a member of it.
[[nodiscard]] bool is_parser_file(std::string_view path, std::string_view text) {
    if (std::filesystem::path{path}.filename().string().starts_with("parser")) {
        return true;
    }
    const std::vector<std::string> tokens = code_tokens(text);
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        const bool declared = tokens[index] == "class" && token_at(tokens, index + 1) == "Parser";
        const bool member = tokens[index] == "Parser" && token_at(tokens, index + 1) == "::";
        if (declared || member) {
            return true;
        }
    }
    return false;
}

// The listed files against the parser files that are there, one message each.
[[nodiscard]] std::vector<std::string> file_list_problems(std::span<const std::string> listed,
                                                          std::span<const std::string> found) {
    std::vector<std::string> problems;
    for (const std::string& file : listed) {
        if (std::ranges::count(listed, file) > 1) {
            problems.push_back(std::format("{} is listed twice", file));
        }
        if (!std::ranges::contains(found, file)) {
            problems.push_back(std::format("{} is listed and is not there", file));
        }
    }
    for (const std::string& file : found) {
        if (!std::ranges::contains(listed, file)) {
            problems.push_back(std::format("{} is a parser file and is not listed", file));
        }
    }
    return problems;
}

TEST(DepthInventory, TheListedFilesAreTheFilesOfTheParser) {
    std::vector<std::string> listed{std::string{kDepthHeader}};
    listed.insert(listed.end(), kGrammarFiles.begin(), kGrammarFiles.end());
    listed.insert(listed.end(), kRecoveryFiles.begin(), kRecoveryFiles.end());
    std::vector<std::string> found;
    for (const std::string& path : repo_sources()) {
        const std::optional<std::string> text = read_repo_file(std::filesystem::path{path});
        ASSERT_TRUE(text.has_value()) << path;
        if (is_parser_file(path, *text)) {
            found.push_back(path);
        }
    }
    const std::vector<std::string> problems = file_list_problems(listed, found);
    EXPECT_TRUE(problems.empty()) << listing(problems);
}

TEST(DepthInventoryFiles, AMissingAnUnlistedAndARepeatedFileAreReported) {
    const std::vector<std::string> listed{"a/parser.cpp", "a/parser.cpp", "a/parser_gone.cpp"};
    const std::vector<std::string> found{"a/parser.cpp", "a/detail/parser_new.hpp"};
    const std::vector<std::string> problems = file_list_problems(listed, found);
    EXPECT_TRUE(mentions(problems, "a/parser.cpp is listed twice")) << listing(problems);
    EXPECT_TRUE(mentions(problems, "a/parser_gone.cpp is listed and is not there"))
        << listing(problems);
    EXPECT_TRUE(mentions(problems, "a/detail/parser_new.hpp is a parser file and is not listed"))
        << listing(problems);
    const std::vector<std::string> agreeing{"a/parser.cpp"};
    EXPECT_TRUE(file_list_problems(agreeing, agreeing).empty());
}

TEST(DepthInventoryFiles, AFileOfTheParserIsKnownByItsNameOrItsCode) {
    EXPECT_TRUE(is_parser_file("compiler/frontend/detail/parser_state.hpp", ""));
    EXPECT_TRUE(is_parser_file("compiler/frontend/detail/items.cpp", "void Parser::parse() {}"));
    EXPECT_TRUE(is_parser_file("tools/other.hpp", "class Parser {};"));
    EXPECT_FALSE(is_parser_file("compiler/frontend/syntax.hpp", "// Parser::parse, class Parser"));
    EXPECT_FALSE(is_parser_file("compiler/frontend/lexer.cpp", "class ParserState {};"));
}

// ----- The scan over several files -----

// Two files whose functions call each other, with definitions outside their class.
constexpr std::string_view kFirstFile = R"(// SUPPRESS_NEXT(misc-no-recursion): x
Parsed<TypeId> Parser::parse_type() {
    const DepthGuard guard{depth_, DepthSite::type};
    return parse_block();
}
)";
constexpr std::string_view kSecondFile = R"(// SUPPRESS_NEXT(misc-no-recursion): x
Parsed<StmtId> Parser::parse_block() {
    const DepthGuard guard{depth_, DepthSite::block};
    return parse_type();
}
)";

[[nodiscard]] std::array<Source, 2> two_files(std::string_view first, std::string_view second) {
    return {Source{.name = "a.cpp", .text = realize(first)},
            Source{.name = "b.cpp", .text = realize(second)}};
}

TEST(DepthInventoryScanner, TheCallsAndTheGuardsOfTwoFilesAreOneSet) {
    const Scan scan = scan_sources(two_files(kFirstFile, kSecondFile));
    const std::vector<std::string> problems = check_scan(scan, kTwoRows, kTwoSites);
    EXPECT_TRUE(problems.empty()) << listing(problems);
    ASSERT_EQ(scan.functions.size(), 2U);
    EXPECT_EQ(scan.functions.at(0).name, "parse_type");
    EXPECT_EQ(scan.functions.at(0).callees, std::vector<std::string>{"parse_block"});
    EXPECT_EQ(scan.functions.at(1).callees, std::vector<std::string>{"parse_type"});
    EXPECT_EQ(scan.guards.at(1).function, "parse_block");
    // The graph of every function sees the same cycle.
    const std::string joined = realize(kFirstFile) + realize(kSecondFile);
    EXPECT_TRUE(recursion_problems(joined, kTwoRows).empty());
}

TEST(DepthInventoryScanner, ACycleThroughTwoFilesWithNoGuardIsReported) {
    const std::string first =
        replaced(kFirstFile, "    const DepthGuard guard{depth_, DepthSite::type};\n", "");
    const std::string second =
        replaced(kSecondFile, "    const DepthGuard guard{depth_, DepthSite::block};\n", "");
    const std::vector<std::string> problems =
        check_scan(scan_sources(two_files(first, second)), kTwoRows, kTwoSites);
    EXPECT_TRUE(mentions(problems, "in a cycle with no DepthGuard in it: parse_type, parse_block"))
        << listing(problems);
}

TEST(DepthInventoryScanner, AProblemNamesItsFile) {
    const std::string second = replaced(kSecondFile, "DepthSite::block}", "site}");
    const std::vector<std::string> problems =
        check_scan(scan_sources(two_files(kFirstFile, second)), kTwoRows, kTwoSites);
    EXPECT_TRUE(mentions(problems, "b.cpp line 3: a DepthGuard construction that names no"))
        << listing(problems);
}

TEST(DepthInventoryScanner, ASuppressionOverADeclarationIsReported) {
    const std::vector<std::string> problems = check_two(R"(class Parser {
    // SUPPRESS_NEXT(misc-no-recursion): x
    Parsed<TypeId> parse_type();
    int helper() { return 0; }
};
)");
    EXPECT_TRUE(mentions(problems, "parse_type (line 3): the suppression is on a declaration"))
        << listing(problems);
    // A ";" inside the parentheses or the body is no declaration.
    const Scan scan = scan_synthetic(R"(// SUPPRESS_NEXT(misc-no-recursion): x
int parse_type(int count = Value{}) {
    return parse_type(count);
}
)");
    EXPECT_TRUE(scan.problems.empty()) << listing(scan.problems);
    ASSERT_EQ(scan.functions.size(), 1U);
    EXPECT_EQ(scan.functions.at(0).last_line, 4U);
}

}  // namespace
