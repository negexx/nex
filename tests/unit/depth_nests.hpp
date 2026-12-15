// The nests of the depth tests (slice 3, step 11): programs that hold a given number of live depth
// guards at their deepest point, written by iterative generators, with the offset of the token
// whose guard is the 257th. Used by depth_test.cpp.
//
// How a nest counts. The parser takes one guard where a level opens (parser_depth.hpp), and the
// generator mirrors it: open_guard is called at the token where the parser takes the guard, and
// release where the construct ends. A leaf that takes a guard and gives it back at once (a type
// name, a wildcard pattern, the condition of an if) is leaf(). The peak is the most live guards at
// any moment, and it is the number of levels of the nest. The 257th live guard is the first token
// that the parser reports, so over_at is the offset that open_guard saw when the live count became
// 257, whichever site it was.
//
// A frame is one construct that stays open while the next is nested in it. It starts in a context,
// the kind of thing the next token is (an expression, a statement, a type or a pattern), and leaves
// the context of what it holds. The grammar decides which frame may hold which: a pattern holds
// patterns only, so a pattern is always the innermost construct of a nest; a type holds a type, and
// through the length of an array an expression; an expression holds an expression, and through a
// catch block or a match arm a statement; a statement holds statements and expressions, and through
// an annotation a type. Every builder is iterative, and so is every check on the tree.
#pragma once

#include "frontend/parser_depth.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex_test {

// The limit, written out: the tests pin the number, so a change of kMaxDepth fails them (one test
// states that the two are the same).
constexpr std::size_t kNestLimit = 256;

constexpr std::size_t kSiteCount = nex::kDepthSites.size();

// The position of a site in nex::kDepthSites, which lists them in declaration order.
[[nodiscard]] constexpr std::size_t site_index(nex::DepthSite site) noexcept {
    return static_cast<std::size_t>(std::to_underlying(site));
}

// What the end of a construct writes: some text, then maybe a leaf expression `1`, then some more
// text, then the guards that the construct held are released.
struct Closer {
    std::string_view before;
    bool leaf = false;
    std::string_view after;
    std::size_t guards = 0;
};

// A program being written, and the guards that its tokens open.
struct Nest {
    std::string source;
    std::size_t live = 0;
    std::size_t peak = 0;
    // The offset of the token whose guard is the 257th live one, and the site of that guard.
    std::size_t over_at = std::string::npos;
    std::optional<nex::DepthSite> over_site;
    // The guards opened, for each site, leaves included.
    std::array<std::size_t, kSiteCount> opened{};
    // What each open construct writes when it ends, innermost last.
    std::vector<Closer> closers;
    // The pairs (outer site, inner site) that sit directly one in the other, as the walk of
    // mixed_nest chose them: adjacent[outer * kSiteCount + inner].
    std::array<bool, kSiteCount * kSiteCount> adjacent{};
};

// The guard of the next token opens now: call it before the token is written.
inline void open_guard(Nest& nest, nex::DepthSite site) {
    ++nest.live;
    ++nest.opened.at(site_index(site));
    nest.peak = std::max(nest.peak, nest.live);
    if (nest.live == kNestLimit + 1 && nest.over_at == std::string::npos) {
        nest.over_at = nest.source.size();
        nest.over_site = site;
    }
}

inline void release(Nest& nest, std::size_t guards) { nest.live -= guards; }

inline void put(Nest& nest, std::string_view text) { nest.source += text; }

// A token that opens a guard and gives it back at once.
inline void leaf(Nest& nest, nex::DepthSite site, std::string_view token) {
    open_guard(nest, site);
    put(nest, token);
    release(nest, 1);
}

// Ends every open construct, innermost first.
inline void finish(Nest& nest) {
    for (const Closer& closer : std::views::reverse(nest.closers)) {
        put(nest, closer.before);
        if (closer.leaf) {
            leaf(nest, nex::DepthSite::expression, "1");
        }
        put(nest, closer.after);
        release(nest, closer.guards);
    }
    nest.closers.clear();
}

// ----- The frames -----

enum class Context { expression, statement, type, pattern };

// The guards that the leaf at the end of a context takes: an expression is a name (the guard of
// the expression that holds it is already counted) and a statement block is empty, a type is a
// name and a pattern a wildcard, each a guard of its own.
[[nodiscard]] constexpr std::size_t terminal_cost(Context context) noexcept {
    return context == Context::type || context == Context::pattern ? 1 : 0;
}

