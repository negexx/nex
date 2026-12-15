// The canonical dump of a syntax tree (slice 3, step 4b). See syntax_dump.hpp. The printer keeps an
// explicit stack of the nodes still to print: no function calls itself.
#include "syntax_dump.hpp"

#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <ostream>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex_test {

namespace {

using nex::DeclId;
using nex::ExprId;
using nex::PatternId;
using nex::Span;
using nex::StmtId;
using nex::SyntaxTree;
using nex::TypeId;

// A node to print: one of the five arenas.
using Work = std::variant<DeclId, TypeId, ExprId, StmtId, PatternId>;

// A node still to print, and how deep it is.
struct Frame {
    Work work;
    std::size_t depth = 0;
};

// The line of one node, and its children in source order.
struct Entry {
    std::string line;
    Span span;
    std::vector<Work> children;
};

[[nodiscard]] constexpr std::string_view kind_of(const nex::ImportDecl&) noexcept {
    return "ImportDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::TypeAlias&) noexcept {
    return "TypeAlias";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorDecl&) noexcept {
    return "ErrorDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::NamedType&) noexcept {
    return "NamedType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ArrayType&) noexcept {
    return "ArrayType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorType&) noexcept {
    return "ErrorType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Literal&) noexcept { return "Literal"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::PathExpr&) noexcept {
    return "PathExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorExpr&) noexcept {
    return "ErrorExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorStmt&) noexcept {
    return "ErrorStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorPattern&) noexcept {
    return "ErrorPattern";
}

[[nodiscard]] constexpr std::string_view literal_name(nex::LiteralKind kind) noexcept {
    switch (kind) {
        case nex::LiteralKind::integer:
            return "integer";
        case nex::LiteralKind::floating:
            return "floating";
        case nex::LiteralKind::string:
            return "string";
        case nex::LiteralKind::boolean_true:
            return "boolean_true";
        case nex::LiteralKind::boolean_false:
            return "boolean_false";
    }
    std::unreachable();
}

// The text of a span, or nothing when the span does not lie in the text (a planted tree).
[[nodiscard]] std::string_view spelling(std::string_view text, Span span) noexcept {
    if (span.begin > span.end || span.end > text.size()) {
        return {};
    }
    return text.substr(span.begin, span.end - span.begin);
}

// The printer. It writes the header, then the items, and then each node with its children, from an
// explicit stack that holds the nodes still to print in reverse source order.
class Printer {
public:
    Printer(const SyntaxTree& tree, std::string_view text) : tree_{tree}, text_{text} {}

    [[nodiscard]] std::string run() {
        out_ = std::format(
            "tree file={}:{} items={} decls={} stmts={} exprs={} types={} patterns={}\n",
            tree_.file().index, tree_.file().revision, tree_.items().size(), tree_.decl_count(),
            tree_.stmt_count(), tree_.expr_count(), tree_.type_count(), tree_.pattern_count());
        for (const DeclId item : std::views::reverse(tree_.items())) {
            stack_.push_back(Frame{.work = Work{item}, .depth = 0});
        }
        while (!stack_.empty()) {
            const Frame frame = stack_.back();
            stack_.pop_back();
            std::visit([this, &frame](const auto id) { this->print(id, frame.depth); }, frame.work);
        }
        return std::move(out_);
    }

private:
    // ----- The nodes -----

    void print(DeclId id, std::size_t depth) {
        if (!tree_.contains(id)) {
            emit_text(depth, std::format("<missing declaration #{}>", id.index));
            return;
        }
        emit(depth, entry_of("decl", id.index, tree_.decl(id)));
    }

    void print(TypeId id, std::size_t depth) {
        if (!tree_.contains(id)) {
            emit_text(depth, std::format("<missing type #{}>", id.index));
            return;
        }
        emit(depth, entry_of("type", id.index, tree_.type(id)));
    }

    void print(ExprId id, std::size_t depth) {
        if (!tree_.contains(id)) {
            emit_text(depth, std::format("<missing expr #{}>", id.index));
            return;
        }
        emit(depth, entry_of("expr", id.index, tree_.expr(id)));
    }

    void print(StmtId id, std::size_t depth) {
        if (!tree_.contains(id)) {
            emit_text(depth, std::format("<missing stmt #{}>", id.index));
            return;
        }
        emit(depth, entry_of("stmt", id.index, tree_.stmt(id)));
    }

    void print(PatternId id, std::size_t depth) {
        if (!tree_.contains(id)) {
            emit_text(depth, std::format("<missing pattern #{}>", id.index));
            return;
        }
        emit(depth, entry_of("pattern", id.index, tree_.pattern(id)));
    }

    // The line of a node: category, index, kind and span, then its fields and children.
    template <typename Node>
    [[nodiscard]] Entry entry_of(std::string_view category, std::uint32_t index,
                                 const Node& node) const {
        Entry entry{.line = {}, .span = node.span, .children = {}};
        std::visit(
            [this, &entry, &node, category, index](const auto& data) {
                entry.line = std::format("{} #{} {} {}..{}", category, index, kind_of(data),
                                         node.span.begin, node.span.end);
                this->describe(data, entry);
            },
            node.data);
        return entry;
    }

    // Writes a node's line at its depth, and queues its children one level down, so that the first
    // child is the next node printed.
    void emit(std::size_t depth, const Entry& entry) {
        emit_text(depth, entry.line);
        for (const Work child : std::views::reverse(entry.children)) {
            stack_.push_back(Frame{.work = child, .depth = depth + 1});
        }
    }

    void emit_text(std::size_t depth, std::string_view line) {
        out_.append(depth * 2U, ' ');
        out_ += line;
        out_ += '\n';
    }

