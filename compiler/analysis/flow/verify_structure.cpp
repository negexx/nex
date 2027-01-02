#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/verify.hpp"
#include "frontend/syntax.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// Rule 1: there is an entry, each block has a terminator, each ID points into its table and each
// element of a place has an index, and the origin of a result is an argument.
class Structure {
public:
    Structure(const Graph& graph, const TypeTable& types, Findings& findings)
        : graph_{graph}, types_{types}, findings_{findings} {}

    void check(const Names& names) {
        check_tables();
        if (graph_.get().blocks.empty()) {
            findings_.get().add(Rule::structure, "the graph has no entry block");
        }
        for (std::uint32_t at = 0; at < graph_.get().blocks.size(); ++at) {
            check_block(BlockId{.index = at}, names);
        }
    }

private:
    void check_tables() {
        const Graph& graph = graph_.get();
        for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
            check_type(graph.locals[at].type);
            check_lent(LocalId{.index = at});
        }
        for (const Temp& temp : graph.temps) {
            check_type(temp.type);
        }
        for (const LocalId local : graph.parameters) {
            check_own(local);
        }
        if (graph.result) {
            check_own(*graph.result);
        }
    }

    // A parameter or the result, which the graph names and no block.
    void check_own(LocalId local) {
        if (local.index >= graph_.get().locals.size()) {
            findings_.get().add(Rule::structure,
                                std::format("{} is not a local", local_text(local)));
        }
    }

    // What a lent binding allows is its mode, which no other mode than these can say. A payload
    // that is Copy is copied: a loan of it would lend the scrutinee for what the copy views.
    void check_lent(LocalId id) {
        const Local& local = graph_.get().locals[id.index];
        if (local.kind != LocalKind::lent) {
            return;
        }
        if (local.type.index < types_.get().size() && is_copy(local.type)) {
            findings_.get().add(Rule::structure,
                                std::format("{} is lent what is Copy", local_text(id)));
        }
        if (local.mode != AccessMode::read && local.mode != AccessMode::edit) {
            findings_.get().add(
                Rule::structure,
                std::format("{} is lent neither to read nor to edit", local_text(id)));
        }
    }

    // Whether its kinds alone say that the type is Copy. Those of an enum and of a generic
    // parameter do not.
    [[nodiscard]] bool is_copy(TypeRef type) const {
        std::vector<TypeRef> waiting{type};
        while (!waiting.empty()) {
            const TypeRef at = waiting.back();
            waiting.pop_back();
            switch (types_.get().get(at).kind) {
                case TypeKind::option:
                case TypeKind::result:
                    for (std::size_t part = 0; part < types_.get().arity(at); ++part) {
                        waiting.push_back(types_.get().argument(at, part));
                    }
                    break;
                case TypeKind::error:
                case TypeKind::handed_off:
                case TypeKind::string:
                case TypeKind::view_mut:
                case TypeKind::vec:
                case TypeKind::array:
                case TypeKind::file:
                case TypeKind::structure:
                case TypeKind::enumeration:
                case TypeKind::generic_param:
                    return false;
                default:
                    break;  // the scalars, the shared views, the error types and the allocator
            }
        }
        return true;
    }

    void check_type(TypeRef type) {
        if (type.index >= types_.get().size()) {
            findings_.get().add(Rule::structure,
                                std::format("type {} is not in the table", type.index));
        }
    }

    void check_block(BlockId id, const Names& names) {
        const Block& block = graph_.get().blocks[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const Position where{.block = id, .at = at + 1};
            std::visit([this, where](const auto& data) { this->check_data(data, where); },
                       block.instructions[at].data);
            check_named(names[names.first(id.index) + at], where);
        }
        const Position last{.block = id, .at = block.instructions.size() + 1};
        if (std::holds_alternative<std::monostate>(block.terminator)) {
            findings_.get().add(Rule::structure, last, "the block has no terminator");
        }
        check_named(names[names.first(id.index) + block.instructions.size()], last);
        if (const auto* test = std::get_if<CaseTest>(&block.terminator)) {
            if (test->subject >= graph_.get().case_subjects.size()) {
                findings_.get().add(Rule::structure, last,
                                    std::format("there is no case subject {}", test->subject));
            } else {
                check_place(graph_.get().case_subjects[test->subject].place, last);
            }
        }
        for (const BlockId target : targets(block.terminator)) {
            if (target.index >= graph_.get().blocks.size()) {
                findings_.get().add(Rule::structure, last,
                                    std::format("there is no block {}", target.index));
            }
        }
    }

    // Each check_data checks what only its kind names; check_named does the rest. Every kind has
    // one, so that a new kind does not compile until it is answered for.
    void check_data(const Read& read, Position where) { check_place(read.place, where); }

    static void check_data(const Const& /*made*/, Position /*where*/) {}

    static void check_data(const Static& /*made*/, Position /*where*/) {}

    static void check_data(const UnaryInstr& /*unary*/, Position /*where*/) {}

    static void check_data(const BinaryInstr& /*binary*/, Position /*where*/) {}

    static void check_data(const Convert& /*convert*/, Position /*where*/) {}

    static void check_data(const Len& /*len*/, Position /*where*/) {}

    static void check_data(const CheckIndex& /*check*/, Position /*where*/) {}

    static void check_data(const CheckRange& /*check*/, Position /*where*/) {}

    static void check_data(const Subview& /*view*/, Position /*where*/) {}

    void check_data(const CallInstr& call, Position where) {
        if (call.origin && *call.origin >= call.arguments.size()) {
            findings_.get().add(Rule::structure, where, "the origin is not an argument");
        }
        if (call.callee.index >= graph_.get().callees.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("there is no callee {}", call.callee.index));
        }
    }

    void check_data(const Aggregate& made, Position where) {
        if (made.kind == AggregateKind::open_case &&
            made.open_name >= graph_.get().open_names.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("there is no open name {}", made.open_name));
        }
    }

    static void check_data(const DefaultValue& /*made*/, Position /*where*/) {}

    static void check_data(const OpenValue& /*made*/, Position /*where*/) {}

    // The slot of a lent binding is a reference, so what it is given is a loan.
    void check_data(const Init& init, Position where) {
        if (kind_of(init.local) != LocalKind::lent) {
            return;
        }
        const std::vector<Temp>& temps = graph_.get().temps;
        const bool loan = init.value && init.wrap == Wrap::none &&
                          (init.value->index >= temps.size() ||  // which check_named reports
                           temps[init.value->index].kind == TempKind::loan);
        if (!loan) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is given no loan", local_text(init.local)));
        } else if (!lends_payload(init, where)) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is not given the loan of a payload, in its mode, "
                                            "right after that is made",
                                            local_text(init.local)));
        }
    }

    // Whether the instruction before it borrows a payload of what is matched, in the mode of the
    // binding, for it. Nothing stands between the two, which the loans of sibling bindings rely on.
    [[nodiscard]] bool lends_payload(const Init& init, Position where) const {
        const std::vector<Instruction>& all = graph_.get().blocks[where.block.index].instructions;
        const std::size_t at = where.at - 1;  // a position counts from 1
        const auto* read = at > 0 ? std::get_if<Read>(&all[at - 1].data) : nullptr;
        const Access access = graph_.get().locals[init.local.index].mode == AccessMode::edit
                                  ? Access::borrow_edit
                                  : Access::borrow_read;
        return read != nullptr && read->result == init.value && read->access == access &&
               std::holds_alternative<TempId>(read->place.root) &&
               !read->place.projections.empty() &&
               std::ranges::all_of(read->place.projections, [](const Projection& step) {
                   return step.kind == ProjectionKind::payload;
               });
    }

    void check_data(const Store& store, Position where) { check_place(store.place, where); }

    void check_data(const Unpack& unpack, Position where) {
        const std::optional<LocalKind> source = kind_of(unpack.source);
        if (source && *source != LocalKind::scrutinee && *source != LocalKind::join) {
            findings_.get().add(
                Rule::structure, where,
                std::format("{} is not a scrutinee or a join", local_text(unpack.source)));
        }
        check_bindings(unpack, where);
        check_parts(unpack, where);
    }

    static void check_data(const FailTest& /*test*/, Position /*where*/) {}

    void check_data(const Begin& begin, Position where) { check_item(begin.item, where); }

    void check_data(const EndScope& end, Position where) { check_item(end.item, where); }

    // None for a local that is not there, which check_named reports.
    [[nodiscard]] std::optional<LocalKind> kind_of(LocalId local) const {
        if (local.index >= graph_.get().locals.size()) {
            return std::nullopt;
        }
        return graph_.get().locals[local.index].kind;
    }

    void check_bindings(const Unpack& unpack, Position where) {
        std::vector<std::uint32_t> bound;
        bound.reserve(unpack.parts.size());
        for (const Unpacked& part : unpack.parts) {
            if (!part.binding) {
                continue;
            }
            bound.push_back(part.binding->index);
            const std::optional<LocalKind> kind = kind_of(*part.binding);
            if (kind && *kind != LocalKind::binding) {
                findings_.get().add(Rule::structure, where,
                                    std::format("{} is not a binding", local_text(*part.binding)));
            }
        }
        std::ranges::sort(bound);
        if (const auto twice = std::ranges::adjacent_find(bound); twice != bound.end()) {
            findings_.get().add(
                Rule::structure, where,
                std::format("{} is bound twice", local_text(LocalId{.index = *twice})));
        }
    }

    // The parts of an Unpack are payloads, and none is another or lies in another.
    void check_parts(const Unpack& unpack, Position where) {
        std::vector<std::span<const Projection>> ways;
        ways.reserve(unpack.parts.size());
        for (const Unpacked& part : unpack.parts) {
            if (std::ranges::any_of(part.path, [](const Projection& step) {
                    return step.kind != ProjectionKind::payload;
                })) {
                findings_.get().add(Rule::structure, where, "a part of an unpack is not a payload");
                return;
            }
            ways.emplace_back(part.path);
        }
        // Sorted, a way that begins another stands right before one that it begins.
        constexpr auto kKey = [](const Projection& step) {
            return std::pair{step.name, step.position};
        };
        std::ranges::sort(ways, [kKey](auto left, auto right) {
            return std::ranges::lexicographical_compare(left, right, {}, kKey, kKey);
        });
        const auto begins = [kKey](auto first, auto second) {
            return first.size() <= second.size() &&
                   std::ranges::equal(first, second.first(first.size()), {}, kKey, kKey);
        };
        if (std::ranges::adjacent_find(ways, begins) != ways.end()) {
            findings_.get().add(Rule::structure, where, "an unpack takes a part twice");
        }
    }

    // An element step names the temporary that holds its index.
    void check_place(const Place& place, Position where) {
        if (std::ranges::any_of(place.projections, [](const Projection& step) {
                return step.kind == ProjectionKind::element && !step.index;
            })) {
            findings_.get().add(Rule::structure, where, "an element has no index");
        }
    }

    void check_named(const Named& named, Position where) {
        if (named.defined) {
            check_temp(*named.defined, where);
        }
        for (const TempId temp : named.read) {
            check_temp(temp, where);
        }
        for (const LocalId local : named.locals) {
            check_local(local, where);
        }
    }

    void check_item(const Item& item, Position where) {
        if (const auto* local = std::get_if<LocalId>(&item)) {
            check_local(*local, where);
        } else {
            check_temp(std::get<TempId>(item), where);
        }
    }

    void check_temp(TempId temp, Position where) {
        if (temp.index >= graph_.get().temps.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is not a temporary", temp_text(temp)));
        }
    }

    void check_local(LocalId local, Position where) {
        if (local.index >= graph_.get().locals.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is not a local", local_text(local)));
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<Findings> findings_;
};

}  // namespace

