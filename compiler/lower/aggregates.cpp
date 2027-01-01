// The values that are made of parts: struct, array and case literals, the defaults of omitted
// fields, the tests of cases, the place that a returned value is built in, and the constants that
// take the default of a field.
#include "analysis/analysis.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

[[nodiscard]] ir::Place at_slot(ir::SlotId slot) { return {.root = slot, .steps = {}}; }

// The fields that the way into the place begins with.
[[nodiscard]] std::vector<names::SymbolId> leading_fields(const flow::Place& place) {
    std::vector<names::SymbolId> fields;
    for (const flow::Projection& step : place.projections) {
        if (step.kind != flow::ProjectionKind::field || !step.symbol) {
            break;
        }
        fields.push_back(*step.symbol);
    }
    return fields;
}

// For each temporary, the fields that all its uses begin with: none where one takes the whole.
class UsedFields {
public:
    explicit UsedFields(const flow::Graph& graph) {
        for (const flow::Block& block : graph.blocks) {
            for (const flow::Instruction& instruction : block.instructions) {
                add(instruction);
            }
        }
        for (const flow::CaseSubject& subject : graph.case_subjects) {
            add(subject.place);
        }
    }

    [[nodiscard]] std::vector<names::SymbolId> of(flow::TempId temp) const {
        const auto found = fields_.find(temp);
        return found != fields_.end() ? found->second : std::vector<names::SymbolId>{};
    }

private:
    void add(const flow::Instruction& instruction) {
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            add(read->place);
            return;
        }
        for (const flow::TempId temp : flow::detail::mentions_of(instruction).read) {
            add(temp, {});
        }
    }

    void add(const flow::Place& place) {
        if (const auto* root = std::get_if<flow::TempId>(&place.root)) {
            add(*root, leading_fields(place));
        }
    }

    void add(flow::TempId temp, const std::vector<names::SymbolId>& fields) {
        const auto [known, first] = fields_.try_emplace(temp, fields);
        if (!first) {
            const auto end = std::ranges::mismatch(known->second, fields).in1;
            known->second.erase(end, known->second.end());
        }
    }

    std::map<flow::TempId, std::vector<names::SymbolId>> fields_;
};

}  // namespace

// ----- Fields and cases -----

std::uint32_t Lowerer::field_index(names::SymbolId field) {
    const auto found = fields_.find(field);
    if (found == fields_.end()) {
        fault(std::format("{} uses a field with no IR", body_.name));
        return 0;
    }
    return found->second;
}

// A built-in case has no place in a declaration, so its name says which it is.
std::optional<std::uint32_t> Lowerer::find_case(std::optional<names::SymbolId> symbol,
                                                std::string_view name) const {
    if (symbol) {
        const names::Symbol& named = names::symbol(resolution_.get(), *symbol);
        if (named.module) {
            return named.index;
        }
        name = named.name;
    }
    if (name == "some") {
        return ir::kOptionSome;
    }
    if (name == "none") {
        return ir::kOptionNone;
    }
    if (name == "ok") {
        return ir::kResultOk;
    }
    if (name == "err") {
        return ir::kResultErr;
    }
    return std::nullopt;
}

std::uint32_t Lowerer::case_index(std::optional<names::SymbolId> symbol, std::string_view name) {
    const std::optional<std::uint32_t> found = find_case(symbol, name);
    if (!found) {
        fault(std::format("{} uses a case with no IR", body_.name));
    }
    return found.value_or(0);
}

ir::Step Lowerer::payload_step(const flow::Projection& step) {
    std::uint32_t position = step.position;
    if (step.symbol) {
        if (const auto found = payloads_.find(*step.symbol); found != payloads_.end()) {
            position = found->second[step.position];
        }
    }
    return {.kind = ir::StepKind::payload,
            .index = case_index(step.symbol, step.name),
            .position = position};
}

