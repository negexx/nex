// The grammar-derived generator of valid programs (see program_generator.hpp). Slice 3, step 9.
//
// The rules below are written from the productions of docs/reference.md, one function for
// each family of them, and each use of a production is counted. Nothing here recurses: run() keeps
// the pieces that are still to be expanded on an explicit stack.
//
// Two things the reference states in prose, and that the generator follows so that a program stays
// valid:
//   - The head restriction. In the head of an `if`, `for` or `match` a path followed by `{` is the
//     head and its body, so a head holds no struct literal, no `match` and no `catch` with a block
//     outside parentheses, brackets or braces. Ctx::head says that the expression is directly in a
//     head; every nested expression clears it.
//   - The newline rules. A line break outside ( and [ is an NL unless the token before it is a
//     continuation token. The emitter breaks a line only after a continuation token or inside ( and
//     [, and the rules call newline() exactly where the grammar takes an NL.
#include "program_generator.hpp"

#include "grammar_productions.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex_test {

namespace {

using Prod = Production;

// ----- Random numbers -----

// The 64-bit Mersenne twister is fully specified, and a reduction by remainder is too, so the same
// seed gives the same program on every standard library (a distribution would not).
class Rng {
public:
    explicit Rng(std::uint64_t seed) : engine_{seed} {}

    [[nodiscard]] std::size_t below(std::size_t bound) { return engine_() % bound; }

    [[nodiscard]] bool chance(unsigned percent) { return below(100) < percent; }

    template <typename T, std::size_t N>
    [[nodiscard]] const T& pick(const std::array<T, N>& values) {
        return values.at(below(N));
    }

    // The index of a weight, chosen in proportion to the weights.
    [[nodiscard]] std::size_t choose(std::initializer_list<unsigned> weights) {
        unsigned total = 0;
        for (const unsigned weight : weights) {
            total += weight;
        }
        auto roll = static_cast<unsigned>(below(total));
        std::size_t index = 0;
        for (const unsigned weight : weights) {
            if (roll < weight) {
                return index;
            }
            roll -= weight;
            ++index;
        }
        return 0;
    }

private:
    std::mt19937_64 engine_;
};

// ----- Counting -----

class Counter {
public:
    explicit Counter(Coverage& coverage) : coverage_{coverage} {}