inline void write_terminal(Nest& nest, Context context) {
    switch (context) {
        case Context::expression:
            put(nest, "a");
            return;
        case Context::statement:
            return;
        case Context::type:
            leaf(nest, nex::DepthSite::type, "u8");
            return;
        case Context::pattern:
            leaf(nest, nex::DepthSite::pattern, "_");
            return;
    }
    std::unreachable();
}

// A wrapper of an expression: the text before, the guard of the expression inside, the text after.
inline void wrap(Nest& nest, std::string_view open, std::string_view close) {
    put(nest, open);
    open_guard(nest, nex::DepthSite::expression);
    nest.closers.push_back(Closer{.before = close, .leaf = false, .after = "", .guards = 1});
}

inline void paren(Nest& nest) { wrap(nest, "(", ")"); }

inline void array_literal(Nest& nest) { wrap(nest, "[", "]"); }

inline void call_argument(Nest& nest) { wrap(nest, "f(", ")"); }

inline void subscript_bound(Nest& nest) { wrap(nest, "a[", "]"); }

inline void struct_field(Nest& nest) { wrap(nest, "S { x: ", " }"); }

// The operand of a prefix operator: the guard is taken at the operator.
inline void prefix_operator(Nest& nest) {
    open_guard(nest, nex::DepthSite::prefix);
    put(nest, "!");
    nest.closers.push_back(Closer{.before = "", .leaf = false, .after = "", .guards = 1});
}

// A block opens its guard at the brace.
inline void open_block(Nest& nest, std::string_view closing) {
    open_guard(nest, nex::DepthSite::block);
    put(nest, "{ ");
    nest.closers.push_back(Closer{.before = closing, .leaf = false, .after = "", .guards = 1});
}

inline void catch_block(Nest& nest) {
    put(nest, "x catch ");
    open_block(nest, "} ");
}

inline void match_arm_block(Nest& nest) {
    put(nest, "match ");
    leaf(nest, nex::DepthSite::expression, "a");
    put(nest, " { ");
    leaf(nest, nex::DepthSite::pattern, "_");
    put(nest, " => ");
    open_block(nest, "} }");
}

// A match whose arm is `=> 1`: the patterns are written inside it, and nothing nests in the arm.
inline void match_patterns(Nest& nest) {
    put(nest, "match ");
    leaf(nest, nex::DepthSite::expression, "a");
    put(nest, " { ");
    nest.closers.push_back(Closer{.before = " => ", .leaf = true, .after = " }", .guards = 0});
}

inline void block_statement(Nest& nest) { open_block(nest, "} "); }

inline void if_statement(Nest& nest) {
    put(nest, "if ");
    leaf(nest, nex::DepthSite::expression, "a");
    put(nest, " ");
    open_block(nest, "} ");
}

inline void for_statement(Nest& nest) {
    put(nest, "for i in ");
    leaf(nest, nex::DepthSite::expression, "0");
    put(nest, "..");
    leaf(nest, nex::DepthSite::expression, "n");
    put(nest, " ");
    open_block(nest, "} ");
}

// A statement that holds an expression: the guard of the expression opens after the keyword.
inline void let_statement(Nest& nest) {
    put(nest, "let a = ");
    open_guard(nest, nex::DepthSite::expression);
    nest.closers.push_back(Closer{.before = "", .leaf = false, .after = "", .guards = 1});
}

inline void return_statement(Nest& nest) {
    put(nest, "return ");
    open_guard(nest, nex::DepthSite::expression);
    nest.closers.push_back(Closer{.before = "", .leaf = false, .after = "", .guards = 1});
}

// `let a: T = 1`: the type is written inside, and the initializer after it.
inline void annotated_let(Nest& nest) {
    put(nest, "let a: ");
    nest.closers.push_back(Closer{.before = " = ", .leaf = true, .after = "", .guards = 0});
}

// An array type holds its element, and its length (a leaf) comes after it.
inline void array_type(Nest& nest) {
    open_guard(nest, nex::DepthSite::type);
    put(nest, "[");
    nest.closers.push_back(Closer{.before = "; ", .leaf = true, .after = "]", .guards = 1});
}

inline void generic_type(Nest& nest) {
    open_guard(nest, nex::DepthSite::type);
    put(nest, "A<");
    nest.closers.push_back(Closer{.before = ">", .leaf = false, .after = "", .guards = 1});
}

// An array type whose element is a leaf and whose length is the expression that nests.
inline void array_length(Nest& nest) {
    open_guard(nest, nex::DepthSite::type);
    put(nest, "[");
    leaf(nest, nex::DepthSite::type, "u8");
    put(nest, "; ");
    open_guard(nest, nex::DepthSite::expression);
    nest.closers.push_back(Closer{.before = "]", .leaf = false, .after = "", .guards = 2});
}