    // ----- The fields of each kind -----

    void describe(const nex::ImportDecl& import, Entry& entry) const {
        entry.line += std::format(" pub={} path={}", import.pub, names_of(import.path));
        std::visit([this, &entry](const auto& tail) { this->describe_tail(tail, entry); },
                   import.tail);
    }

    void describe_tail([[maybe_unused]] const nex::ImportPlain& plain, Entry& entry) const {
        entry.line += " tail=plain";
    }

    void describe_tail(const nex::ImportAlias& alias, Entry& entry) const {
        entry.line += std::format(" tail=as {}", name_at(alias.name));
    }

    void describe_tail(const nex::ImportList& list, Entry& entry) const {
        entry.line += " tail=list" + items_of(list.items);
    }

    void describe(const nex::TypeAlias& alias, Entry& entry) const {
        entry.line += std::format(" pub={} name={}", alias.pub, name_at(alias.name));
        entry.children.emplace_back(alias.type);
    }

    void describe([[maybe_unused]] const nex::ErrorDecl& error,
                  [[maybe_unused]] Entry& entry) const {}

    void describe(const nex::NamedType& named, Entry& entry) const {
        entry.line += std::format(" path={}", names_of(named.path));
        if (!tree_.contains(named.type_args)) {
            entry.line += " args=<bad list>";
            return;
        }
        const std::span<const TypeId> arguments = tree_.list(named.type_args);
        entry.line += std::format(" args={}", arguments.size());
        for (const TypeId argument : arguments) {
            entry.children.emplace_back(argument);
        }
    }

    void describe(const nex::ArrayType& array, Entry& entry) const {
        entry.children.emplace_back(array.element);
        entry.children.emplace_back(array.length);
    }

    void describe([[maybe_unused]] const nex::ErrorType& error,
                  [[maybe_unused]] Entry& entry) const {}

    void describe(const nex::Literal& literal, Entry& entry) const {
        entry.line += std::format(" kind={} spelling={:?}", literal_name(literal.kind),
                                  spelling(text_, entry.span));
    }

    void describe(const nex::PathExpr& path, Entry& entry) const {
        entry.line += std::format(" path={}", names_of(path.path));
    }

    void describe([[maybe_unused]] const nex::ErrorExpr& error,
                  [[maybe_unused]] Entry& entry) const {}

    void describe([[maybe_unused]] const nex::ErrorStmt& error,
                  [[maybe_unused]] Entry& entry) const {}

    void describe([[maybe_unused]] const nex::ErrorPattern& error,
                  [[maybe_unused]] Entry& entry) const {}

    // ----- Names and lists, as text with their offsets -----

    // A name as its text and its offsets: T@5..6.
    [[nodiscard]] std::string name_at(Span span) const {
        return std::format("{}@{}..{}", spelling(text_, span), span.begin, span.end);
    }

    // A path: its segments in brackets, separated by commas.
    [[nodiscard]] std::string names_of(const nex::Path& path) const {
        if (!tree_.contains(path.segments)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const Span segment : tree_.list(path.segments)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(segment);
        }
        out += ']';
        return out;
    }

    // The items of an import list in brackets; an alias follows its name.
    [[nodiscard]] std::string items_of(nex::ImportItemListId handle) const {
        if (!tree_.contains(handle)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const nex::ImportItem item : tree_.list(handle)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(item.name);
            if (item.alias) {
                out += std::format(" as {}", name_at(*item.alias));
            }
        }
        out += ']';
        return out;
    }

    const SyntaxTree& tree_;
    std::string_view text_;
    std::vector<Frame> stack_;
    std::string out_;
};

// The location of a diagnostic: its span, with the text it covers, or its path.
[[nodiscard]] std::string location_of(const nex::Location& location, std::string_view text) {
    if (const auto* span = std::get_if<Span>(&location)) {
        return std::format("{}..{} {:?}", span->begin, span->end, spelling(text, *span));
    }
    return std::format("path {:?}", std::get<nex::PathOnly>(location).path);
}

}  // namespace

std::string dump(const SyntaxTree& tree, std::string_view text) {
    return Printer{tree, text}.run();
}

std::string dump_diagnostics(std::span<const nex::Diagnostic> diagnostics, std::string_view text) {
    std::string out;
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        out += std::format("{} {} {} {:?}", diagnostic.code.text(),
                           nex::to_string(diagnostic.severity),
                           location_of(diagnostic.primary, text), diagnostic.message);
        for (const nex::RelatedLocation& related : diagnostic.related) {
            out += std::format(" related={}..{} {:?}", related.span.begin, related.span.end,
                               related.message);
        }
        if (diagnostic.help.has_value()) {
            out += std::format(" help={:?}", *diagnostic.help);
        }
        out += '\n';
    }
    return out;
}

int dump_file(const std::filesystem::path& file, std::ostream& out, std::ostream& err) {
    std::ifstream input{file, std::ios::binary};
    if (!input.is_open()) {
        std::println(err, "cannot read {}", file.string());
        return 1;
    }
    std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    nex::SourceMap map;
    const std::expected<nex::FileId, nex::SourceError> id = map.add(file.string(), std::move(text));
    if (!id) {
        std::println(err, "cannot read {}: the file is too large", file.string());
        return 1;
    }
    const std::expected<nex::ParseResult, nex::SourceError> parsed = nex::parse(map, *id);
    if (!parsed) {
        std::println(err, "cannot read {}", file.string());
        return 1;
    }
    std::print(out, "{}", dump(parsed->tree, map.text(*id).value()));
    return 0;
}

}  // namespace nex_test