    void use(Production production, std::uint64_t times = 1) const {
        coverage_.get().uses.at(index_of(production)) += times;
    }

private:
    std::reference_wrapper<Coverage> coverage_;
};

constexpr auto kKeywords = std::to_array<std::string_view>(
    {"as",     "catch", "comptime", "const",  "else",  "enum",      "false", "fn",    "for",
     "from",   "if",    "impl",     "import", "in",    "interface", "let",   "match", "pub",
     "return", "self",  "static",   "struct", "throw", "throws",    "true",  "type",  "var"});

constexpr auto kContinuation = std::to_array<std::string_view>(
    {",", ".",  "->", "=>", "=",  ":",  "from", "catch", "..", "+",  "-",  "*",  "/",
     "%", "==", "!=", "<",  "<=", ">=", "&&",   "||",    "+=", "-=", "*=", "/=", "%="});

[[nodiscard]] constexpr bool is_digit(char character) noexcept {
    return character >= '0' && character <= '9';
}

[[nodiscard]] constexpr bool is_letter(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

[[nodiscard]] constexpr bool is_continuation(std::string_view token) noexcept {
    return std::ranges::contains(kContinuation, token);
}

void count_number(const Counter& counter, std::string_view text) {
    counter.use(Prod::digit, static_cast<std::uint64_t>(std::ranges::count_if(text, is_digit)));
    if (text.starts_with("0x")) {
        const std::uint64_t digits = text.size() - 2;
        counter.use(Prod::int_lit);
        counter.use(Prod::hex_int);
        counter.use(Prod::hex_digit, digits);
    } else if (text.starts_with("0b")) {
        const std::uint64_t digits = text.size() - 2;
        counter.use(Prod::int_lit);
        counter.use(Prod::bin_int);
        counter.use(Prod::bin_digit, digits);
    } else if (text.contains('.') || text.contains('e') || text.contains('E')) {
        counter.use(Prod::float_lit);
        counter.use(Prod::dec_int);
        if (text.contains('e') || text.contains('E')) {
            counter.use(Prod::exponent);
        }
    } else {
        counter.use(Prod::int_lit);
        counter.use(Prod::dec_int);
    }
}

void count_string(const Counter& counter, std::string_view text) {
    counter.use(Prod::string_lit);
    for (std::size_t at = 1; at + 1 < text.size(); ++at) {
        if (text[at] == '\\') {
            counter.use(Prod::escape);
            ++at;
        } else {
            counter.use(Prod::string_char);
        }
    }
}

void count_name(const Counter& counter, std::string_view text) {
    if (std::ranges::contains(kKeywords, text)) {
        counter.use(Prod::keyword);
        return;
    }
    counter.use(Prod::ident);
    counter.use(Prod::ident_text);
    counter.use(Prod::letter, static_cast<std::uint64_t>(std::ranges::count_if(text, is_letter)));
    counter.use(Prod::digit, static_cast<std::uint64_t>(std::ranges::count_if(text, is_digit)));
}

// The lexical productions that a token is an instance of, by its text.
void count_token(const Counter& counter, std::string_view text) {
    counter.use(Prod::token);
    const char first = text.front();
    if (is_digit(first)) {
        count_number(counter, text);
    } else if (first == '"') {
        count_string(counter, text);
    } else if ((is_letter(first) || first == '_') && text != "_") {
        count_name(counter, text);
    } else {
        counter.use(Prod::punct);
    }
}

// ----- The text -----

// Writes tokens and the white space between them. It tracks the brackets that are open, so that it
// breaks a line inside ( and [, where no NL exists, and after a continuation token, and nowhere
// else but at the places that the rules ask for an NL.
class Emitter {
public:
    Emitter(Rng& rng, const Counter& counter) : rng_{rng}, counter_{counter} {}

    // A token. A glued token follows the one before it with no white space.
    void token(std::string_view text, bool glued) {
        count_token(counter_, text);
        // A dot after a number would join it, as in 1.5, so it keeps its white space.
        const bool dot_after_digit =
            text.starts_with('.') && !previous_.empty() && is_digit(previous_.front());
        if (at_line_start_) {
            indent();
        } else if (!out_.empty() && (!glued || dot_after_digit)) {
            separate();
        }
        out_ += text;
        track(text);
        previous_ = text;
        at_line_start_ = false;
    }

    // A place where the grammar takes an NL: a line break, possibly with blank lines and comments
    // around it, or a block comment that holds a line break.
    void newline() {
        counter_.use(Prod::nl);
        counter_.use(Prod::break_item);
        switch (rng_.get().choose({58, 8, 10, 6, 6, 6, 6})) {
            case 0:
                out_ += '\n';
                break;
            case 1:
                out_ += "\n\n";
                break;
            case 2:
                out_ += " // note\n";
                comment(Prod::line_comment, 4);
                break;
            case 3:
                out_ += "\n// note\n";
                comment(Prod::line_comment, 4);
                counter_.use(Prod::break_item);
                break;
            case 4:
                out_ += "\n/// Documents the next item.\n";
                comment(Prod::doc_comment, 27);
                counter_.use(Prod::break_item);
                break;
            case 5:
                out_ += " /* two\nlines */ ";
                counter_.use(Prod::multiline_comment);
                comment(Prod::block_comment, 9);
                counter_.use(Prod::block_char, 9);
                at_line_start_ = false;
                return;
            default:
                out_ += "\n/* /* nested */ note */\n";
                comment(Prod::block_comment, 14);
                counter_.use(Prod::block_char, 14);
                counter_.use(Prod::break_item);
                break;
        }
        at_line_start_ = true;
    }

    // The mark that starts a file.
    void byte_order_mark() {
        counter_.use(Prod::bom);
        out_ += "\xEF\xBB\xBF";
    }

    // The text of the file. Each line break is an LF, or a CR LF when the file uses them.
    [[nodiscard]] std::string finish(bool crlf) {
        const auto breaks = static_cast<std::uint64_t>(std::ranges::count(out_, '\n'));
        counter_.use(Prod::line_break, breaks);
        counter_.use(crlf ? Prod::cr : Prod::lf, breaks);
        if (!crlf) {
            return out_;
        }
        std::string text;
        for (const char character : out_) {
            if (character == '\n') {
                text += '\r';
            }
            text += character;
        }
        return text;
    }

private:
    void comment(Production kind, std::uint64_t chars) {
        counter_.use(Prod::comment);
        counter_.use(kind);
        counter_.use(Prod::comment_char, chars);
    }

    void indent() {
        if (rng_.get().chance(25)) {
            out_ += "    ";
            counter_.use(Prod::whitespace);
        } else if (rng_.get().chance(4)) {
            out_ += '\t';
            counter_.use(Prod::ht);
            counter_.use(Prod::whitespace);
        }
    }

    // A line break that is no NL: inside ( or [, or after a continuation token.
    void soft_break() {
        if (rng_.get().chance(30)) {
            out_ += " // note\n";
            comment(Prod::line_comment, 4);
        } else {
            out_ += '\n';
        }
        at_line_start_ = true;
    }

    void separate() {
        const bool in_brackets =
            !brackets_.empty() && (brackets_.back() == '(' || brackets_.back() == '[');
        Rng& rng = rng_.get();
        if ((in_brackets && rng.chance(8)) || (is_continuation(previous_) && rng.chance(8))) {
            soft_break();
        } else if (rng.chance(4)) {
            out_ += " /* note */ ";
            comment(Prod::block_comment, 4);
            counter_.use(Prod::block_char, 4);
        } else if (rng.chance(3)) {
            out_ += '\t';
            counter_.use(Prod::ht);
            counter_.use(Prod::whitespace);
        } else {
            out_ += ' ';
            counter_.use(Prod::whitespace);
        }
    }

    void track(std::string_view text) {
        if (text == "(" || text == "[" || text == "{") {
            brackets_.push_back(text.front());
        } else if ((text == ")" || text == "]" || text == "}") && !brackets_.empty()) {
            brackets_.pop_back();
        }
    }

    std::reference_wrapper<Rng> rng_;
    Counter counter_;
    std::string out_;
    std::string previous_;
    std::vector<char> brackets_;
    bool at_line_start_ = true;
};

// ----- Names and literals -----

constexpr auto kValueNames =
    std::to_array<std::string_view>({"a", "b", "c", "x", "y", "n", "i", "count", "len", "data",
                                     "input", "value", "err", "item", "bytes", "dst"});
constexpr auto kContextualNames =
    std::to_array<std::string_view>({"read", "edit", "take", "test", "assert"});
constexpr auto kTypeNames = std::to_array<std::string_view>(
    {"u8", "u16", "u32", "usize", "f32", "bool", "T", "Packet", "Counter"});
constexpr auto kLibraryTypes =
    std::to_array<std::string_view>({"View", "Option", "Result", "Vec", "ViewMut"});
constexpr auto kModules = std::to_array<std::string_view>({"std", "fs", "records", "m"});
constexpr auto kAttributeNames =
    std::to_array<std::string_view>({"repr", "export", "align", "derive", "frobnicate"});
constexpr auto kCaseNames =
    std::to_array<std::string_view>({"ok", "err", "none", "some", "found", "missing"});
constexpr auto kTestNames = std::to_array<std::string_view>(
    {"\"empty input\"", "\"a\"", "\"caf\xC3\xA9\"", R"("say \"hi\"")"});
constexpr auto kIntegers = std::to_array<std::string_view>(
    {"0", "7", "42", "4_096", "1_000", "0b1010_0101", "0xFF", "0xdead_BEEF"});
constexpr auto kFloats =
    std::to_array<std::string_view>({"0.5", "1_000.5", "2.5e-3", "1e9", "3.0E+2"});
constexpr auto kStrings = std::to_array<std::string_view>(
    {"\"s\"", R"("say \"hi\"")", R"("line\n\t\r\0\\")", "\"\"", "\"caf\xC3\xA9 \xE2\x82\xAC\""});
constexpr auto kCompare = std::to_array<std::string_view>({"==", "!=", "<", "<=", ">", ">="});
// The five compound assignments. A plain `=` is drawn apart from them, so that each of the five is
// used as often as the floor of the coverage test asks.
constexpr auto kCompoundAssign = std::to_array<std::string_view>({"+=", "-=", "*=", "/=", "%="});
constexpr auto kOrOperators = std::to_array<std::string_view>({"||"});
constexpr auto kAndOperators = std::to_array<std::string_view>({"&&"});
constexpr auto kAddOperators = std::to_array<std::string_view>({"+", "-"});
constexpr auto kMulOperators = std::to_array<std::string_view>({"*", "/", "%"});
constexpr auto kModes = std::to_array<std::string_view>({"read", "edit", "take"});
constexpr auto kReceivers = std::to_array<std::string_view>({"read", "edit", "take", "static"});

// ----- The derivation -----

// The nonterminals that are expanded through the stack.
enum class Sym : std::uint8_t {
    item,
    attributes,
    import_decl,
    const_decl,
    type_decl,
    struct_decl,
    enum_decl,
    interface_decl,
    impl_decl,
    fn_decl,
    test_decl,
    comptime_assert,
    generics,
    params,
    result_clause,
    throws_clause,
    fn_body,
    struct_member,
    enum_case,
    method_sig,
    method_decl,
    field,
    type,
    block,
    statement,
    expr,
    or_expr,
    and_expr,
    cmp_expr,
    catch_expr,
    add_expr,
    mul_expr,
    unary_expr,
    postfix_expr,
    primary,
    match_expr,
    pattern,
    args,
    subscript,
};

// What a postfix expression must end in, where a statement needs it.
enum class Tail : std::uint8_t {
    none,      // anything
    call_end,  // a call: the shape of an expression statement
    place,     // a name, a member or an index: the target of an assignment
    base,      // the base of a postfix chain that has a suffix: a path or self
};

struct Ctx {
    unsigned depth = 0;
    bool head = false;
    Tail tail = Tail::none;
};

// One level down, but never past kMaxDepth: at the limit the rules take their smallest alternative,
// which opens no further level, so the derivation ends there.
[[nodiscard]] constexpr unsigned deeper(unsigned depth) noexcept {
    return depth < kMaxDepth ? depth + 1 : kMaxDepth;
}

// The context of an expression nested in brackets or in a block: one level down, and not directly
// in a head any more.
[[nodiscard]] constexpr Ctx nested(Ctx ctx) noexcept {
    return Ctx{.depth = deeper(ctx.depth), .head = false, .tail = Tail::none};
}

// The same level and head, for the next operand of a binary operator.
[[nodiscard]] constexpr Ctx operand(Ctx ctx) noexcept {
    return Ctx{.depth = ctx.depth, .head = ctx.head, .tail = Tail::none};
}

struct Piece {
    enum class Kind : std::uint8_t { token, glued, newline, sym };

    Kind kind;
    Sym sym;
    Ctx ctx;
    std::string text;
};

// The pieces of one expansion, in source order.
class Out {
public:
    void tok(std::string text) {
        pieces_.push_back(Piece{
            .kind = Piece::Kind::token, .sym = Sym::item, .ctx = {}, .text = std::move(text)});
    }

    void glue(std::string text) {
        pieces_.push_back(Piece{
            .kind = Piece::Kind::glued, .sym = Sym::item, .ctx = {}, .text = std::move(text)});
    }

    void newline() {
        pieces_.push_back(
            Piece{.kind = Piece::Kind::newline, .sym = Sym::item, .ctx = {}, .text = {}});
    }

    void sym(Sym symbol, Ctx ctx) {
        pieces_.push_back(Piece{.kind = Piece::Kind::sym, .sym = symbol, .ctx = ctx, .text = {}});
    }

    [[nodiscard]] std::vector<Piece>& pieces() { return pieces_; }

private:
    std::vector<Piece> pieces_;
};

class Derivation {
public:
    Derivation(Rng& rng, Coverage& coverage)
        : rng_{rng}, counter_{coverage}, emitter_{rng, counter_} {}

    [[nodiscard]] GeneratedProgram program(std::uint64_t seed) {
        counter_.use(Prod::source_text);
        counter_.use(Prod::source_file);
        if (rng_.get().chance(10)) {
            emitter_.byte_order_mark();
        }
        if (rng_.get().chance(20)) {
            emitter_.newline();
        }
        // One to six items, the small counts more often.
        const std::size_t items = 1 + rng_.get().choose({30, 25, 20, 12, 8, 5});
        for (std::size_t index = 0; index < items; ++index) {
            if (index > 0) {
                emitter_.newline();
            }
            // Most items are small, a few are as large as the bound: the budget is the product of
            // three draws, scaled.
            const std::size_t first = rng_.get().below(kMaxNodesPerItem);
            const std::size_t second = rng_.get().below(kMaxNodesPerItem);
            const std::size_t third = rng_.get().below(kMaxNodesPerItem);
            const int budget = 6 + static_cast<int>((first * second * third) /
                                                    (kMaxNodesPerItem * kMaxNodesPerItem));
            budget_ = budget;
            run(Sym::item);
            max_spend_ = std::max(max_spend_, static_cast<std::size_t>(budget - budget_));
        }
        if (rng_.get().chance(70)) {
            emitter_.newline();
        }
        return GeneratedProgram{.text = emitter_.finish(rng_.get().chance(35)),
                                .seed = seed,
                                .items = items,
                                .max_depth = max_depth_,
                                .max_spend = max_spend_};
    }

private:
    // ----- The stack -----

    void run(Sym start) {
        std::vector<Piece> stack;
        stack.push_back(Piece{.kind = Piece::Kind::sym, .sym = start, .ctx = {}, .text = {}});
        while (!stack.empty()) {
            const Piece piece = std::move(stack.back());
            stack.pop_back();
            switch (piece.kind) {
                case Piece::Kind::token:
                    emitter_.token(piece.text, false);
                    break;
                case Piece::Kind::glued:
                    emitter_.token(piece.text, true);
                    break;
                case Piece::Kind::newline:
                    emitter_.newline();
                    break;
                case Piece::Kind::sym: {
                    max_depth_ = std::max(max_depth_, piece.ctx.depth);
                    Out out;
                    expand(piece.sym, piece.ctx, out);
                    std::ranges::move(out.pieces() | std::views::reverse,
                                      std::back_inserter(stack));
                    break;
                }
            }
        }
    }

    void expand(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::item:
            case Sym::attributes:
            case Sym::import_decl:
            case Sym::const_decl:
            case Sym::type_decl:
            case Sym::comptime_assert:
            case Sym::test_decl:
                expand_simple_item(symbol, ctx, out);
                break;
            case Sym::struct_decl:
            case Sym::enum_decl:
            case Sym::interface_decl:
            case Sym::impl_decl:
            case Sym::struct_member:
            case Sym::enum_case:
            case Sym::method_sig:
            case Sym::method_decl:
            case Sym::field:
                expand_declaration(symbol, ctx, out);
                break;
            case Sym::fn_decl:
            case Sym::generics:
            case Sym::params:
            case Sym::result_clause:
            case Sym::throws_clause:
            case Sym::fn_body:
            case Sym::type:
                expand_signature(symbol, ctx, out);
                break;
            case Sym::block:
            case Sym::statement:
            case Sym::pattern:
                expand_statement(symbol, ctx, out);
                break;
            default:
                expand_expression(symbol, ctx, out);
                break;
        }
    }

    void expand_simple_item(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::item:
                item(out, ctx);
                break;
            case Sym::attributes:
                attributes(out);
                break;
            case Sym::import_decl:
                import_decl(out);
                break;
            case Sym::const_decl:
                const_decl(out, ctx);
                break;
            case Sym::type_decl:
                type_decl(out, ctx);
                break;
            case Sym::comptime_assert:
                comptime_assert(out, ctx);
                break;
            default:
                test_decl(out, ctx);
                break;
        }
    }

