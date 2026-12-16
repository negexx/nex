// The precedence oracle of expressions (slice 3, step 5).
//
// A seeded generator makes random expression trees that use all eight levels of the reference's
// table, the prefix operators, the postfix forms, catch, array and struct literals, subscripts,
// and explicit parentheses. An independent printer, written from the table of the reference and
// not from the parser, prints each tree with the fewest parentheses that keep its meaning. The
// parser reads that text, and its tree, with the Paren nodes taken out, must be the generator's
// tree. The same tree printed with a parenthesis round every node must give the same tree again.
//
// The table, from the loosest to the tightest (the reference, "Expressions"):
//   8  ||            7  &&            6  == != < <= > >=  (not associative)
//   5  catch         4  + -           3  * / %
//   2  prefix - !    1  call, index, member, ?            0  an atom
// A binary operator and catch are left associative: the left operand may be of the operator's own
// level, the right one must be tighter. A comparison takes operands that are tighter than it on
// both sides, so a comparison inside a comparison is always printed in parentheses. The right
// operand of catch is a sum (level 4). A prefix operator takes a prefix or a postfix operand. The
// base of a postfix form is a postfix form or an atom; but a name before ".name" would read as a
// longer path, so a path or a literal there is parenthesised: (a).b.
//
// Every helper here is iterative: the trees are small, but nothing recurses.
#include "expression_tools.hpp"
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// ----- The generator's trees -----

enum class Form {
    literal,
    path,
    self,
    context_case,
    paren,
    unary,
    binary,
    catch_expr,
    call,
    index,
    member,
    propagate,
    array,
    structure,
};

constexpr std::size_t kFormCount = 14;

struct OpInfo {
    std::string_view text;
    unsigned level;
};

// The binary operators, with the level of the reference's table.
constexpr std::array kOps{
    OpInfo{.text = "*", .level = 3},  OpInfo{.text = "/", .level = 3},
    OpInfo{.text = "%", .level = 3},  OpInfo{.text = "+", .level = 4},
    OpInfo{.text = "-", .level = 4},  OpInfo{.text = "==", .level = 6},
    OpInfo{.text = "!=", .level = 6}, OpInfo{.text = "<", .level = 6},
    OpInfo{.text = "<=", .level = 6}, OpInfo{.text = ">", .level = 6},
    OpInfo{.text = ">=", .level = 6}, OpInfo{.text = "&&", .level = 7},
    OpInfo{.text = "||", .level = 8},
};

constexpr unsigned kComparison = 6;
constexpr unsigned kCatch = 5;
constexpr unsigned kAdditive = 4;
constexpr unsigned kPrefix = 2;
constexpr unsigned kPostfix = 1;
constexpr unsigned kAnything = 9;

// One node. The children are indices into the tree's nodes:
//   unary [operand]   binary [lhs, rhs]   catch [lhs, handler]   call [callee, args...]
//   index [base, lower?, upper?]   member [base]   propagate [operand]   paren [inner]
//   array [elements...]   structure [values...]
struct Node {
    Form form{Form::literal};
    std::vector<std::size_t> kids;
    std::string text;                // spelling, path, case name, member name, or struct path
    std::size_t op{0};               // index in kOps, or 0 for "-" and 1 for "!" of a unary
    std::string capture;             // catch: the capture, or empty
    std::vector<bool> spreads;       // array: one flag per element
    std::vector<std::string> names;  // structure: one field name per value
    bool is_range{false};            // index
    bool has_lower{false};
    bool has_upper{false};
    bool lower_from_end{false};
    bool upper_from_end{false};
};

using Tree = std::vector<Node>;

[[nodiscard]] unsigned level_of(const Node& node) {
    switch (node.form) {
        case Form::literal:
        case Form::path:
        case Form::self:
        case Form::context_case:
        case Form::paren:
        case Form::array:
        case Form::structure:
            return 0;
        case Form::call:
        case Form::index:
        case Form::member:
        case Form::propagate:
            return kPostfix;
        case Form::unary:
            return kPrefix;
        case Form::catch_expr:
            return kCatch;
        case Form::binary:
            return kOps.at(node.op).level;
    }
    std::unreachable();
}

// ----- The generator -----

// The 64-bit Mersenne twister is fully specified, and a reduction by remainder is too, so the same
// seed gives the same trees on every standard library (a distribution would not).
class Rng {
public:
    explicit Rng(std::uint64_t seed) : engine_{seed} {}

