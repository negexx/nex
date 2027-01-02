#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace {

[[nodiscard]] constexpr std::string_view access_word(Access access) noexcept {
    using enum Access;
    switch (access) {
        case copy:
            return "copy";
        case move:
            return "move";
        case transfer_open:
            return "transfer?";
        case borrow_read:
            return "borrow read";
        case borrow_edit:
            return "borrow edit";
        case view_read:
            return "view read";
        case view_edit:
            return "view edit";
        case access_open:
            return "access?";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view operator_word(BinaryOp op) noexcept {
    using enum BinaryOp;
    switch (op) {
        case multiply:
            return "mul";
        case divide:
            return "div";
        case remainder:
            return "rem";
        case add:
            return "add";
        case subtract:
            return "sub";
        case equal:
            return "eq";
        case not_equal:
            return "ne";
        case less:
            return "lt";
        case less_equal:
            return "le";
        case greater:
            return "gt";
        case greater_equal:
            return "ge";
        case logical_and:
            return "and";
        case logical_or:
            return "or";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view relation_sign(Relation relation) noexcept {
    using enum Relation;
    switch (relation) {
        case equal:
            return "==";
        case not_equal:
            return "!=";
        case less:
            return "<";
        case less_equal:
            return "<=";
        case greater:
            return ">";
        case greater_equal:
            return ">=";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view mode_word(AccessMode mode) noexcept {
    using enum AccessMode;
    switch (mode) {
        case implicit_read:
            return "";
        case read:
            return "read ";
        case edit:
            return "edit ";
        case take:
            return "take ";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view dependency_word(DependencyKind kind) noexcept {
    using enum DependencyKind;
    switch (kind) {
        case function:
            return "fn";
        case field_default:
            return "default";
        case constant:
            return "const";
    }
    std::unreachable();
}

[[nodiscard]] std::string temp_name(TempId temp) { return std::format("%{}", temp.index + 1); }

// Each part, separated by ", ".
void append_listed(std::string& out, std::size_t at, std::string_view part) {
    if (at != 0) {
        out += ", ";
    }
    out += part;
}

// Source text on one line: a run of blanks with a line break in it is one space. A string literal
// holds no line break, so it stays as written.
[[nodiscard]] std::string on_one_line(std::string_view text) {
    constexpr std::string_view kBlanks = " \t\r\n";
    std::string out;
    while (!text.empty()) {
        const std::size_t word = std::min(text.find_first_of(kBlanks), text.size());
        out += text.substr(0, word);
        text.remove_prefix(word);
        const std::size_t length = std::min(text.find_first_not_of(kBlanks), text.size());
        const std::string_view run = text.substr(0, length);
        out += run.find_first_of("\r\n") == std::string_view::npos ? run : std::string_view{" "};
        text.remove_prefix(length);
    }
    return out;
}

// The text of one graph. The names of its locals and blocks are found first, as an instruction may
// name a later one.
class Printer {
public:
    Printer(const Graph& graph, const SourceMap& map, const names::Resolution& resolution,
            const TypeTable& types, PrintOptions options)
        : graph_{graph}, map_{map}, resolution_{resolution}, types_{types}, options_{options} {
        name_locals();
        name_blocks();
    }

    // The line that the graph begins with.
    [[nodiscard]] std::string title() const { return heading() + location(graph_.get().span); }

    // What a block is printed by.
    [[nodiscard]] std::string_view label(BlockId block) const { return blocks_[block.index]; }

    [[nodiscard]] std::string text() const {
        const Graph& graph = graph_.get();
        std::string out = title() + "\n";
        for (std::size_t at = 0; at < graph.locals.size(); ++at) {
            const Local& local = graph.locals[at];
            const bool is_parameter =
                local.kind == LocalKind::parameter || local.kind == LocalKind::self;
            out += std::format("  {} {}{}: {}{}\n", is_parameter ? "param" : "local",
                               local.mode ? mode_word(*local.mode) : "", locals_[at],
                               type_name(local.type), location(local.span));
        }
        const std::vector<bool> reached = reachable(graph);
        for (const bool chain : {false, true}) {
            for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
                if (graph.blocks[at].chain == chain) {
                    append_block(out, BlockId{.index = at}, reached[at]);
                }
            }
        }
        if (options_.work) {
            append_work(out);
        }
        return out;
    }

private:
    // A name that the graph has again gets #2, #3 and so on. Join, counter and scrutinee locals
    // have no name of their own and are $1, $2.
    void name_locals() {
        std::map<std::string_view, std::uint32_t> seen;
        std::uint32_t hidden = 0;
        for (const Local& local : graph_.get().locals) {
            if (local.kind == LocalKind::result) {
                locals_.emplace_back("$ret");
            } else if (local.kind == LocalKind::join || local.kind == LocalKind::counter ||
                       local.kind == LocalKind::scrutinee) {
                locals_.push_back(std::format("${}", ++hidden));
            } else if (const std::uint32_t count = ++seen[local.name]; count > 1) {
                locals_.push_back(std::format("{}#{}", local.name, count));
            } else {
                locals_.emplace_back(local.name);
            }
        }
    }

    // Body blocks count from 0 and chain blocks from 1.
    void name_blocks() {
        std::uint32_t body = 0;
        std::uint32_t chain = 0;
        for (const Block& block : graph_.get().blocks) {
            blocks_.push_back(block.chain ? std::format("c{}", ++chain)
                                          : std::format("b{}", body++));
        }
    }

    [[nodiscard]] std::string heading() const {
        const Graph& graph = graph_.get();
        using enum GraphKind;
        switch (graph.kind) {
            case function:
                return std::format("fn {}", qualified(graph.symbol));
            case test:
                return std::format("test {}", graph.name);
            case field_default:
                return std::format("default {}", qualified(graph.symbol));
            case drop_block:
                return std::format("drop {}", qualified(graph.symbol));
        }
        std::unreachable();
    }

    // The module, the type for a member, and the name, with dots between them; "?" for none.
    [[nodiscard]] std::string qualified(std::optional<names::SymbolId> id) const {
        if (!id) {
            return "?";
        }
        const names::Symbol& named = names::symbol(resolution_.get(), *id);
        std::string out;
        if (named.module) {
            out += resolution_.get().modules[named.module->index].path;
            out += '.';
        }
        if (named.parent) {
            out += names::symbol(resolution_.get(), *named.parent).name;
            out += '.';
        }
        out += named.name;
        return out;
    }

    // " @line:column", with the path where the file is not that of the graph.
    [[nodiscard]] std::string location(Span span) const {
        if (!options_.spans) {
            return {};
        }
        const SourceMap& map = map_.get();
        const LineColumn at = map.locate(span.file, span.begin).value_or(LineColumn{});
        if (span.file == graph_.get().span.file) {
            return std::format(" @{}:{}", at.line, at.column);
        }
        return std::format(" @{}:{}:{}", map.path(span.file).value_or(std::string_view{}), at.line,
                           at.column);
    }

    [[nodiscard]] std::string type_name(TypeRef type) const {
        const TypeTable& types = types_.get();
        if (is_open_type(types, type)) {
            return "?";
        }
        return types.spell(type, resolution_.get());
    }

    // "%n: T = ", the start of an instruction that defines a temporary.
    [[nodiscard]] std::string defines(TempId temp) const {
        return std::format("{}: {} = ", temp_name(temp),
                           type_name(graph_.get().temps[temp.index].type));
    }

    [[nodiscard]] std::string item_name(const Item& item) const {
        if (const auto* local = std::get_if<LocalId>(&item)) {
            return locals_[local->index];
        }
        return temp_name(std::get<TempId>(item));
    }

    // A built-in case has one payload, so only that of a user case or of an open one is numbered.
    // Without a symbol, a case is taken for a built-in one by its name.
    [[nodiscard]] bool is_numbered(const Projection& payload) const {
        if (payload.symbol) {
            return names::symbol(resolution_.get(), *payload.symbol).module.has_value();
        }
        return payload.name != "some" && payload.name != "ok" && payload.name != "err";
    }

    [[nodiscard]] std::string place_name(const Place& place) const {
        std::string out = item_name(place.root);
        for (const Projection& step : place.projections) {
            using enum ProjectionKind;
            switch (step.kind) {
                case field:
                    out += std::format(".{}", step.name);
                    break;
                case open_field:
                    out += std::format(".{}?", step.name);
                    break;
                case element:
                    out += std::format("[{}]", step.index ? temp_name(*step.index) : "?");
                    break;
                case payload:
                    out += std::format(".{}", step.name);
                    if (is_numbered(step)) {
                        out += std::format(".{}", step.position);
                    }
                    break;
            }
        }
        return out;
    }

    [[nodiscard]] std::string spelled(const Read& read) const {
        return std::format("{}{} {}", defines(read.result), access_word(read.access),
                           place_name(read.place));
    }

    [[nodiscard]] std::string spelled(const Const& made) const {
        std::string value;
        if (const auto* literal = std::get_if<Span>(&made.value)) {
            const std::string_view text =
                map_.get().text(literal->file).value_or(std::string_view{});
            value = on_one_line(text.substr(literal->begin, literal->end - literal->begin));
        } else if (const auto* id = std::get_if<names::SymbolId>(&made.value)) {
            // A local const is a local of its body, and no member of the module.
            const names::Symbol& named = names::symbol(resolution_.get(), *id);
            value = named.kind == names::SymbolKind::constant ? qualified(*id) : named.name;
        } else if (const auto* truth = std::get_if<bool>(&made.value)) {
            value = std::format("{}", *truth);
        } else {
            value = std::format("{}", std::get<std::uint64_t>(made.value));
        }
        return std::format("{}const {}", defines(made.result), value);
    }

    [[nodiscard]] std::string spelled(const Static& made) const {
        return std::format("{}static [{}]", defines(made.result), made.elements);
    }

    [[nodiscard]] std::string spelled(const UnaryInstr& unary) const {
        return std::format("{}{} {}", defines(unary.result),
                           unary.op == UnaryOp::negate ? "neg" : "not", temp_name(unary.operand));
    }

    [[nodiscard]] std::string spelled(const BinaryInstr& binary) const {
        return std::format("{}{} {}, {}", defines(binary.result), operator_word(binary.op),
                           temp_name(binary.lhs), temp_name(binary.rhs));
    }

    [[nodiscard]] std::string spelled(const Convert& convert) const {
        return std::format("{}convert {}", defines(convert.result), temp_name(convert.operand));
    }

    [[nodiscard]] std::string spelled(const Len& len) const {
        return std::format("{}len {}", defines(len.result), temp_name(len.base));
    }

    [[nodiscard]] static std::string spelled(const CheckIndex& check) {
        return std::format("check-index {}, {}", temp_name(check.index), temp_name(check.length));
    }

    [[nodiscard]] static std::string spelled(const CheckRange& check) {
        return std::format("check-range {}, {}, {}", temp_name(check.lower), temp_name(check.upper),
                           temp_name(check.length));
    }

    [[nodiscard]] std::string spelled(const Subview& view) const {
        return std::format("{}subview {}[{}..{}]", defines(view.result), temp_name(view.base),
                           temp_name(view.lower), temp_name(view.upper));
    }

    [[nodiscard]] std::string spelled(const CallInstr& call) const {
        std::string out = call.result ? defines(*call.result) : std::string{};
        const Callee& callee = graph_.get().callees[call.callee.index];
        using enum CalleeKind;
        switch (callee.kind) {
            case function:
            case method:
                out += std::format("call {}", qualified(callee.symbol));
                break;
            case builtin_function:
                out += std::format("call {}", callee.name);
                break;
            case builtin_member:
                out += std::format("call {}.{}", callee.owner, callee.name);
                break;
            case open:
                out += std::format("call? {}", callee.name);
                break;
        }
        out += '(';
        for (std::size_t at = 0; at < call.arguments.size(); ++at) {
            const Argument& argument = call.arguments[at];
            append_listed(out, at,
                          std::format("{}{}", argument.mode == ArgumentMode::take ? "take " : "",
                                      temp_name(argument.value)));
        }
        out += ')';
        return out;
    }

    // The parts of an aggregate, between the marks of its kind.
    [[nodiscard]] static std::string parts_of(const Aggregate& made) {
        std::string out;
        for (std::size_t at = 0; at < made.parts.size(); ++at) {
            const Part& part = made.parts[at];
            const std::string value = temp_name(part.value);
            if (made.kind == AggregateKind::structure) {
                append_listed(out, at, std::format("{}: {}", part.name, value));
            } else {
                append_listed(out, at, std::format("{}{}", part.spread ? ".." : "", value));
            }
        }
        return out;
    }

    // A built-in case is named by its name alone.
    [[nodiscard]] std::string case_name(const Aggregate& made) const {
        if (!made.symbol) {
            return std::format(".{}", graph_.get().open_names[made.open_name]);
        }
        const names::Symbol& named = names::symbol(resolution_.get(), *made.symbol);
        return named.module ? qualified(made.symbol) : std::format(".{}", named.name);
    }

    [[nodiscard]] std::string spelled(const Aggregate& made) const {
        const std::string parts = parts_of(made);
        // A case with no payload has no parentheses.
        const std::string payload = parts.empty() ? std::string{} : std::format("({})", parts);
        std::string out = std::format("{}aggregate ", defines(made.result));
        using enum AggregateKind;
        switch (made.kind) {
            case structure:
                out += qualified(made.symbol);
                out += parts.empty() ? std::string{" {}"} : std::format(" {{ {} }}", parts);
                break;
            case array:
                out += std::format("[{}]", parts);
                break;
            case enum_case:
                out += case_name(made);
                out += payload;
                break;
            case open_case:
                out += std::format("case? .{}{}", graph_.get().open_names[made.open_name], payload);
                break;
        }
        return out;
    }

    [[nodiscard]] std::string spelled(const DefaultValue& made) const {
        return std::format("{}default {}", defines(made.result), qualified(made.field));
    }

    [[nodiscard]] std::string spelled(const OpenValue& made) const {
        return std::format("{}value? {}", defines(made.result), on_one_line(made.name));
    }

    [[nodiscard]] std::string spelled(const Init& init) const {
        std::string value = init.value ? temp_name(*init.value) : std::string{};
        if (init.wrap != Wrap::none) {
            const std::string_view wrap = init.wrap == Wrap::ok ? ".ok" : ".err";
            value = init.value ? std::format("{}({})", wrap, value) : std::string{wrap};
        }
        return std::format("init {} = {}", locals_[init.local.index], value);
    }

    [[nodiscard]] std::string spelled(const Store& store) const {
        return std::format("store {} = {}", place_name(store.place), temp_name(store.value));
    }

    [[nodiscard]] std::string spelled(const Unpack& unpack) const {
        std::string out = std::format("unpack {}", locals_[unpack.source.index]);
        for (std::size_t at = 0; at < unpack.parts.size(); ++at) {
            const Unpacked& part = unpack.parts[at];
            const std::string taken = place_name({.root = unpack.source, .projections = part.path});
            out += at == 0 ? ": " : ", ";
            out += part.binding ? std::format("{} = {}", locals_[part.binding->index], taken)
                                : std::format("clean {}", taken);
        }
        return out;
    }

    [[nodiscard]] static std::string spelled(const FailTest& fail) {
        return std::format("fail-test {}", temp_name(fail.error));
    }

    [[nodiscard]] std::string spelled(const Begin& begin) const {
        return std::format("begin {}", item_name(begin.item));
    }

    [[nodiscard]] std::string spelled(const EndScope& end) const {
        return std::format("end-scope {}", item_name(end.item));
    }

    // " [a < b]", what the edge implies, or nothing.
    [[nodiscard]] std::string fact_text(BlockId block, Edge edge) const {
        const std::optional<Fact> fact = fact_of(graph_.get(), types_.get(), block, edge);
        if (!fact) {
            return {};
        }
        return std::format(" [{} {} {}]", temp_name(fact->left), relation_sign(fact->relation),
                           temp_name(fact->right));
    }

    [[nodiscard]] std::string terminator_text(BlockId block) const {
        const Terminator& end = graph_.get().blocks[block.index].terminator;
        if (const auto* jump = std::get_if<Jump>(&end)) {
            return std::format("jump {}", blocks_[jump->target.index]);
        }
        if (const auto* branch = std::get_if<Branch>(&end)) {
            return std::format("branch {} -> {}{}, {}{}", temp_name(branch->condition),
                               blocks_[branch->on_true.index], fact_text(block, Edge::on_true),
                               blocks_[branch->on_false.index], fact_text(block, Edge::on_false));
        }
        if (const auto* test = std::get_if<CaseTest>(&end)) {
            const CaseSubject& asked = graph_.get().case_subjects[test->subject];
            return std::format("case {} .{} -> {}, {}", place_name(asked.place), asked.name,
                               blocks_[test->on_match.index], blocks_[test->on_other.index]);
        }
        if (std::holds_alternative<ReturnTerminator>(end)) {
            return "return";
        }
        return std::holds_alternative<Unreachable>(end) ? "unreachable" : "<none>";
    }

    void append_block(std::string& out, BlockId id, bool reached) const {
        const Block& block = graph_.get().blocks[id.index];
        out += std::format("{}:{}\n", blocks_[id.index], reached ? "" : " (unreached)");
        for (const Instruction& instruction : block.instructions) {
            // A default capture: some overloads are static and use no member.
            const std::string text =
                std::visit([&](const auto& data) { return spelled(data); }, instruction.data);
            out += std::format("  {}{}\n", text, location(instruction.span));
        }
        // A terminator that is not there yet has no span.
        const bool ends = !std::holds_alternative<std::monostate>(block.terminator);
        out += std::format("  {}{}\n", terminator_text(id),
                           ends ? location(block.terminator_span) : std::string{});
    }

    void append_work(std::string& out) const {
        const WorkCounts& work = graph_.get().work;
        out += std::format("work: nodes {}, blocks {}, instructions {}, temporaries {}\nuses: ",
                           work.nodes, work.blocks, work.instructions, work.temporaries);
        const std::vector<Dependency>& uses = graph_.get().dependencies;
        for (std::size_t at = 0; at < uses.size(); ++at) {
            append_listed(
                out, at,
                std::format("{} {}", dependency_word(uses[at].kind), qualified(uses[at].symbol)));
        }
        out += uses.empty() ? "none\n" : "\n";
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const SourceMap> map_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const TypeTable> types_;
    PrintOptions options_;
    std::vector<std::string> locals_;  // by LocalId
    std::vector<std::string> blocks_;  // by BlockId
};

}  // namespace

std::string print(const Graph& graph, const SourceMap& map, const names::Resolution& resolution,
                  const TypeTable& types, PrintOptions options) {
    return Printer{graph, map, resolution, types, options}.text();
}

std::string print(const GraphSet& graphs, const SourceMap& map, const names::Resolution& resolution,
                  const TypeTable& types, PrintOptions options) {
    std::string out;
    for (const Graph& graph : graphs.graphs) {
        if (!out.empty()) {
            out += '\n';
        }
        out += print(graph, map, resolution, types, options);
    }
    return out;
}

std::optional<std::string> fault_of(const Graph& graph, const SourceMap& map,
                                    const names::Resolution& resolution, const TypeTable& types) {
    const std::vector<Problem> problems = verify(graph, types, VerifyMode::resolved);
    if (problems.empty()) {
        return std::nullopt;
    }
    const Printer printer{graph, map, resolution, types, {}};
    const Problem& first = problems.front();
    const std::string where =
        first.block ? std::format(" in {}", printer.label(*first.block)) : std::string{};
    return std::format("{}: rule {}{}: {}", printer.title(), std::to_underlying(first.rule), where,
                       first.message);
}

std::expected<std::string, std::string> emit_cfg(const GraphSet& graphs, const SourceMap& map,
                                                 const names::Resolution& resolution,
                                                 const TypeTable& types) {
    for (const Graph& graph : graphs.graphs) {
        if (std::optional<std::string> fault = fault_of(graph, map, resolution, types)) {
            return std::unexpected(std::move(*fault));
        }
    }
    return print(graphs, map, resolution, types);
}

}  // namespace nex::analysis::flow
