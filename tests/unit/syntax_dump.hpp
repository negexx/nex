// The canonical text of a syntax tree, for tests (slice 3, step 4b). It is not a contract: no
// command prints it except nex_syntax_dump, and the format may change with the tree.
//
// dump prints one node per line, in source order from items(): the category and index of the
// node, its kind, its span as begin..end, every field (names as their text and offsets, the
// spelling and kind of a literal, the flags such as pub, the node kinds of the import tail), and
// the children, indented two spaces under their parent. A list of names is written in brackets.
// It reads the tree through the public accessors only and walks it with an explicit stack.
//
// The indentation makes the text quadratic in the depth of the tree, so dump is for ordinary
// shapes (a few dozen levels, a thousand siblings). Never run it on a long chain: a 255-level
// nesting or a 100,000-term chain is checked with validate_syntax and digest, which are linear.
#pragma once

#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"

#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>

namespace nex_test {

// What the dump prints. The defaults give the full dump. The field-sensitivity test turns the
// offsets off (no #index, no begin..end, no offsets on names) and the header off, and it can leave
// out one field, named by its label as the dump writes it: pub, name, path, tail, alias (the alias
// of an import item), type, args, element, length, kind, spelling, init, inner, op, operand, lhs,
// rhs, callee, base, subscript, lower, upper, elements, fields, capture, handler, attributes,
// item (the declaration under its attributes), conformance, members, methods, cases, sigs,
// receiver or default. A child is a
// field: leaving out its label leaves out the child.
struct DumpOptions {
    bool offsets = true;
    bool header = true;
    std::string_view omit;
};

// The tree, one node per line. text is the source the tree was parsed from: names and literal
// spellings are read from it.
[[nodiscard]] std::string dump(const nex::SyntaxTree& tree, std::string_view text,
                               DumpOptions options = {});

// The diagnostics, one per line in their order: code, severity, primary location, message, the
// related locations, and whether there is help.
[[nodiscard]] std::string dump_diagnostics(std::span<const nex::Diagnostic> diagnostics,
                                           std::string_view text);

// The command behind nex_syntax_dump: parses the file and writes the dump of its tree to out.
// Returns 0, or 1 when the file cannot be read or held (the reason goes to err).
[[nodiscard]] int dump_file(const std::filesystem::path& file, std::ostream& out,
                            std::ostream& err);

}  // namespace nex_test