    [[nodiscard]] std::size_t below(std::size_t bound) { return engine_() % bound; }

private:
    std::mt19937_64 engine_;
};

constexpr std::array<std::string_view, 5> kNames{"a", "b", "c", "x", "y"};
constexpr std::array<std::string_view, 3> kMembers{"m", "n", "len"};
constexpr std::array<std::string_view, 3> kCaseNames{"k", "ok", "found"};
constexpr std::array<std::string_view, 3> kFields{"p", "q", "r"};
constexpr std::array<std::string_view, 2> kStructs{"S", "m.T"};
constexpr std::array<std::string_view, 3> kCaptures{"e", "err", "why"};
constexpr std::array<std::string_view, 7> kLiterals{"0", "1", "7", "42", "1_000", "true", "false"};

// The bound on the tree: levels below the root, and nodes.
constexpr std::size_t kMaxHeight = 6;
constexpr std::size_t kMaxNodes = 48;

struct Slot {
    std::size_t node;
    std::size_t height;
};

class Generator {
public:
    explicit Generator(std::uint64_t seed) : rng_{seed} {}

    [[nodiscard]] Tree make() {
        Tree tree;
        tree.emplace_back();
        std::vector<Slot> work{Slot{.node = 0, .height = 0}};
        while (!work.empty()) {
            const Slot slot = work.back();
            work.pop_back();
            fill(tree, slot, work);
        }
        return tree;
    }

private:
    // A new child of a node, queued to be filled.
    static std::size_t child(Tree& tree, std::size_t parent, std::size_t height,
                             std::vector<Slot>& work) {
        const std::size_t index = tree.size();
        tree.emplace_back();
        tree.at(parent).kids.push_back(index);
        work.push_back(Slot{.node = index, .height = height + 1});
        return index;
    }

    void make_leaf(Node& node) {
        switch (rng_.below(4)) {
            case 0:
                node.form = Form::literal;
                node.text = kLiterals.at(rng_.below(kLiterals.size()));
                break;
            case 1: {
                node.form = Form::path;
                const std::size_t segments = 1 + rng_.below(3);
                for (std::size_t index = 0; index < segments; ++index) {
                    node.text += index == 0 ? "" : ".";
                    node.text += kNames.at(rng_.below(kNames.size()));
                }
                break;
            }
            case 2:
                node.form = Form::self;
                break;
            default:
                node.form = Form::context_case;
                node.text = kCaseNames.at(rng_.below(kCaseNames.size()));
                break;
        }
    }

    // The form of an inner node, by weight: the binary operators are the most common, as they
    // are what the oracle is for.
    [[nodiscard]] Form pick_inner() {
        const std::size_t roll = rng_.below(100);

        struct Weight {
            std::size_t limit;
            Form form;
        };

        constexpr std::array<Weight, 10> kTable{{
            {.limit = 30, .form = Form::binary},
            {.limit = 38, .form = Form::unary},
            {.limit = 46, .form = Form::catch_expr},
            {.limit = 54, .form = Form::call},
            {.limit = 62, .form = Form::index},
            {.limit = 68, .form = Form::member},
            {.limit = 75, .form = Form::propagate},
            {.limit = 82, .form = Form::array},
            {.limit = 88, .form = Form::structure},
            {.limit = 100, .form = Form::paren},
        }};
        for (const Weight& weight : kTable) {
            if (roll < weight.limit) {
                return weight.form;
            }
        }
        return Form::literal;
    }