    void expand_declaration(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::struct_decl:
                struct_decl(out, ctx);
                break;
            case Sym::enum_decl:
                enum_decl(out, ctx);
                break;
            case Sym::interface_decl:
                interface_decl(out, ctx);
                break;
            case Sym::impl_decl:
                impl_decl(out, ctx);
                break;
            case Sym::struct_member:
                struct_member(out, ctx);
                break;
            case Sym::enum_case:
                enum_case(out, ctx);
                break;
            case Sym::method_sig:
                method_sig(out, ctx);
                break;
            case Sym::method_decl:
                method_decl(out, ctx);
                break;
            default:
                field(out, ctx);
                break;
        }
    }

    void expand_signature(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::fn_decl:
                fn_decl(out, ctx);
                break;
            case Sym::generics:
                generics(out, ctx);
                break;
            case Sym::params:
                params(out, ctx);
                break;
            case Sym::result_clause:
                result_clause(out, ctx);
                break;
            case Sym::throws_clause:
                throws_clause(out, ctx);
                break;
            case Sym::fn_body:
                fn_body(out, ctx);
                break;
            default:
                type(out, ctx);
                break;
        }
    }

    void expand_statement(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::block:
                block(out, ctx);
                break;
            case Sym::statement:
                statement(out, ctx);
                break;
            default:
                pattern(out, ctx);
                break;
        }
    }

    void expand_expression(Sym symbol, Ctx ctx, Out& out) {
        switch (symbol) {
            case Sym::expr:
                use(Prod::expr);
                out.sym(Sym::or_expr, ctx);
                break;
            case Sym::or_expr:
                binary_level(out, ctx, Prod::or_expr, Sym::and_expr, kOrOperators);
                break;
            case Sym::and_expr:
                binary_level(out, ctx, Prod::and_expr, Sym::cmp_expr, kAndOperators);
                break;
            case Sym::cmp_expr:
                cmp_expr(out, ctx);
                break;
            case Sym::catch_expr:
                catch_expr(out, ctx);
                break;
            case Sym::add_expr:
                binary_level(out, ctx, Prod::add_expr, Sym::mul_expr, kAddOperators);
                break;
            case Sym::mul_expr:
                binary_level(out, ctx, Prod::mul_expr, Sym::unary_expr, kMulOperators);
                break;
            case Sym::unary_expr:
                unary_expr(out, ctx);
                break;
            case Sym::postfix_expr:
                postfix_expr(out, ctx);
                break;
            case Sym::primary:
                primary(out, ctx);
                break;
            case Sym::match_expr:
                match_expr(out, ctx);
                break;
            case Sym::args:
                args(out, ctx);
                break;
            default:
                subscript(out, ctx);
                break;
        }
    }

    // ----- Helpers -----

    void use(Production production) const { counter_.use(production); }

    void spend() { --budget_; }

    [[nodiscard]] bool lean(Ctx ctx) const { return ctx.depth >= kMaxDepth || budget_ <= 0; }

    [[nodiscard]] std::string value_name() {
        Rng& rng = rng_.get();
        return std::string{rng.chance(10) ? rng.pick(kContextualNames) : rng.pick(kValueNames)};
    }

    [[nodiscard]] std::string plain_name() { return std::string{rng_.get().pick(kValueNames)}; }

    [[nodiscard]] std::string type_name() { return std::string{rng_.get().pick(kTypeNames)}; }

    // A path of one to three names from a pool. The first is glued when asked to.
    void path(Out& out, std::span<const std::string_view> pool, bool glue_first) {
        use(Prod::path);
        const std::size_t segments = 1 + rng_.get().choose({70, 25, 5});
        for (std::size_t index = 0; index < segments; ++index) {
            const std::string name{pool[rng_.get().below(pool.size())]};
            if (index > 0) {
                out.glue(".");
                out.glue(name);
            } else if (glue_first) {
                out.glue(name);
            } else {
                out.tok(name);
            }
        }
    }

    // A path of names in an expression, a pattern or a constraint.
    void value_path(Out& out, bool glue_first) {
        path(out, std::span<const std::string_view>{kValueNames}, glue_first);
    }

    void type_path(Out& out) { path(out, std::span<const std::string_view>{kTypeNames}, false); }

    void list_sep(Out& out) {
        use(Prod::list_sep);
        if (rng_.get().chance(55)) {
            out.glue(",");
        } else {
            out.newline();
        }
    }

    // The members of a body between its braces, separated by list_sep, with at most one trailing
    // separator.
    void body(Out& out, Ctx ctx, Sym member, std::size_t most) {
        out.tok("{");
        const std::size_t count = lean(ctx) ? rng_.get().below(2) : rng_.get().below(most + 1);
        for (std::size_t index = 0; index < count; ++index) {
            out.sym(member, ctx);
            if (index + 1 < count || rng_.get().chance(40)) {
                list_sep(out);
            }
        }
        out.tok("}");
    }

    void optional_pub(Out& out) {
        if (rng_.get().chance(25)) {
            out.tok("pub");
        }
    }

    // ----- Items -----

    void item(Out& out, Ctx ctx) {
        use(Prod::item);
        spend();
        if (rng_.get().chance(18)) {
            out.sym(Sym::attributes, ctx);
        }
        constexpr std::array kKinds{Sym::import_decl,    Sym::const_decl, Sym::type_decl,
                                    Sym::struct_decl,    Sym::enum_decl,  Sym::interface_decl,
                                    Sym::impl_decl,      Sym::fn_decl,    Sym::test_decl,
                                    Sym::comptime_assert};
        out.sym(kKinds.at(rng_.get().choose({10, 10, 8, 14, 10, 8, 8, 22, 6, 4})), ctx);
    }

    void attributes(Out& out) {
        const std::size_t count = 1 + rng_.get().below(2);
        for (std::size_t index = 0; index < count; ++index) {
            attribute(out);
            if (rng_.get().chance(60)) {
                out.newline();
            }
        }
    }

    void attribute(Out& out) {
        use(Prod::attribute);
        out.tok("@");
        out.glue(std::string{rng_.get().pick(kAttributeNames)});
        if (!rng_.get().chance(60)) {
            return;
        }
        out.glue("(");
        const std::size_t count = rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            attr_arg(out);
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue(")");
    }

    void attr_arg(Out& out) {
        use(Prod::attr_arg);
        switch (rng_.get().choose({50, 25, 25})) {
            case 0:
                path(out, std::span<const std::string_view>{kTypeNames}, false);
                break;
            case 1:
                out.tok(std::string{rng_.get().pick(kIntegers)});
                break;
            default:
                out.tok(std::string{rng_.get().pick(kStrings)});
                break;
        }
    }

    void import_decl(Out& out) {
        use(Prod::import_decl);
        spend();
        optional_pub(out);
        out.tok("import");
        path(out, std::span<const std::string_view>{kModules}, false);
        switch (rng_.get().choose({50, 20, 30})) {
            case 1:
                out.tok("as");
                out.tok(plain_name());
                break;
            case 2:
                import_list(out);
                break;
            default:
                break;
        }
    }

    void import_list(Out& out) {
        use(Prod::import_list);
        out.glue(".");
        out.glue("{");
        const std::size_t count = 1 + rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::import_item);
            out.tok(plain_name());
            if (rng_.get().chance(30)) {
                out.tok("as");
                out.tok(plain_name());
            }
            if (index + 1 < count || rng_.get().chance(25)) {
                out.glue(",");
            }
        }
        out.tok("}");
    }

    void const_decl(Out& out, Ctx ctx) {
        use(Prod::const_decl);
        use(Prod::const_binding);
        spend();
        optional_pub(out);
        out.tok("const");
        out.tok(value_name());
        if (rng_.get().chance(35)) {
            out.glue(":");
            out.sym(Sym::type, ctx);
        }
        out.tok("=");
        out.sym(Sym::expr, nested(ctx));
    }

    void type_decl(Out& out, Ctx ctx) {
        use(Prod::type_decl);
        spend();
        optional_pub(out);
        out.tok("type");
        out.tok(type_name());
        out.tok("=");
        out.sym(Sym::type, ctx);
    }

    void test_decl(Out& out, Ctx ctx) {
        use(Prod::test_decl);
        spend();
        out.tok("test");
        out.tok(std::string{rng_.get().pick(kTestNames)});
        out.sym(Sym::block, ctx);
    }

    void comptime_assert(Out& out, Ctx ctx) {
        use(Prod::comptime_assert);
        spend();
        out.tok("comptime");
        out.tok("assert");
        out.glue("(");
        out.sym(Sym::expr, nested(ctx));
        out.glue(")");
    }

    // ----- Structs, enums, interfaces and impls -----

    void conformance(Out& out) {
        use(Prod::conformance);
        out.glue(":");
        type_path(out);
        while (rng_.get().chance(25)) {
            out.tok("+");
            type_path(out);
        }
    }

    void struct_decl(Out& out, Ctx ctx) {
        use(Prod::struct_decl);
        use(Prod::struct_body);
        spend();
        optional_pub(out);
        out.tok("struct");
        out.tok(type_name());
        if (rng_.get().chance(20)) {
            out.sym(Sym::generics, ctx);
        }
        if (rng_.get().chance(20)) {
            conformance(out);
        }
        body(out, ctx, Sym::struct_member, 4);
    }

    void enum_decl(Out& out, Ctx ctx) {
        use(Prod::enum_decl);
        use(Prod::enum_body);
        spend();
        optional_pub(out);
        out.tok("enum");
        out.tok(type_name());
        if (rng_.get().chance(15)) {
            out.sym(Sym::generics, ctx);
        }
        if (rng_.get().chance(15)) {
            conformance(out);
        }
        enum_body(out, ctx);
    }

    // Cases, and after at least one of them, methods.
    void enum_body(Out& out, Ctx ctx) {
        out.tok("{");
        const std::size_t cases = lean(ctx) ? rng_.get().below(2) : rng_.get().below(5);
        const std::size_t methods = cases == 0 || lean(ctx) ? 0 : rng_.get().below(3);
        for (std::size_t index = 0; index < cases + methods; ++index) {
            if (index >= cases && rng_.get().chance(12)) {
                out.sym(Sym::attributes, ctx);
            }
            out.sym(index < cases ? Sym::enum_case : Sym::method_decl, ctx);
            if (index + 1 < cases + methods || rng_.get().chance(40)) {
                list_sep(out);
            }
        }
        out.tok("}");
    }

    void interface_decl(Out& out, Ctx ctx) {
        use(Prod::interface_decl);
        spend();
        optional_pub(out);
        out.tok("interface");
        out.tok(type_name());
        body(out, ctx, Sym::method_sig, 3);
    }

    void impl_decl(Out& out, Ctx ctx) {
        use(Prod::impl_decl);
        spend();
        out.tok("impl");
        type_path(out);
        out.tok("for");
        out.sym(Sym::type, ctx);
        body(out, ctx, Sym::method_decl, 3);
    }

    void struct_member(Out& out, Ctx ctx) {
        use(Prod::struct_member);
        spend();
        if (rng_.get().chance(10)) {
            use(Prod::drop_block);
            out.tok("drop");
            out.sym(Sym::block, ctx);
            return;
        }
        if (rng_.get().chance(12)) {
            out.sym(Sym::attributes, ctx);
        }
        out.sym(rng_.get().chance(60) ? Sym::field : Sym::method_decl, ctx);
    }

    void field(Out& out, Ctx ctx) {
        use(Prod::field);
        optional_pub(out);
        out.tok(value_name());
        out.glue(":");
        out.sym(Sym::type, ctx);
        if (rng_.get().chance(25)) {
            out.tok("=");
            out.sym(Sym::expr, nested(ctx));
        }
    }

    void enum_case(Out& out, Ctx ctx) {
        use(Prod::enum_case);
        spend();
        out.tok(value_name());
        if (!rng_.get().chance(40)) {
            return;
        }
        out.glue("(");
        const std::size_t count = 1 + rng_.get().below(2);
        if (count == 1 && rng_.get().chance(30)) {
            out.tok("from");
        }
        for (std::size_t index = 0; index < count; ++index) {
            out.sym(Sym::type, nested(ctx));
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue(")");
    }

    // ----- Functions -----

    void receiver(Out& out) {
        use(Prod::receiver_mode);
        const std::string_view mode = rng_.get().pick(kReceivers);
        if (mode != "static") {
            use(Prod::access_mode);
        }
        out.tok(std::string{mode});
    }

    // The part of a function that both a function, a method and a signature share: the name, the
    // generics, the parameters, the result and the throws clause.
    void signature(Out& out, Ctx ctx) {
        use(Prod::fn_sig);
        out.tok("fn");
        out.tok(value_name());
        if (rng_.get().chance(20)) {
            out.sym(Sym::generics, ctx);
        }
        out.sym(Sym::params, ctx);
        if (rng_.get().chance(50)) {
            out.sym(Sym::result_clause, ctx);
        }
        if (rng_.get().chance(25)) {
            out.sym(Sym::throws_clause, ctx);
        }
    }

    void fn_decl(Out& out, Ctx ctx) {
        use(Prod::fn_decl);
        spend();
        optional_pub(out);
        signature(out, ctx);
        out.sym(Sym::fn_body, ctx);
    }

    void method_decl(Out& out, Ctx ctx) {
        use(Prod::method_decl);
        spend();
        optional_pub(out);
        if (rng_.get().chance(50)) {
            receiver(out);
        }
        signature(out, ctx);
        out.sym(Sym::fn_body, ctx);
    }

    void method_sig(Out& out, Ctx ctx) {
        use(Prod::method_sig);
        spend();
        if (rng_.get().chance(50)) {
            receiver(out);
        }
        signature(out, ctx);
    }

    void fn_body(Out& out, Ctx ctx) {
        use(Prod::fn_body);
        if (rng_.get().chance(75)) {
            out.sym(Sym::block, ctx);
        } else {
            out.tok("=>");
            out.sym(Sym::expr, nested(ctx));
        }
    }

    void generics(Out& out, Ctx /*ctx*/) {
        use(Prod::generics);
        out.glue("<");
        const std::size_t count = 1 + rng_.get().below(2);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::generic_param);
            out.tok(type_name());
            if (rng_.get().chance(50)) {
                out.glue(":");
                const std::size_t bounds = 1 + rng_.get().below(2);
                for (std::size_t bound = 0; bound < bounds; ++bound) {
                    use(Prod::constraint);
                    if (bound > 0) {
                        out.tok("+");
                    }
                    type_path(out);
                }
            }
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue(">");
    }

    void params(Out& out, Ctx ctx) {
        use(Prod::params);
        out.glue("(");
        const std::size_t count = lean(ctx) ? rng_.get().below(2) : rng_.get().below(4);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::param);
            if (rng_.get().chance(35)) {
                use(Prod::access_mode);
                out.tok(std::string{rng_.get().pick(kModes)});
            }
            out.tok(plain_name());
            out.glue(":");
            out.sym(Sym::type, nested(ctx));
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue(")");
    }

    void result_clause(Out& out, Ctx ctx) {
        use(Prod::result);
        if (rng_.get().chance(12)) {
            out.newline();
        }
        out.tok("->");
        out.sym(Sym::type, nested(ctx));
        if (rng_.get().chance(20)) {
            use(Prod::from_clause);
            out.tok("from");
            out.tok(rng_.get().chance(25) ? "self" : plain_name());
        }
    }

    void throws_clause(Out& out, Ctx ctx) {
        use(Prod::throws_clause);
        if (rng_.get().chance(12)) {
            out.newline();
        }
        out.tok("throws");
        out.glue("(");
        out.sym(Sym::type, nested(ctx));
        out.glue(")");
    }

    // ----- Types -----

    void type(Out& out, Ctx ctx) {
        use(Prod::type);
        spend();
        if (lean(ctx) || rng_.get().chance(70)) {
            named_type(out, ctx);
            return;
        }
        use(Prod::array_type);
        out.tok("[");
        out.sym(Sym::type, nested(ctx));
        out.glue(";");
        out.sym(Sym::expr, nested(ctx));
        out.glue("]");
    }

    void named_type(Out& out, Ctx ctx) {
        use(Prod::named_type);
        const bool library = rng_.get().chance(35);
        if (library) {
            path(out, std::span<const std::string_view>{kLibraryTypes}, false);
        } else {
            type_path(out);
        }
        if (lean(ctx) || !(library || rng_.get().chance(10))) {
            return;
        }
        use(Prod::type_args);
        out.glue("<");
        const std::size_t count = 1 + rng_.get().below(2);
        for (std::size_t index = 0; index < count; ++index) {
            out.sym(Sym::type, nested(ctx));
            if (index + 1 < count) {
                out.glue(",");
            }
        }
        out.glue(">");
    }

    // ----- Statements -----

    void block(Out& out, Ctx ctx) {
        use(Prod::block);
        spend();
        out.tok("{");
        const std::size_t count = lean(ctx) ? rng_.get().below(2) : rng_.get().below(5);
        for (std::size_t index = 0; index < count; ++index) {
            if (index > 0) {
                out.newline();
            }
            out.sym(Sym::statement, nested(ctx));
        }
        out.tok("}");
    }

    void statement(Out& out, Ctx ctx) {
        use(Prod::statement);
        spend();
        if (lean(ctx)) {
            switch (rng_.get().choose({40, 30, 30})) {
                case 0:
                    return_statement(out, ctx);
                    break;
                case 1:
                    expr_statement(out, ctx);
                    break;
                default:
                    binding(out, ctx);
                    break;
            }
            return;
        }
        switch (rng_.get().choose({20, 5, 18, 10, 8, 7, 4, 3, 4, 27})) {
            case 0:
                binding(out, ctx);
                break;
            case 1:
                use(Prod::discard_stmt);
                out.tok("_");
                out.tok("=");
                out.sym(Sym::expr, nested(ctx));
                break;
            case 2:
                assignment(out, ctx);
                break;
            case 3:
                if_statement(out, ctx);
                break;
            case 4:
                for_statement(out, ctx);
                break;
            case 5:
                return_statement(out, ctx);
                break;
            case 6:
                use(Prod::throw_stmt);
                out.tok("throw");
                out.sym(Sym::expr, nested(ctx));
                break;
            case 7:
                out.sym(Sym::comptime_assert, ctx);
                break;
            case 8:
                out.sym(Sym::block, ctx);
                break;
            default:
                expr_statement(out, ctx);
                break;
        }
    }

    void binding(Out& out, Ctx ctx) {
        if (rng_.get().chance(25)) {
            use(Prod::const_binding);
            out.tok("const");
        } else {
            use(Prod::binding_stmt);
            out.tok(rng_.get().chance(70) ? "let" : "var");
        }
        out.tok(value_name());
        if (rng_.get().chance(30)) {
            out.glue(":");
            out.sym(Sym::type, nested(ctx));
        }
        out.tok("=");
        out.sym(Sym::expr, nested(ctx));
    }

    void assignment(Out& out, Ctx ctx) {
        use(Prod::assignment_stmt);
        use(Prod::place);
        use(Prod::assign_op);
        out.sym(Sym::postfix_expr,
                Ctx{.depth = deeper(ctx.depth), .head = false, .tail = Tail::place});
        out.tok(rng_.get().chance(10) ? std::string{"="}
                                      : std::string{rng_.get().pick(kCompoundAssign)});
        out.sym(Sym::expr, nested(ctx));
    }

    void if_statement(Out& out, Ctx ctx) {
        use(Prod::if_stmt);
        out.tok("if");
        out.sym(Sym::expr, Ctx{.depth = deeper(ctx.depth), .head = true, .tail = Tail::none});
        out.sym(Sym::block, ctx);
        for (int chained = 0; chained < 2 && rng_.get().chance(25); ++chained) {
            out.tok("else");
            out.tok("if");
            out.sym(Sym::expr, Ctx{.depth = deeper(ctx.depth), .head = true, .tail = Tail::none});
            out.sym(Sym::block, ctx);
        }
        if (rng_.get().chance(40)) {
            out.tok("else");
            out.sym(Sym::block, ctx);
        }
    }

    void for_statement(Out& out, Ctx ctx) {
        use(Prod::for_stmt);
        out.tok("for");
        out.tok(rng_.get().chance(25) ? "_" : plain_name());
        out.tok("in");
        const Ctx head{.depth = deeper(ctx.depth), .head = true, .tail = Tail::none};
        out.sym(Sym::expr, head);
        out.tok("..");
        out.sym(Sym::expr, head);
        out.sym(Sym::block, ctx);
    }

    void return_statement(Out& out, Ctx ctx) {
        use(Prod::return_stmt);
        out.tok("return");
        if (rng_.get().chance(65)) {
            out.sym(Sym::expr, nested(ctx));
        }
    }

    // `catch`, an optional capture, and a block or a sum. A head takes no block.
    void catch_clause(Out& out, Ctx ctx) {
        out.tok("catch");
        if (rng_.get().chance(40)) {
            use(Prod::catch_capture);
            out.tok("|");
            out.tok(plain_name());
            out.tok("|");
        }
        if (!ctx.head && rng_.get().chance(45)) {
            out.sym(Sym::block, ctx);
        } else {
            out.sym(Sym::add_expr, operand(ctx));
        }
    }

    void expr_statement(Out& out, Ctx ctx) {
        use(Prod::expr_stmt);
        if (!lean(ctx) && rng_.get().chance(15)) {
            out.sym(Sym::match_expr, nested(ctx));
            return;
        }
        out.sym(Sym::postfix_expr,
                Ctx{.depth = deeper(ctx.depth), .head = false, .tail = Tail::call_end});
        if (!lean(ctx) && rng_.get().chance(25)) {
            use(Prod::suffix);
            out.glue("?");
        }
        if (!lean(ctx) && rng_.get().chance(25)) {
            catch_clause(out, nested(ctx));
        }
    }

    // ----- Expressions -----

    // A level of the left-associative binary operators: one operand of the next level, and then
    // an operator and an operand some times.
    void binary_level(Out& out, Ctx ctx, Production production, Sym next,
                      std::span<const std::string_view> operators) {
        use(production);
        out.sym(next, operand(ctx));
        if (lean(ctx)) {
            return;
        }
        const std::size_t count = rng_.get().choose({80, 15, 5});
        for (std::size_t index = 0; index < count; ++index) {
            spend();
            out.tok(std::string{operators[rng_.get().below(operators.size())]});
            out.sym(next, operand(ctx));
        }
    }

    void cmp_expr(Out& out, Ctx ctx) {
        use(Prod::cmp_expr);
        out.sym(Sym::catch_expr, operand(ctx));
        if (!lean(ctx) && rng_.get().chance(22)) {
            spend();
            use(Prod::cmp_op);
            out.tok(std::string{rng_.get().pick(kCompare)});
            out.sym(Sym::catch_expr, operand(ctx));
        }
    }

    void catch_expr(Out& out, Ctx ctx) {
        use(Prod::catch_expr);
        out.sym(Sym::add_expr, operand(ctx));
        if (!lean(ctx) && rng_.get().chance(12)) {
            spend();
            catch_clause(out, ctx);
        }
    }

    void unary_expr(Out& out, Ctx ctx) {
        use(Prod::unary_expr);
        if (!lean(ctx) && rng_.get().chance(10)) {
            spend();
            out.tok(rng_.get().chance(60) ? "-" : "!");
            out.sym(Sym::unary_expr,
                    Ctx{.depth = deeper(ctx.depth), .head = ctx.head, .tail = Tail::none});
        } else {
            out.sym(Sym::postfix_expr, operand(ctx));
        }
    }

    void postfix_expr(Out& out, Ctx ctx) {
        use(Prod::postfix_expr);
        if (ctx.tail == Tail::none) {
            out.sym(Sym::primary, ctx);
            const std::size_t count = lean(ctx) ? 0 : rng_.get().choose({50, 30, 15, 5});
            for (std::size_t index = 0; index < count; ++index) {
                spend();
                suffix(out, ctx, rng_.get().choose({40, 25, 25, 10}));
            }
            return;
        }
        // A place or a call at the end of a statement: a base, some suffixes, and the last one.
        const std::size_t middle = lean(ctx) ? 0 : rng_.get().choose({55, 35, 10});
        const bool bare = ctx.tail == Tail::place && middle == 0 && rng_.get().chance(40);
        const Ctx base{.depth = ctx.depth, .head = false, .tail = bare ? Tail::place : Tail::base};
        out.sym(Sym::primary, base);
        for (std::size_t index = 0; index < middle; ++index) {
            spend();
            suffix(out, ctx, rng_.get().choose({40, 25, 25, 0}));
        }
        if (bare) {
            return;
        }
        if (ctx.tail == Tail::call_end) {
            suffix(out, ctx, 0);
        } else {
            suffix(out, ctx, rng_.get().chance(60) ? 2U : 1U, ctx.tail == Tail::place);
        }
    }

    // A suffix: 0 a call, 1 an index, 2 a member, 3 `?`. The last suffix of a place is no slice.
    void suffix(Out& out, Ctx ctx, std::size_t kind, bool ends_place = false) {
        use(Prod::suffix);
        Ctx inner = nested(ctx);
        if (ends_place && kind == 1) {
            inner.tail = Tail::place;
        }
        switch (kind) {
            case 0:
                out.glue("(");
                if (!lean(ctx) && rng_.get().chance(75)) {
                    out.sym(Sym::args, inner);
                }
                out.glue(")");
                break;
            case 1:
                out.glue("[");
                out.sym(Sym::subscript, inner);
                out.glue("]");
                break;
            case 2:
                out.glue(".");
                out.glue(value_name());
                break;
            default:
                out.glue("?");
                break;
        }
    }

    void args(Out& out, Ctx ctx) {
        use(Prod::args);
        const std::size_t count = lean(ctx) ? 1 : 1 + rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::arg);
            out.sym(Sym::expr, ctx);
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
    }

    void bound(Out& out, Ctx ctx) {
        use(Prod::bound);
        if (rng_.get().chance(15)) {
            out.tok("^");
        }
        out.sym(Sym::expr, ctx);
    }

    void subscript(Out& out, Ctx ctx) {
        use(Prod::subscript);
        if (rng_.get().chance(50)) {
            bound(out, operand(ctx));
            return;
        }
        if (rng_.get().chance(60)) {
            bound(out, operand(ctx));
        }
        out.tok("..");
        if (rng_.get().chance(60)) {
            bound(out, operand(ctx));
        }
        // A slice is no place: where it would end one, an index follows it. It takes no draw, so
        // the rest of the program is the same.
        if (ctx.tail == Tail::place) {
            out.glue("]");
            out.glue("[");
            out.glue("0");
        }
    }

    void literal(Out& out) {
        use(Prod::literal);
        Rng& rng = rng_.get();
        switch (rng.choose({40, 15, 20, 12, 13})) {
            case 0:
                out.tok(std::string{rng.pick(kIntegers)});
                break;
            case 1:
                out.tok(std::string{rng.pick(kFloats)});
                break;
            case 2:
                out.tok(std::string{rng.pick(kStrings)});
                break;
            case 3:
                out.tok("true");
                break;
            default:
                out.tok("false");
                break;
        }
    }

    void context_case(Out& out) {
        out.tok(".");
        out.glue(std::string{rng_.get().pick(kCaseNames)});
    }

    void primary(Out& out, Ctx ctx) {
        use(Prod::primary);
        spend();
        if (ctx.tail == Tail::place) {
            value_path(out, false);
            return;
        }
        if (ctx.tail == Tail::base) {
            if (rng_.get().chance(15)) {
                out.tok("self");
            } else {
                value_path(out, false);
            }
            return;
        }
        // The weights: literal, path, self, a context case, parentheses, a struct literal, an
        // array literal, a match. A head takes neither a struct literal nor a match.
        const std::size_t kind =
            lean(ctx)
                ? rng_.get().choose({40, 40, 8, 12, 0, 0, 0, 0})
                : rng_.get().choose({24, 24, 5, 8, 8, ctx.head ? 0U : 8U, 8U, ctx.head ? 0U : 5U});
        switch (kind) {
            case 0:
                literal(out);
                break;
            case 1:
                value_path(out, false);
                break;
            case 2:
                out.tok("self");
                break;
            case 3:
                context_case(out);
                break;
            case 4:
                out.tok("(");
                out.sym(Sym::expr, nested(ctx));
                out.glue(")");
                break;
            case 5:
                struct_literal(out, ctx);
                break;
            case 6:
                array_literal(out, ctx);
                break;
            default:
                out.sym(Sym::match_expr, nested(ctx));
                break;
        }
    }

    void struct_literal(Out& out, Ctx ctx) {
        use(Prod::struct_literal);
        path(out, std::span<const std::string_view>{kTypeNames}, false);
        out.tok("{");
        const std::size_t count = rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::field_init);
            out.tok(plain_name());
            out.glue(":");
            out.sym(Sym::expr, nested(ctx));
            if (index + 1 < count || rng_.get().chance(30)) {
                list_sep(out);
            }
        }
        out.tok("}");
    }

    void array_literal(Out& out, Ctx ctx) {
        use(Prod::array_literal);
        out.tok("[");
        const std::size_t count = rng_.get().below(4);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::element);
            if (rng_.get().chance(20)) {
                out.tok("..");
            }
            out.sym(Sym::expr, nested(ctx));
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue("]");
    }

    void match_expr(Out& out, Ctx ctx) {
        use(Prod::match_expr);
        out.tok("match");
        out.sym(Sym::expr, Ctx{.depth = ctx.depth, .head = true, .tail = Tail::none});
        out.tok("{");
        const std::size_t count = lean(ctx) ? 1 : 1 + rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            use(Prod::arm);
            out.sym(Sym::pattern, nested(ctx));
            out.tok("=>");
            if (!lean(ctx) && rng_.get().chance(30)) {
                out.sym(Sym::block, nested(ctx));
            } else {
                out.sym(Sym::expr, nested(ctx));
            }
            if (index + 1 < count || rng_.get().chance(40)) {
                list_sep(out);
            }
        }
        out.tok("}");
    }

    // ----- Patterns -----

    void pattern(Out& out, Ctx ctx) {
        use(Prod::pattern);
        spend();
        const std::size_t kind =
            lean(ctx) ? rng_.get().choose({50, 50, 0}) : rng_.get().choose({20, 25, 55});
        if (kind == 0) {
            out.tok("_");
        } else if (kind == 1) {
            out.tok(plain_name());
        } else {
            case_pattern(out, ctx);
        }
    }

    void case_pattern(Out& out, Ctx ctx) {
        use(Prod::case_pattern);
        if (rng_.get().chance(55)) {
            context_case(out);
        } else {
            out.tok(type_name());
            out.glue(".");
            path(out, std::span<const std::string_view>{kCaseNames}, true);
        }
        if (lean(ctx) || !rng_.get().chance(55)) {
            return;
        }
        out.glue("(");
        const std::size_t count = rng_.get().below(3);
        for (std::size_t index = 0; index < count; ++index) {
            out.sym(Sym::pattern, nested(ctx));
            if (index + 1 < count || rng_.get().chance(20)) {
                out.glue(",");
            }
        }
        out.glue(")");
    }

    std::reference_wrapper<Rng> rng_;
    Counter counter_;
    Emitter emitter_;
    int budget_ = 0;
    unsigned max_depth_ = 0;
    std::size_t max_spend_ = 0;
};

}  // namespace

GeneratedProgram generate_program(std::uint64_t seed, Coverage& coverage) {
    Rng rng{seed};
    Derivation derivation{rng, coverage};
    return derivation.program(seed);
}

}  // namespace nex_test