void Lowerer::case_test(const flow::CaseTest& test) {
    const flow::CaseSubject& subject = graph_->case_subjects[test.subject];
    ir::Place tested = place(subject.place);
    end_block(ir::CaseTest{.place = std::move(tested),
                           .case_index = case_index(subject.symbol, subject.name),
                           .on_match = {.index = test.on_match.index},
                           .on_other = {.index = test.on_other.index}});
}

// ----- Literals -----

ir::SlotId Lowerer::loaded(flow::TempId temp) {
    const ir::SlotId slot = operand(temp);
    if (type_in(slot).kind != ir::TypeKind::reference) {
        return slot;
    }
    const ir::SlotId made = new_slot(type_in(slot).element);
    emit(ir::Copy{.dst = at_slot(made), .source = behind(slot)});
    return made;
}

// The parts are evaluated already, so putting the fields in the order of the struct changes nothing
// that a program can observe. A part of void has no value and is left out.
void Lowerer::aggregate(const flow::Aggregate& made, Point point) {
    ir::Aggregate built{.dst = destination(made.result, point), .parts = {}};
    if (made.kind == flow::AggregateKind::structure) {
        const ir::StructId structure = type_in(slot_of(made.result)).structure;
        std::vector<std::optional<ir::SlotId>> fields(
            module_.structs[structure.index].fields.size());
        for (const flow::Part& part : made.parts) {
            if (part.field && !is_void(part.value)) {
                fields[field_index(*part.field)] = operand(part.value);
            }
        }
        for (const std::optional<ir::SlotId>& field : fields) {
            if (!field) {
                fault(std::format("{} leaves a field without a value", body_.name));
            }
            built.parts.push_back({.value = field.value_or(ir::SlotId{})});
        }
    } else {
        if (made.kind == flow::AggregateKind::enum_case) {
            built.case_index = case_index(made.symbol, {});
        }
        for (const flow::Part& part : made.parts) {
            if (!is_void(part.value)) {
                built.parts.push_back({.value = loaded(part.value), .spread = part.spread});
            }
        }
    }
    emit(std::move(built));
}

void Lowerer::default_value(const flow::DefaultValue& made) {
    call_default(made.field, is_void(made.result) ? std::nullopt
                                                  : std::optional{at_slot(slot_of(made.result))});
}

void Lowerer::call_default(names::SymbolId field, std::optional<ir::Place> dst) {
    const auto found = callees_.find(field);
    const std::optional<ir::FunctionId> function =
        found != callees_.end() ? found->second.function : std::nullopt;
    if (!function) {
        fault(std::format("{} takes a default that is not declared", body_.name));
        return;
    }
    emit(ir::Call{.dst = std::move(dst), .callee = *function, .arguments = {}});
}

// ----- The result -----

ir::Place Lowerer::destination(flow::TempId made, Point point) {
    std::optional<ir::Place> result = return_destination(made, point);
    return result ? *std::move(result) : at_slot(slot_of(made));
}

std::optional<ir::Place> Lowerer::return_destination(flow::TempId made, Point point) {
    const std::vector<flow::Instruction>& instructions = graph_->blocks[point.block].instructions;
    if (!body_.result || is_void(made) || point.at + 1 >= instructions.size()) {
        return std::nullopt;
    }
    const auto* init = std::get_if<flow::Init>(&instructions[point.at + 1].data);
    if (init == nullptr || init->local != graph_->result || init->value != made) {
        return std::nullopt;
    }
    returned_ = made;
    ir::Place result = at_slot(*body_.result);
    if (init->wrap != flow::Wrap::none) {
        result.steps.push_back(
            {.kind = ir::StepKind::payload,
             .index = init->wrap == flow::Wrap::ok ? ir::kResultOk : ir::kResultErr});
    }
    return result;
}