void check_structure(const Graph& graph, const TypeTable& types, const Names& names,
                     Findings& findings) {
    Structure{graph, types, findings}.check(names);
}

namespace {

[[nodiscard]] constexpr bool covers_nothing(Span span) noexcept { return span.end <= span.begin; }

void check_block_spans(const Block& block, BlockId id, Findings& findings) {
    if (covers_nothing(block.span)) {
        findings.add(Rule::spans, {.block = id}, "the block has an empty span");
    }
    for (std::size_t at = 0; at < block.instructions.size(); ++at) {
        if (covers_nothing(block.instructions[at].span)) {
            findings.add(Rule::spans, {.block = id, .at = at + 1},
                         "the instruction has an empty span");
        }
    }
    if (covers_nothing(block.terminator_span)) {
        findings.add(Rule::spans, {.block = id, .at = block.instructions.size() + 1},
                     "the terminator has an empty span");
    }
}

}  // namespace

// Rule 5: each node has a span that covers something.
void check_spans(const Graph& graph, Findings& findings) {
    for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
        if (covers_nothing(graph.locals[at].span)) {
            findings.add(Rule::spans,
                         std::format("{} has an empty span", local_text(LocalId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
        if (covers_nothing(graph.temps[at].span)) {
            findings.add(Rule::spans,
                         std::format("{} has an empty span", temp_text(TempId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
        check_block_spans(graph.blocks[at], BlockId{.index = at}, findings);
    }
}

namespace {

[[nodiscard]] bool has_open_field(const Place& place) {
    return std::ranges::contains(place.projections, ProjectionKind::open_field, &Projection::kind);
}

// The mark that an instruction carries, if any. Every kind has its own mark_of, so that a new kind
// does not compile until it is answered for.
using Mark = std::optional<std::string_view>;

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Read& read) {
    if (read.access == Access::transfer_open || read.access == Access::access_open) {
        return "an access is open";
    }
    if (has_open_field(read.place)) {
        return "a field is open";
    }
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Const& /*made*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Static& /*made*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const UnaryInstr& /*unary*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const BinaryInstr& /*binary*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Convert& /*convert*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Len& /*len*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const CheckIndex& /*check*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const CheckRange& /*check*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Subview& /*view*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& graph, const CallInstr& call) {
    if (graph.callees[call.callee.index].kind == CalleeKind::open ||
        std::ranges::contains(call.arguments, ArgumentMode::open, &Argument::mode)) {
        return "a call is open";
    }
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Aggregate& made) {
    if (made.kind == AggregateKind::open_case) {
        return "a case is open";
    }
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const DefaultValue& /*made*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const OpenValue& /*made*/) {
    return "a value is open";
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Init& /*init*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Store& store) {
    if (has_open_field(store.place)) {
        return "a field is open";
    }
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Unpack& /*unpack*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const FailTest& /*test*/) {
    return std::nullopt;
}

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const Begin& /*begin*/) { return std::nullopt; }

[[nodiscard]] Mark mark_of(const Graph& /*graph*/, const EndScope& /*end*/) { return std::nullopt; }

[[nodiscard]] Mark open_mark(const Graph& graph, const InstructionData& data) {
    return std::visit([&graph](const auto& kind) { return mark_of(graph, kind); }, data);
}

void check_open_types(const Graph& graph, const TypeTable& types, Findings& findings) {
    for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
        if (is_open_type(types, graph.locals[at].type)) {
            findings.add(Rule::resolved,
                         std::format("the type of {} is open", local_text(LocalId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
        if (is_open_type(types, graph.temps[at].type)) {
            findings.add(Rule::resolved,
                         std::format("the type of {} is open", temp_text(TempId{.index = at})));
        }
    }
}

}  // namespace

// Rule 6: no mark is left.
void check_resolved(const Graph& graph, const TypeTable& types, Findings& findings) {
    check_open_types(graph, types, findings);
    for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
        const Block& block = graph.blocks[at];
        const BlockId id{.index = at};
        for (std::size_t i = 0; i < block.instructions.size(); ++i) {
            if (const auto mark = open_mark(graph, block.instructions[i].data)) {
                findings.add(Rule::resolved, {.block = id, .at = i + 1}, std::string{*mark});
            }
        }
        const auto* test = std::get_if<CaseTest>(&block.terminator);
        if (test != nullptr && has_open_field(graph.case_subjects[test->subject].place)) {
            findings.add(Rule::resolved, {.block = id, .at = block.instructions.size() + 1},
                         "a field is open");
        }
    }
}

}  // namespace nex::analysis::flow::detail
