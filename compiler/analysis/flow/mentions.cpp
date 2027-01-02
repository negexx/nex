// What each instruction and terminator mentions (see mentions.hpp).
#include "analysis/flow/mentions.hpp"

#include "analysis/flow/graph.hpp"

#include <optional>
#include <ranges>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

void add_place(Mentions& mentions, const Place& place) {
    if (const auto* temp = std::get_if<TempId>(&place.root)) {
        mentions.read.push_back(*temp);
    } else {
        mentions.locals.push_back(std::get<LocalId>(place.root));
    }
    for (const Projection& step : place.projections) {
        if (step.index) {
            mentions.read.push_back(*step.index);
        }
    }
}

// Each name_in adds to mentions that are empty.
void name_in(const Read& read, Mentions& mentions) {
    mentions.defined = read.result;
    add_place(mentions, read.place);
}

void name_in(const Const& made, Mentions& mentions) { mentions.defined = made.result; }

void name_in(const Static& made, Mentions& mentions) { mentions.defined = made.result; }

void name_in(const DefaultValue& made, Mentions& mentions) { mentions.defined = made.result; }

void name_in(const OpenValue& made, Mentions& mentions) { mentions.defined = made.result; }

void name_in(const UnaryInstr& unary, Mentions& mentions) {
    mentions.defined = unary.result;
    mentions.read.assign({unary.operand});
}

void name_in(const BinaryInstr& binary, Mentions& mentions) {
    mentions.defined = binary.result;
    mentions.read.assign({binary.lhs, binary.rhs});
}

void name_in(const Convert& convert, Mentions& mentions) {
    mentions.defined = convert.result;
    mentions.read.assign({convert.operand});
}

void name_in(const Len& len, Mentions& mentions) {
    mentions.defined = len.result;
    mentions.read.assign({len.base});
}

void name_in(const CheckIndex& check, Mentions& mentions) {
    mentions.read.assign({check.index, check.length});
}

void name_in(const CheckRange& check, Mentions& mentions) {
    mentions.read.assign({check.lower, check.upper, check.length});
}

void name_in(const Subview& view, Mentions& mentions) {
    mentions.defined = view.result;
    mentions.read.assign({view.base, view.lower, view.upper});
}

void name_in(const CallInstr& call, Mentions& mentions) {
    mentions.defined = call.result;
    mentions.read.append_range(call.arguments | std::views::transform(&Argument::value));
}

void name_in(const Aggregate& made, Mentions& mentions) {
    mentions.defined = made.result;
    mentions.read.append_range(made.parts | std::views::transform(&Part::value));
}

void name_in(const Init& init, Mentions& mentions) {
    mentions.locals.assign({init.local});
    if (init.value) {
        mentions.read.assign({*init.value});
    }
}

void name_in(const Store& store, Mentions& mentions) {
    mentions.read.assign({store.value});
    add_place(mentions, store.place);
}

void name_in(const Unpack& unpack, Mentions& mentions) {
    mentions.locals.push_back(unpack.source);
    for (const Unpacked& part : unpack.parts) {
        if (part.binding) {
            mentions.locals.push_back(*part.binding);
        }
    }
}

void name_in(const FailTest& fail, Mentions& mentions) { mentions.read.assign({fail.error}); }

void name_in(const Begin& /*begin*/, Mentions& /*mentions*/) {}

void name_in(const EndScope& /*end*/, Mentions& /*mentions*/) {}

void clear(Mentions& mentions) noexcept {
    mentions.defined.reset();
    mentions.read.clear();
    mentions.locals.clear();
}

}  // namespace

void mentions_into(const Instruction& instruction, Mentions& mentions) {
    clear(mentions);
    std::visit([&mentions](const auto& data) { name_in(data, mentions); }, instruction.data);
}

void mentions_into(const Graph& graph, const Terminator& terminator, Mentions& mentions) {
    clear(mentions);
    if (const auto* branch = std::get_if<Branch>(&terminator)) {
        mentions.read.push_back(branch->condition);
    } else if (const auto* test = std::get_if<CaseTest>(&terminator);
               test != nullptr && test->subject < graph.case_subjects.size()) {
        add_place(mentions, graph.case_subjects[test->subject].place);
    }
}

Mentions mentions_of(const Instruction& instruction) {
    Mentions mentions;
    mentions_into(instruction, mentions);
    return mentions;
}

Mentions mentions_of(const Graph& graph, const Terminator& terminator) {
    Mentions mentions;
    mentions_into(graph, terminator, mentions);
    return mentions;
}

}  // namespace nex::analysis::flow::detail