void Lowerer::init(const flow::Init& init) {
    const std::optional<ir::SlotId> slot = locals_[init.local.index];
    if (!slot) {
        return;
    }
    // The loan itself goes into the slot, and not what it leads to.
    if (init.value && graph_->locals[init.local.index].kind == flow::LocalKind::lent) {
        emit(ir::Copy{.dst = at_slot(*slot), .source = at_slot(slot_of(*init.value))});
        return;
    }
    const bool built = init.value && init.value == returned_;
    const bool valued = init.value && !is_void(*init.value);
    if (init.wrap == flow::Wrap::none) {
        if (valued && !built) {
            put(at_slot(*slot), *init.value);
        }
        return;
    }
    const std::uint32_t chosen = init.wrap == flow::Wrap::ok ? ir::kResultOk : ir::kResultErr;
    if (built) {
        emit(ir::SetCase{.dst = at_slot(*slot), .case_index = chosen});
        return;
    }
    ir::Aggregate wrapped{.dst = at_slot(*slot), .case_index = chosen, .parts = {}};
    if (valued) {
        wrapped.parts.push_back({.value = operand(*init.value)});
    }
    emit(std::move(wrapped));
}

// ----- Constants with parts -----

std::vector<Lowerer::PlacedPart> Lowerer::parts_of(TypedConstant of) const {
    const analysis::ConstantValue& value = analysis_.get().constants.values[of.value.index];
    const ir::Type& type = module_.types.get(of.type);
    std::vector<PlacedPart> parts;
    if (const auto* array = std::get_if<analysis::ConstantArray>(&value)) {
        const ir::TypeId element = of.spread ? of.type : type.element;
        for (const auto& [part, spread] : array->parts) {
            parts.push_back(
                {.part = TypedConstant{.value = part, .type = element, .spread = spread},
                 .place = parts.size()});
        }
    } else if (const auto* chosen = std::get_if<analysis::ConstantCase>(&value)) {
        const std::uint32_t index = find_case(chosen->symbol, {}).value_or(0);
        const std::vector<ir::Case>& cases = module_.enums[type.enumeration.index].cases;
        for (std::size_t at = 0; at < chosen->payload.size(); ++at) {
            parts.push_back({.part = TypedConstant{.value = chosen->payload[at],
                                                   .type = cases[index].payloads[at]},
                             .place = at});
        }
    } else if (const auto* structure = std::get_if<analysis::ConstantStruct>(&value)) {
        const std::vector<ir::Field>& fields = module_.structs[type.structure.index].fields;
        std::set<names::SymbolId> given;
        for (const auto& [field, part] : structure->given) {
            given.insert(field);
            if (const auto found = fields_.find(field); found != fields_.end()) {
                const std::uint32_t place = found->second;
                parts.push_back({.part = TypedConstant{.value = part, .type = fields[place].type},
                                 .place = place});
            }
        }
        for (const names::SymbolId field : struct_fields_[type.structure.index]) {
            if (!given.contains(field)) {
                const auto found = fields_.find(field);
                parts.push_back({.part = field,
                                 .place = found != fields_.end() ? std::optional{found->second}
                                                                 : std::nullopt});
            }
        }
    }
    return parts;
}

// Finds the answer for every part on the way, so each constant is looked into once.
bool Lowerer::takes_default(TypedConstant constant) {
    std::vector<TypedConstant> waiting{constant};
    while (!waiting.empty()) {
        const TypedConstant next = waiting.back();
        if (takes_default_.contains(next)) {
            waiting.pop_back();
            continue;
        }
        bool takes = false;
        std::vector<TypedConstant> unknown;
        for (const PlacedPart& part : parts_of(next)) {
            const auto* given = std::get_if<TypedConstant>(&part.part);
            if (given == nullptr) {
                takes = true;
            } else if (const auto known = takes_default_.find(*given);
                       known == takes_default_.end()) {
                unknown.push_back(*given);
            } else {
                takes = takes || known->second;
            }
        }
        if (takes || unknown.empty()) {
            takes_default_.emplace(next, takes);
            waiting.pop_back();
        } else {
            waiting.append_range(unknown);
        }
    }
    return takes_default_.at(constant);
}

// ----- What is read of a constant -----