inline void case_pattern(Nest& nest) {
    open_guard(nest, nex::DepthSite::pattern);
    put(nest, ".b(");
    nest.closers.push_back(Closer{.before = ")", .leaf = false, .after = "", .guards = 1});
}

using Write = void (*)(Nest&);

// One frame: where it may be written, what it holds, the guards that it leaves open, and the sites
// of the first and of the last of them (none for a frame that opens no guard that stays).
struct Frame {
    std::string_view name;
    Context from;
    Context to;
    std::size_t cost;
    std::optional<nex::DepthSite> first;
    std::optional<nex::DepthSite> last;
    Write write;
    // True for a frame that belongs to the binary level of an expression, as a catch does: it
    // cannot be the operand of a prefix operator, because the operand is a unary expression and
    // ends before the catch (`!x catch { .. }` is `(!x) catch { .. }`, so the block is not inside
    // the guard of the operator).
    bool ends_operand = false;
};

constexpr nex::DepthSite kExpressionSite = nex::DepthSite::expression;
constexpr nex::DepthSite kBlockSite = nex::DepthSite::block;
constexpr nex::DepthSite kTypeSite = nex::DepthSite::type;

constexpr std::array kFrames{
    Frame{.name = "paren",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = paren},
    Frame{.name = "array literal",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = array_literal},
    Frame{.name = "call argument",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = call_argument},
    Frame{.name = "subscript bound",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = subscript_bound},
    Frame{.name = "struct field",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = struct_field},
    Frame{.name = "prefix operator",
          .from = Context::expression,
          .to = Context::expression,
          .cost = 1,
          .first = nex::DepthSite::prefix,
          .last = nex::DepthSite::prefix,
          .write = prefix_operator},
    Frame{.name = "catch block",
          .from = Context::expression,
          .to = Context::statement,
          .cost = 1,
          .first = kBlockSite,
          .last = kBlockSite,
          .write = catch_block,
          .ends_operand = true},
    Frame{.name = "match arm block",
          .from = Context::expression,
          .to = Context::statement,
          .cost = 1,
          .first = kBlockSite,
          .last = kBlockSite,
          .write = match_arm_block},
    Frame{.name = "match patterns",
          .from = Context::expression,
          .to = Context::pattern,
          .cost = 0,
          .first = std::nullopt,
          .last = std::nullopt,
          .write = match_patterns},
    Frame{.name = "block statement",
          .from = Context::statement,
          .to = Context::statement,
          .cost = 1,
          .first = kBlockSite,
          .last = kBlockSite,
          .write = block_statement},
    Frame{.name = "if",
          .from = Context::statement,
          .to = Context::statement,
          .cost = 1,
          .first = kBlockSite,
          .last = kBlockSite,
          .write = if_statement},
    Frame{.name = "for",
          .from = Context::statement,
          .to = Context::statement,
          .cost = 1,
          .first = kBlockSite,
          .last = kBlockSite,
          .write = for_statement},
    Frame{.name = "let",
          .from = Context::statement,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = let_statement},
    Frame{.name = "return",
          .from = Context::statement,
          .to = Context::expression,
          .cost = 1,
          .first = kExpressionSite,
          .last = kExpressionSite,
          .write = return_statement},
    Frame{.name = "annotated let",
          .from = Context::statement,
          .to = Context::type,
          .cost = 0,
          .first = std::nullopt,
          .last = std::nullopt,
          .write = annotated_let},
    Frame{.name = "array type",
          .from = Context::type,
          .to = Context::type,
          .cost = 1,
          .first = kTypeSite,
          .last = kTypeSite,
          .write = array_type},
    Frame{.name = "type argument",
          .from = Context::type,
          .to = Context::type,
          .cost = 1,
          .first = kTypeSite,
          .last = kTypeSite,
          .write = generic_type},
    Frame{.name = "array length",
          .from = Context::type,
          .to = Context::expression,
          .cost = 2,
          .first = kTypeSite,
          .last = kExpressionSite,
          .write = array_length},
    Frame{.name = "case pattern",
          .from = Context::pattern,
          .to = Context::pattern,
          .cost = 1,
          .first = nex::DepthSite::pattern,
          .last = nex::DepthSite::pattern,
          .write = case_pattern},
};

// ----- The roots -----

// What a nest starts with: an item and the context of what it holds.
enum class Root { constant, function, type_alias };

constexpr std::array kRoots{Root::constant, Root::function, Root::type_alias};