    void fill(Tree& tree, const Slot slot, std::vector<Slot>& work) {
        const bool leaf =
            slot.height >= kMaxHeight || tree.size() >= kMaxNodes || rng_.below(100) < 15;
        if (leaf) {
            make_leaf(tree.at(slot.node));
            return;
        }
        const Form form = pick_inner();
        tree.at(slot.node).form = form;
        switch (form) {
            case Form::binary:
                tree.at(slot.node).op = rng_.below(kOps.size());
                child(tree, slot.node, slot.height, work);
                child(tree, slot.node, slot.height, work);
                break;
            case Form::unary:
                tree.at(slot.node).op = rng_.below(2);
                child(tree, slot.node, slot.height, work);
                break;
            case Form::catch_expr:
                tree.at(slot.node).capture =
                    rng_.below(2) == 0 ? std::string{} : std::string{kCaptures.at(rng_.below(3))};
                child(tree, slot.node, slot.height, work);
                child(tree, slot.node, slot.height, work);
                break;
            case Form::call:
                fill_call(tree, slot, work);
                break;
            case Form::index:
                fill_index(tree, slot, work);
                break;
            case Form::member:
                tree.at(slot.node).text = kMembers.at(rng_.below(kMembers.size()));
                child(tree, slot.node, slot.height, work);
                break;
            case Form::propagate:
            case Form::paren:
                child(tree, slot.node, slot.height, work);
                break;
            case Form::array:
                fill_array(tree, slot, work);
                break;
            case Form::structure:
                fill_structure(tree, slot, work);
                break;
            case Form::literal:
            case Form::path:
            case Form::self:
            case Form::context_case:
                make_leaf(tree.at(slot.node));
                break;
        }
    }

    void fill_call(Tree& tree, const Slot slot, std::vector<Slot>& work) {
        child(tree, slot.node, slot.height, work);
        const std::size_t arguments = rng_.below(4);
        for (std::size_t index = 0; index < arguments; ++index) {
            child(tree, slot.node, slot.height, work);
        }
    }

    void fill_index(Tree& tree, const Slot slot, std::vector<Slot>& work) {
        Node& node = tree.at(slot.node);
        node.is_range = rng_.below(3) != 0;
        node.has_lower = !node.is_range || rng_.below(3) != 0;
        node.has_upper = node.is_range && rng_.below(3) != 0;
        node.lower_from_end = node.has_lower && rng_.below(4) == 0;
        node.upper_from_end = node.has_upper && rng_.below(4) == 0;
        const bool lower = node.has_lower;
        const bool upper = node.has_upper;
        child(tree, slot.node, slot.height, work);
        if (lower) {
            child(tree, slot.node, slot.height, work);
        }
        if (upper) {
            child(tree, slot.node, slot.height, work);
        }
    }

    void fill_array(Tree& tree, const Slot slot, std::vector<Slot>& work) {
        const std::size_t elements = rng_.below(4);
        for (std::size_t index = 0; index < elements; ++index) {
            tree.at(slot.node).spreads.push_back(rng_.below(4) == 0);
            child(tree, slot.node, slot.height, work);
        }
    }

    void fill_structure(Tree& tree, const Slot slot, std::vector<Slot>& work) {
        tree.at(slot.node).text = kStructs.at(rng_.below(kStructs.size()));
        const std::size_t fields = rng_.below(4);
        for (std::size_t index = 0; index < fields; ++index) {
            tree.at(slot.node).names.emplace_back(kFields.at(index));
            child(tree, slot.node, slot.height, work);
        }
    }

    Rng rng_;
};

// ----- The printer, from the reference's table -----

enum class Mode { minimal, maximal };

// What the printer has left to write: a node, with the loosest level that it may have without
// parentheses, or some text.
struct Piece {
    std::size_t node{0};
    unsigned allowed{kAnything};
    bool bare_name_ok{true};
    bool root{false};
    std::string text;
    bool is_text{false};
};

[[nodiscard]] Piece text_piece(std::string text) {
    return Piece{.node = 0,
                 .allowed = kAnything,
                 .bare_name_ok = true,
                 .root = false,
                 .text = std::move(text),
                 .is_text = true};
}

[[nodiscard]] Piece node_piece(std::size_t node, unsigned allowed, bool bare_name_ok = true) {
    return Piece{.node = node,
                 .allowed = allowed,
                 .bare_name_ok = bare_name_ok,
                 .root = false,
                 .text = {},
                 .is_text = false};
}

// Text is appended so that two tokens that would join are kept apart: "-" and "-", and ".." and
// a "." (a spread or a bound before a contextual case).
void append(std::string& out, std::string_view text) {
    const bool joins_minus = out.ends_with('-') && text.starts_with('-');
    const bool joins_dots = out.ends_with("..") && text.starts_with('.');
    out += joins_minus || joins_dots ? " " : "";
    out += text;
}

struct PrintStats {
    std::size_t inserted_parens{0};
};

class Printer {
public:
    Printer(const Tree& tree, Mode mode) : tree_{tree}, mode_{mode} {}