std::optional<Lowerer::TypedConstant> Lowerer::defaulted(const flow::Graph& graph,
                                                         const flow::Const& made) {
    const analysis::ConstantTable& table = analysis_.get().constants;
    const auto* symbol = std::get_if<names::SymbolId>(&made.value);
    const auto found = symbol != nullptr ? table.constants.find(*symbol) : table.constants.end();
    if (found == table.constants.end()) {
        return std::nullopt;
    }
    const std::optional<ir::TypeId> type = type_of(graph.temps[made.result.index].type);
    if (!type) {
        return std::nullopt;
    }
    const TypedConstant constant{.value = found->second, .type = *type};
    return takes_default(constant) ? std::optional{constant} : std::nullopt;
}

void Lowerer::find_parts_read(const flow::Graph& graph) {
    parts_read_.clear();
    std::map<flow::TempId, std::pair<names::SymbolId, TypedConstant>> found;
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* made = std::get_if<flow::Const>(&instruction.data);
            if (made == nullptr) {
                continue;
            }
            const auto* symbol = std::get_if<names::SymbolId>(&made->value);
            const std::optional<TypedConstant> constant = defaulted(graph, *made);
            if (symbol != nullptr && constant) {
                found.emplace(made->result, std::pair{*symbol, *constant});
            }
        }
    }
    if (found.empty()) {
        return;
    }
    const UsedFields used{graph};
    for (const auto& [temp, constant] : found) {
        parts_read_.emplace(temp, part_read(constant.first, constant.second, used.of(temp)));
    }
}

Lowerer::PartRead Lowerer::part_read(names::SymbolId symbol, TypedConstant constant,
                                     const std::vector<names::SymbolId>& fields) {
    PartRead read{.path = {symbol}, .part = constant, .type = constant.type};
    for (const names::SymbolId field : fields) {
        const auto* structure = std::get_if<analysis::ConstantStruct>(
            &analysis_.get().constants.values[constant.value.index]);
        if (structure == nullptr) {
            break;
        }
        const auto place = fields_.find(field);
        const ir::StructId of = module_.types.get(read.type).structure;
        read.type = place != fields_.end() ? module_.structs[of.index].fields[place->second].type
                                           : module_.types.of(ir::TypeKind::void_type);
        read.path.push_back(field);
        const auto given =
            std::ranges::find(structure->given, field, &analysis::ConstantField::field);
        if (given == structure->given.end()) {
            read.part = field;
            read.made = true;
            return read;
        }
        constant = {.value = given->value, .type = read.type};
        read.part = constant;
    }
    read.made = takes_default(constant);
    return read;
}

void Lowerer::make_part(flow::TempId result, const PartRead& read) {
    const auto* given = std::get_if<TypedConstant>(&read.part);
    if (given != nullptr && read.path.size() == 1) {
        build_constant(slot_of(result), *given, read.path.front());
        return;
    }
    if (given != nullptr && !read.made) {
        const analysis::ConstantValue& value = analysis_.get().constants.values[given->value.index];
        if (std::optional<Scalar> scalar = small_scalar_of(value)) {
            const ir::SlotId slot = new_slot(read.type);
            emit(ir::Const{.dst = slot, .value = *std::move(scalar)});
            made_parts_.insert_or_assign(result, at_slot(slot));
        } else {
            made_parts_.insert_or_assign(
                result, ir::Place{.root = global_of(read.path, *given), .steps = {}});
        }
        return;
    }
    if (module_.types.get(read.type).kind == ir::TypeKind::void_type) {
        call_omitted(std::get<names::SymbolId>(read.part), std::nullopt);
        return;
    }
    const ir::SlotId slot = new_slot(read.type);
    if (given != nullptr) {
        build_constant(slot, *given, read.path.front());
    } else {
        call_omitted(std::get<names::SymbolId>(read.part), slot);
    }
    made_parts_.insert_or_assign(result, at_slot(slot));
}