[[nodiscard]] constexpr Context root_context(Root root) noexcept {
    switch (root) {
        case Root::constant:
            return Context::expression;
        case Root::function:
            return Context::statement;
        case Root::type_alias:
            return Context::type;
    }
    std::unreachable();
}

// The site of the guard that the root leaves open, if any: the first level of a constant is its
// expression, and of a function its body block.
[[nodiscard]] constexpr std::optional<nex::DepthSite> root_site(Root root) noexcept {
    switch (root) {
        case Root::constant:
            return nex::DepthSite::expression;
        case Root::function:
            return nex::DepthSite::block;
        case Root::type_alias:
            return std::nullopt;
    }
    std::unreachable();
}

[[nodiscard]] inline Nest start_nest(Root root) {
    Nest nest;
    switch (root) {
        case Root::constant:
            put(nest, "const c = ");
            open_guard(nest, nex::DepthSite::expression);
            return nest;
        case Root::function:
            put(nest, "fn f() ");
            open_block(nest, "} ");
            return nest;
        case Root::type_alias:
            put(nest, "type T = ");
            return nest;
    }
    std::unreachable();
}

// ----- One site alone -----

// Writes the frames of `writes` in turn, each inside the one before, until the nest has the levels
// less the leaf that the context ends with.
inline void fill(Nest& nest, Context context, std::span<const Write> writes, std::size_t levels) {
    if (writes.empty()) {
        return;
    }
    std::size_t turn = 0;
    while (nest.live + terminal_cost(context) < levels) {
        // std::span has no at() in C++23: the size guard above is the cpp-style one.
        std::invoke(writes[turn % writes.size()], nest);
        ++turn;
    }
}

// The leaf of the context, and the end of every open construct. Returns the nest.
[[nodiscard]] inline Nest end_nest(Nest nest, Context context) {
    write_terminal(nest, context);
    finish(nest);
    return nest;
}

// ----- Mixed sites -----

// A pattern holds only patterns, so a walk that enters a pattern stays in it to the end. To keep
// the mixes mixed, a walk enters one only when this many levels or fewer are left.
constexpr std::size_t kPatternTail = 8;

// Everything the walk of mixed_nest may choose after the context, as long as it fits.
[[nodiscard]] inline std::vector<const Frame*>
frames_that_fit(Context context, std::size_t live, std::size_t levels, bool after_prefix) {
    std::vector<const Frame*> fits;
    for (const Frame& frame : kFrames) {
        const bool fits_the_levels = live + frame.cost + terminal_cost(frame.to) <= levels;
        const bool enters_late_enough =
            frame.to != Context::pattern || frame.from == frame.to || levels - live <= kPatternTail;
        const bool allowed_here = !(after_prefix && frame.ends_operand);
        if (frame.from == context && fits_the_levels && enters_late_enough && allowed_here) {
            fits.push_back(&frame);
        }
    }
    return fits;
}

inline void note_adjacent(Nest& nest, std::optional<nex::DepthSite>& outer, const Frame& frame) {
    if (outer.has_value() && frame.first.has_value()) {
        nest.adjacent.at((site_index(*outer) * kSiteCount) + site_index(*frame.first)) = true;
    }
    if (frame.last.has_value()) {
        outer = frame.last;
    }
}

// The root that mixed_nest writes for a seed: the first draw decides it.
[[nodiscard]] inline Root root_of(std::uint64_t seed) {
    std::mt19937_64 random{seed};
    return kRoots.at(random() % kRoots.size());
}

// A nest of the levels whose frames are chosen at random (the seed decides the root and every
// choice, the same on every platform). A frame is chosen only if the guards that it opens and the
// leaf after it still fit, so the peak is the levels exactly. At least two levels.
[[nodiscard]] inline Nest mixed_nest(std::size_t levels, std::uint64_t seed) {
    std::mt19937_64 random{seed};
    const Root root = kRoots.at(random() % kRoots.size());
    Nest nest = start_nest(root);
    Context context = root_context(root);
    std::optional<nex::DepthSite> outer = root_site(root);
    bool after_prefix = false;
    while (nest.live + terminal_cost(context) < levels) {
        const std::vector<const Frame*> fits =
            frames_that_fit(context, nest.live, levels, after_prefix);
        const Frame& chosen = *fits.at(random() % fits.size());
        chosen.write(nest);
        note_adjacent(nest, outer, chosen);
        context = chosen.to;
        after_prefix = chosen.write == prefix_operator;
    }
    write_terminal(nest, context);
    finish(nest);
    return nest;
}

}  // namespace nex_test