    [[nodiscard]] std::string print(PrintStats& stats) const {
        std::vector<Piece> stack;
        Piece root = node_piece(0, kAnything);
        root.root = true;
        stack.push_back(std::move(root));
        std::string out;
        while (!stack.empty()) {
            const Piece piece = std::move(stack.back());
            stack.pop_back();
            if (piece.is_text) {
                append(out, piece.text);
                continue;
            }
            std::vector<Piece> parts = parts_of(piece, stats);
            for (std::size_t index = parts.size(); index > 0; --index) {
                stack.push_back(std::move(parts[index - 1]));
            }
        }
        return out;
    }

private:
    [[nodiscard]] bool needs_parens(const Piece& piece) const {
        const Node& node = tree_.get().at(piece.node);
        if (piece.root || node.form == Form::paren) {
            return false;
        }
        if (mode_ == Mode::maximal) {
            return true;
        }
        const bool bare_name = node.form == Form::path || node.form == Form::literal;
        return level_of(node) > piece.allowed || (bare_name && !piece.bare_name_ok);
    }

    // The pieces of a node: its text, in order, with its children in the slots they must fit.
    [[nodiscard]] std::vector<Piece> parts_of(const Piece& piece, PrintStats& stats) const {
        std::vector<Piece> body = body_of(tree_.get().at(piece.node));
        if (!needs_parens(piece)) {
            return body;
        }
        ++stats.inserted_parens;
        std::vector<Piece> wrapped;
        wrapped.push_back(text_piece("("));
        for (Piece& part : body) {
            wrapped.push_back(std::move(part));
        }
        wrapped.push_back(text_piece(")"));
        return wrapped;
    }

    [[nodiscard]] static std::vector<Piece> unary_body(const Node& node) {
        return {text_piece(node.op == 0 ? "-" : "!"), node_piece(node.kids.at(0), kPrefix)};
    }

    [[nodiscard]] static std::vector<Piece> binary_body(const Node& node) {
        const unsigned level = kOps.at(node.op).level;
        // Left associative: the right operand is tighter. A comparison does not associate, so
        // both of its operands are tighter than it.
        const unsigned left = level == kComparison ? level - 1 : level;
        return {node_piece(node.kids.at(0), left),
                text_piece(" " + std::string{kOps.at(node.op).text} + " "),
                node_piece(node.kids.at(1), level - 1)};
    }