void Lowerer::call_omitted(names::SymbolId field, std::optional<ir::SlotId> dst) {
    call_default(field, dst.transform(at_slot));
    const auto found = callees_.find(field);
    const std::optional<ir::FunctionId> callee =
        found != callees_.end() ? found->second.function : std::nullopt;
    if (callee) {
        omitted_calls_.push_back(
            {.body = visited_, .caller = function_, .callee = *callee, .at = span_});
    }
}

// Each part is made once, after what it is made of, and the first one first. A part that is used
// twice is copied: a constant owns nothing. A part that takes no default is stored once for the
// module, so that a use costs what its defaults do, and not what the constant holds.
void Lowerer::build_constant(ir::SlotId dst, TypedConstant constant, names::SymbolId name) {
    std::map<TypedConstant, ir::SlotId> made;
    std::vector<TypedConstant> waiting{constant};
    while (!waiting.empty()) {
        const TypedConstant next = waiting.back();
        if (made.contains(next)) {
            waiting.pop_back();
            continue;
        }
        if (!takes_default(next)) {
            made.emplace(next, given_part(next, name));
            waiting.pop_back();
            continue;
        }
        const std::vector<PlacedPart> parts = parts_of(next);
        const std::size_t before = waiting.size();
        for (const PlacedPart& part : parts | std::views::reverse) {
            if (const auto* given = std::get_if<TypedConstant>(&part.part);
                given != nullptr && !made.contains(*given)) {
                waiting.push_back(*given);
            }
        }
        if (waiting.size() == before) {
            made.emplace(next,
                         build_constant(next, parts, made,
                                        next == constant ? std::optional{dst} : std::nullopt));
            waiting.pop_back();
        }
    }
}

ir::SlotId Lowerer::given_part(TypedConstant part, names::SymbolId name) {
    const analysis::ConstantValue& value = analysis_.get().constants.values[part.value.index];
    if (std::optional<Scalar> scalar = small_scalar_of(value)) {
        const ir::SlotId slot = new_slot(part.type);
        emit(ir::Const{.dst = slot, .value = *std::move(scalar)});
        return slot;
    }
    const ir::GlobalId global = global_of_part(part, name);
    const ir::SlotId slot = new_slot(part.type);
    emit(ir::Copy{.dst = at_slot(slot), .source = {.root = global, .steps = {}}});
    return slot;
}

// No part is a spread: only Copy elements are spread, and a struct, which alone has a default, is
// not Copy, nor is what holds one.
ir::SlotId Lowerer::build_constant(TypedConstant constant, const std::vector<PlacedPart>& parts,
                                   const std::map<TypedConstant, ir::SlotId>& made,
                                   std::optional<ir::SlotId> dst) {
    const analysis::ConstantValue& value = analysis_.get().constants.values[constant.value.index];
    std::vector<ir::Operand> operands(static_cast<std::size_t>(std::ranges::count_if(
        parts, [](const PlacedPart& part) { return part.place.has_value(); })));
    for (const auto& [part, place] : parts) {
        if (!place) {
            call_omitted(std::get<names::SymbolId>(part), std::nullopt);
        } else if (const auto* given = std::get_if<TypedConstant>(&part)) {
            operands[*place] = {.value = made.at(*given)};
        } else {
            const ir::StructId of = module_.types.get(constant.type).structure;
            const ir::SlotId slot = new_slot(module_.structs[of.index].fields[*place].type);
            call_omitted(std::get<names::SymbolId>(part), slot);
            operands[*place] = {.value = slot};
        }
    }
    const ir::SlotId slot = dst ? *dst : new_slot(constant.type);
    const auto* chosen = std::get_if<analysis::ConstantCase>(&value);
    emit(ir::Aggregate{.dst = at_slot(slot),
                       .case_index = chosen != nullptr
                                         ? std::optional{case_index(chosen->symbol, {})}
                                         : std::nullopt,
                       .parts = std::move(operands)});
    return slot;
}

}  // namespace nex::lower::detail