    [[nodiscard]] static std::vector<Piece> catch_body(const Node& node) {
        std::vector<Piece> parts;
        parts.push_back(node_piece(node.kids.at(0), kCatch));
        parts.push_back(
            text_piece(node.capture.empty() ? " catch " : " catch |" + node.capture + "| "));
        parts.push_back(node_piece(node.kids.at(1), kAdditive));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> call_body(const Node& node) {
        std::vector<Piece> parts;
        parts.push_back(node_piece(node.kids.at(0), kPostfix));
        parts.push_back(text_piece("("));
        for (std::size_t index = 1; index < node.kids.size(); ++index) {
            parts.push_back(text_piece(index == 1 ? "" : ", "));
            parts.push_back(node_piece(node.kids.at(index), kAnything));
        }
        parts.push_back(text_piece(")"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> index_body(const Node& node) {
        std::vector<Piece> parts;
        parts.push_back(node_piece(node.kids.at(0), kPostfix));
        parts.push_back(text_piece("["));
        std::size_t next = 1;
        if (node.has_lower) {
            parts.push_back(text_piece(node.lower_from_end ? "^" : ""));
            parts.push_back(node_piece(node.kids.at(next++), kAnything));
        }
        if (node.is_range) {
            parts.push_back(text_piece(".."));
        }
        if (node.has_upper) {
            parts.push_back(text_piece(node.upper_from_end ? "^" : ""));
            parts.push_back(node_piece(node.kids.at(next), kAnything));
        }
        parts.push_back(text_piece("]"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> array_body(const Node& node) {
        std::vector<Piece> parts;
        parts.push_back(text_piece("["));
        for (std::size_t index = 0; index < node.kids.size(); ++index) {
            parts.push_back(text_piece(index == 0 ? "" : ", "));
            parts.push_back(text_piece(node.spreads.at(index) ? ".." : ""));
            parts.push_back(node_piece(node.kids.at(index), kAnything));
        }
        parts.push_back(text_piece("]"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> structure_body(const Node& node) {
        std::vector<Piece> parts;
        parts.push_back(text_piece(node.text + (node.kids.empty() ? " {}" : " { ")));
        for (std::size_t index = 0; index < node.kids.size(); ++index) {
            parts.push_back(text_piece((index == 0 ? "" : ", ") + node.names.at(index) + ": "));
            parts.push_back(node_piece(node.kids.at(index), kAnything));
        }
        parts.push_back(text_piece(node.kids.empty() ? "" : " }"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> body_of(const Node& node) {
        switch (node.form) {
            case Form::literal:
            case Form::path:
                return {text_piece(node.text)};
            case Form::self:
                return {text_piece("self")};
            case Form::context_case:
                return {text_piece("." + node.text)};
            case Form::paren:
                return {text_piece("("), node_piece(node.kids.at(0), kAnything), text_piece(")")};
            case Form::unary:
                return unary_body(node);
            case Form::binary:
                return binary_body(node);
            case Form::catch_expr:
                return catch_body(node);
            case Form::call:
                return call_body(node);
            case Form::index:
                return index_body(node);
            case Form::member:
                return {node_piece(node.kids.at(0), kPostfix, false), text_piece("." + node.text)};
            case Form::propagate:
                return {node_piece(node.kids.at(0), kPostfix), text_piece("?")};
            case Form::array:
                return array_body(node);
            case Form::structure:
                return structure_body(node);
        }
        std::unreachable();
    }

    std::reference_wrapper<const Tree> tree_;
    Mode mode_;
};

// The minimal or maximal text of a tree.
[[nodiscard]] std::string printed(const Tree& tree, Mode mode) {
    PrintStats stats;
    return Printer{tree, mode}.print(stats);
}

// ----- The canonical text of a generator's tree, with the Paren nodes taken out -----

// The same format as expression_tools.hpp, written again from the tree of the generator. One
// function for each form, as the printer has: each gives the pieces of a node, in order.
class Canonical {
public:
    explicit Canonical(const Tree& tree) : tree_{tree} {}

    [[nodiscard]] std::string write() const {
        std::vector<Piece> stack;
        stack.push_back(node_piece(0, kAnything));
        std::string out;
        while (!stack.empty()) {
            const Piece piece = std::move(stack.back());
            stack.pop_back();
            if (piece.is_text) {
                out += piece.text;
                continue;
            }
            std::vector<Piece> parts = parts_of(tree_.get().at(piece.node));
            for (std::size_t index = parts.size(); index > 0; --index) {
                stack.push_back(std::move(parts[index - 1]));
            }
        }
        return out;
    }

private:
    [[nodiscard]] static Piece kid(const Node& node, std::size_t index) {
        return node_piece(node.kids.at(index), 0);
    }

    [[nodiscard]] static std::vector<Piece> call_parts(const Node& node) {
        std::vector<Piece> parts{text_piece("(call "), kid(node, 0)};
        for (std::size_t index = 1; index < node.kids.size(); ++index) {
            parts.push_back(text_piece(" "));
            parts.push_back(kid(node, index));
        }
        parts.push_back(text_piece(")"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> index_parts(const Node& node) {
        std::vector<Piece> parts{text_piece("(index "), kid(node, 0), text_piece(" [")};
        std::size_t next = 1;
        if (node.has_lower) {
            parts.push_back(text_piece(node.lower_from_end ? "^" : ""));
            parts.push_back(kid(node, next++));
        }
        parts.push_back(text_piece(node.is_range ? ".." : ""));
        if (node.has_upper) {
            parts.push_back(text_piece(node.upper_from_end ? "^" : ""));
            parts.push_back(kid(node, next));
        }
        parts.push_back(text_piece("])"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> array_parts(const Node& node) {
        std::vector<Piece> parts{text_piece("(array")};
        for (std::size_t index = 0; index < node.kids.size(); ++index) {
            parts.push_back(text_piece(node.spreads.at(index) ? " .." : " "));
            parts.push_back(kid(node, index));
        }
        parts.push_back(text_piece(")"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> structure_parts(const Node& node) {
        std::vector<Piece> parts{text_piece("(struct " + node.text)};
        for (std::size_t index = 0; index < node.kids.size(); ++index) {
            parts.push_back(text_piece(" (" + node.names.at(index) + " "));
            parts.push_back(kid(node, index));
            parts.push_back(text_piece(")"));
        }
        parts.push_back(text_piece(")"));
        return parts;
    }

    [[nodiscard]] static std::vector<Piece> operator_parts(const Node& node) {
        switch (node.form) {
            case Form::unary:
                return {text_piece(node.op == 0 ? "(neg " : "(not "), kid(node, 0),
                        text_piece(")")};
            case Form::binary:
                return {text_piece("(" + std::string{kOps.at(node.op).text} + " "), kid(node, 0),
                        text_piece(" "), kid(node, 1), text_piece(")")};
            case Form::catch_expr:
                return {text_piece("(catch "), kid(node, 0),
                        text_piece(node.capture.empty() ? " " : " |" + node.capture + "| "),
                        kid(node, 1), text_piece(")")};
            case Form::member:
                return {text_piece("(. "), kid(node, 0), text_piece(" " + node.text + ")")};
            case Form::propagate:
                return {text_piece("(? "), kid(node, 0), text_piece(")")};
            default:
                return {};
        }
    }

    [[nodiscard]] static std::vector<Piece> parts_of(const Node& node) {
        switch (node.form) {
            case Form::literal:
            case Form::path:
                return {text_piece(node.text)};
            case Form::self:
                return {text_piece("self")};
            case Form::context_case:
                return {text_piece("." + node.text)};
            case Form::paren:
                return {kid(node, 0)};
            case Form::call:
                return call_parts(node);
            case Form::index:
                return index_parts(node);
            case Form::array:
                return array_parts(node);
            case Form::structure:
                return structure_parts(node);
            case Form::unary:
            case Form::binary:
            case Form::catch_expr:
            case Form::member:
            case Form::propagate:
                return operator_parts(node);
        }
        std::unreachable();
    }

    std::reference_wrapper<const Tree> tree_;
};

[[nodiscard]] std::string canonical(const Tree& tree) { return Canonical{tree}.write(); }

// ----- The check -----

constexpr std::uint64_t kSeed = 0x4E45582D50524543ULL;  // "NEX-PREC"
constexpr std::size_t kCases = 2500;
constexpr std::size_t kMaxReported = 5;

// The canonical text of a parse, with the Paren nodes taken out, and whether the parse is clean:
// one item and no diagnostic.
struct Reparse {
    std::string canonical;
    bool clean = false;
};

// The text parsed by parse_checked, and its canonical text with the Paren nodes taken out.
[[nodiscard]] Reparse parsed_canonical(std::string_view text) {
    const nex_test::ParsedExpression parsed = nex_test::parse_expression_text(text);
    const bool clean =
        parsed.parsed.result.diagnostics.empty() && parsed.parsed.result.tree.items().size() == 1;
    return Reparse{.canonical =
                       nex_test::ExpressionText{
                           parsed.parsed.result.tree,
                           parsed.parsed.fixture.map.text(parsed.parsed.fixture.id).value(), false}
                           .write(parsed.root),
                   .clean = clean};
}

// Prints the tree, parses the text, and compares. True when the parse is the tree.
[[nodiscard]] bool round_trips(const Tree& tree, Mode mode, PrintStats& stats, std::size_t number) {
    const std::string text = Printer{tree, mode}.print(stats);
    const Reparse parsed = parsed_canonical(text);
    const std::string expected = canonical(tree);
    if (parsed.clean && parsed.canonical == expected) {
        return true;
    }
    ADD_FAILURE() << (mode == Mode::minimal ? "minimal" : "maximal") << " case " << number
                  << (parsed.clean ? "" : " (a diagnostic)") << "\n  text:     " << text
                  << "\n  expected: " << expected << "\n  parsed:   " << parsed.canonical;
    return false;
}

TEST(ExpressionOracle, TheParserReadsEveryPrintedTreeAsTheTreeThatWasPrinted) {
    Generator generator{kSeed};
    PrintStats minimal_stats;
    PrintStats maximal_stats;
    std::size_t failures = 0;
    for (std::size_t number = 0; number < kCases && failures < kMaxReported; ++number) {
        const Tree tree = generator.make();
        const bool minimal = round_trips(tree, Mode::minimal, minimal_stats, number);
        const bool maximal = round_trips(tree, Mode::maximal, maximal_stats, number);
        failures += (minimal ? 0U : 1U) + (maximal ? 0U : 1U);
    }
    EXPECT_EQ(failures, 0U);
    // Parentheses were needed, and were inserted, in a good part of the cases.
    EXPECT_GT(minimal_stats.inserted_parens, kCases / 4);
    EXPECT_GT(maximal_stats.inserted_parens, minimal_stats.inserted_parens);
}

// ----- What the generator reaches -----

// What the trees of a run contain, counted node by node.
struct Census {
    std::array<std::size_t, kFormCount> forms{};
    std::array<std::size_t, kOps.size()> ops{};
    std::array<std::size_t, 2> unary{};
    std::size_t captures{0};
    std::size_t spreads{0};
    std::size_t from_end{0};
    std::size_t ranges{0};
    std::size_t open_ranges{0};
    std::size_t largest{0};
};

void count_operators(Census& census, const Node& node) {
    census.ops.at(node.op) += node.form == Form::binary ? 1U : 0U;
    census.unary.at(node.op % 2) += node.form == Form::unary ? 1U : 0U;
    census.captures += node.form == Form::catch_expr && !node.capture.empty() ? 1U : 0U;
}

void count_lists(Census& census, const Node& node) {
    census.spreads += static_cast<std::size_t>(std::ranges::count(node.spreads, true));
    census.from_end += node.lower_from_end || node.upper_from_end ? 1U : 0U;
    const bool range = node.form == Form::index && node.is_range;
    census.ranges += range ? 1U : 0U;
    census.open_ranges += range && (!node.has_lower || !node.has_upper) ? 1U : 0U;
}

void count(Census& census, const Tree& tree) {
    census.largest = std::max(census.largest, tree.size());
    for (const Node& node : tree) {
        ++census.forms.at(static_cast<std::size_t>(node.form));
        count_operators(census, node);
        count_lists(census, node);
    }
}

void expect_forms_reached(const Census& census) {
    for (std::size_t form = 0; form < kFormCount; ++form) {
        EXPECT_GT(census.forms.at(form), 50U) << "form " << form;
    }
}

void expect_operators_reached(const Census& census) {
    for (std::size_t op = 0; op < kOps.size(); ++op) {
        EXPECT_GT(census.ops.at(op), 50U) << "operator " << kOps.at(op).text;
    }
    EXPECT_GT(census.unary.at(0), 50U);
    EXPECT_GT(census.unary.at(1), 50U);
}

void expect_subscripts_reached(const Census& census) {
    EXPECT_GT(census.captures, 50U);
    EXPECT_GT(census.spreads, 50U);
    EXPECT_GT(census.from_end, 50U);
    EXPECT_GT(census.ranges, 50U);
    EXPECT_GT(census.open_ranges, 50U);
    EXPECT_GT(census.largest, 20U);
}

// Every figure of a census is well above zero.
void expect_reached(const Census& census) {
    expect_forms_reached(census);
    expect_operators_reached(census);
    expect_subscripts_reached(census);
}

TEST(ExpressionOracle, TheGeneratorReachesEveryFormEveryOperatorAndEveryShapeOfSubscript) {
    Generator generator{kSeed};
    Census census;
    for (std::size_t number = 0; number < kCases; ++number) {
        const Tree tree = generator.make();
        EXPECT_LE(tree.size(), kMaxNodes + 16U);
        count(census, tree);
    }
    expect_reached(census);
}

TEST(ExpressionOracle, TheSameSeedMakesTheSameTreesAndTheSameText) {
    Generator first{kSeed};
    Generator second{kSeed};
    for (std::size_t number = 0; number < 200; ++number) {
        const Tree one = first.make();
        const Tree two = second.make();
        EXPECT_EQ(printed(one, Mode::minimal), printed(two, Mode::minimal));
        EXPECT_EQ(canonical(one), canonical(two));
    }
}

// ----- The printer, by hand -----

// The node that index names after the root and the node at index 0 trade places.
[[nodiscard]] constexpr std::size_t swapped_index(std::size_t kid, std::size_t root) noexcept {
    if (kid == 0) {
        return root;
    }
    return kid == root ? 0 : kid;
}

// A tree built from a few helpers, to pin the printer's output.
class Builder {
public:
    [[nodiscard]] std::size_t name(std::string_view text) {
        Node node;
        node.form = Form::path;
        node.text = text;
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t binary(std::string_view op, std::size_t lhs, std::size_t rhs) {
        Node node;
        node.form = Form::binary;
        node.op = op_index(op);
        node.kids = {lhs, rhs};
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t unary(bool negate, std::size_t operand) {
        Node node;
        node.form = Form::unary;
        node.op = negate ? 0U : 1U;
        node.kids = {operand};
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t catch_expr(std::size_t lhs, std::size_t handler) {
        Node node;
        node.form = Form::catch_expr;
        node.kids = {lhs, handler};
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t member(std::size_t base) {
        Node node;
        node.form = Form::member;
        node.text = "m";
        node.kids = {base};
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t call(std::size_t callee, std::size_t argument) {
        Node node;
        node.form = Form::call;
        node.kids = {callee, argument};
        return add(std::move(node));
    }

    [[nodiscard]] std::size_t spread_case(std::string_view text) {
        Node cased;
        cased.form = Form::context_case;
        cased.text = text;
        const std::size_t value = add(std::move(cased));
        Node node;
        node.form = Form::array;
        node.kids = {value};
        node.spreads = {true};
        return add(std::move(node));
    }

    // The tree with the node as its root: the root is moved to the front.
    [[nodiscard]] Tree with_root(std::size_t root) {
        Tree tree = std::move(nodes_);
        nodes_.clear();
        std::swap(tree.at(0), tree.at(root));
        for (Node& node : tree) {
            for (std::size_t& kid : node.kids) {
                kid = swapped_index(kid, root);
            }
        }
        return tree;
    }

private:
    [[nodiscard]] static std::size_t op_index(std::string_view op) {
        for (std::size_t index = 0; index < kOps.size(); ++index) {
            if (kOps.at(index).text == op) {
                return index;
            }
        }
        return 0;
    }

    [[nodiscard]] std::size_t add(Node node) {
        nodes_.push_back(std::move(node));
        return nodes_.size() - 1;
    }

    Tree nodes_;
};

// The printed text of a tree, in both modes: minimal for the pinned text, and both must parse to
// the tree itself.
void expect_printed(Builder& builder, std::size_t root, std::string_view minimal) {
    const Tree tree = builder.with_root(root);
    PrintStats stats;
    EXPECT_EQ(printed(tree, Mode::minimal), minimal);
    EXPECT_TRUE(round_trips(tree, Mode::minimal, stats, 0)) << minimal;
    EXPECT_TRUE(round_trips(tree, Mode::maximal, stats, 0)) << minimal;
}

TEST(ExpressionOraclePrinter, ParenthesesAreWrittenWhereTheTableNeedsThemAndNowhereElse) {
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("*", b.binary("+", a, bb), c), "(a + b) * c");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("+", a, b.binary("*", bb, c)), "a + b * c");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("-", a, b.binary("-", bb, c)), "a - (b - c)");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("-", b.binary("-", a, bb), c), "a - b - c");
    }
}

TEST(ExpressionOraclePrinter, AComparisonInsideAComparisonIsAlwaysParenthesised) {
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("<", b.binary("<", a, bb), c), "(a < b) < c");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.binary("<", a, b.binary("==", bb, c)), "a < (b == c)");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        const std::size_t d = b.name("d");
        expect_printed(b, b.binary("&&", b.binary("<", a, bb), b.binary("!=", c, d)),
                       "a < b && c != d");
    }
}

TEST(ExpressionOraclePrinter, CatchPrefixAndPostfixBasesFollowTheirLevels) {
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.catch_expr(b.binary("+", a, bb), c), "a + b catch c");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.catch_expr(a, b.catch_expr(bb, c)), "a catch (b catch c)");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        const std::size_t c = b.name("c");
        expect_printed(b, b.catch_expr(a, b.binary("<", bb, c)), "a catch (b < c)");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        expect_printed(b, b.unary(true, b.binary("+", a, bb)), "-(a + b)");
    }
    {
        Builder b;
        expect_printed(b, b.unary(true, b.unary(true, b.name("a"))), "- -a");
    }
    {
        Builder b;
        expect_printed(b, b.member(b.name("a")), "(a).m");
    }
    {
        Builder b;
        expect_printed(b, b.member(b.call(b.name("f"), b.name("a"))), "f(a).m");
    }
    {
        Builder b;
        const std::size_t a = b.name("a");
        const std::size_t bb = b.name("b");
        expect_printed(b, b.call(b.binary("+", a, bb), b.name("c")), "(a + b)(c)");
    }
    {
        Builder b;
        expect_printed(b, b.spread_case("k"), "[.. .k]");
    }
}

}  // namespace
