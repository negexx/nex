// One machine runs one function. The first thing that ends the run (a trap, a fault, a limit or the
// return of the first function) is kept in end_, and nothing happens after it: what may end the
// run returns none, a null pointer or false when it did, and its caller only passes that on.
#include "ir/eval.hpp"

#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir::eval {
namespace {

using End = decltype(Outcome::end);

// ----- Numbers -----

constexpr std::uint64_t kMost = std::numeric_limits<std::uint64_t>::max();

[[nodiscard]] constexpr Number signed_number(std::uint64_t magnitude, bool negative) noexcept {
    return {.magnitude = magnitude, .negative = negative && magnitude != 0};
}

[[nodiscard]] constexpr bool fits(Number value, TypeKind kind) noexcept {
    const std::uint64_t all = kMost >> (64 - bit_width(kind));
    if (!is_signed(kind)) {
        return !value.negative && value.magnitude <= all;
    }
    const std::uint64_t most = all >> 1U;
    return value.magnitude <= (value.negative ? most + 1 : most);
}

[[nodiscard]] constexpr Number negated(Number value) noexcept {
    return signed_number(value.magnitude, !value.negative);
}

// The sum, product and quotient are none where even the magnitude has no room.
[[nodiscard]] constexpr std::optional<Number> sum(Number a, Number b) noexcept {
    if (a.negative != b.negative) {
        return a.magnitude >= b.magnitude ? signed_number(a.magnitude - b.magnitude, a.negative)
                                          : signed_number(b.magnitude - a.magnitude, b.negative);
    }
    if (a.magnitude > kMost - b.magnitude) {
        return std::nullopt;
    }
    return signed_number(a.magnitude + b.magnitude, a.negative);
}

[[nodiscard]] constexpr std::optional<Number> product(Number a, Number b) noexcept {
    if (a.magnitude != 0 && b.magnitude > kMost / a.magnitude) {
        return std::nullopt;
    }
    return signed_number(a.magnitude * b.magnitude, a.negative != b.negative);
}

// The divisor is not zero. Both go toward zero, so a remainder has the sign of the dividend.
[[nodiscard]] constexpr std::optional<Number> calculate(BinaryOp op, Number a, Number b) noexcept {
    switch (op) {
        case BinaryOp::add:
            return sum(a, b);
        case BinaryOp::sub:
            return sum(a, negated(b));
        case BinaryOp::mul:
            return product(a, b);
        case BinaryOp::div:
            return signed_number(a.magnitude / b.magnitude, a.negative != b.negative);
        case BinaryOp::rem:
            return signed_number(a.magnitude % b.magnitude, a.negative);
    }
    std::unreachable();
}

[[nodiscard]] constexpr bool is_less(Number a, Number b) noexcept {
    if (a.negative != b.negative) {
        return a.negative;
    }
    return a.negative ? a.magnitude > b.magnitude : a.magnitude < b.magnitude;
}

// ----- Values -----

// Whether the predicate holds for the value or for anything in it.
template <typename Predicate>
[[nodiscard]] bool any_within(const Value& value, const Predicate& holds) {
    if (holds(value)) {
        return true;
    }
    std::vector<std::span<const Value>> left{parts_of(value)};
    while (!left.empty()) {
        const std::span<const Value> parts = left.back();
        left.pop_back();
        for (const Value& part : parts) {
            if (holds(part)) {
                return true;
            }
            if (!parts_of(part).empty()) {
                left.push_back(parts_of(part));
            }
        }
    }
    return false;
}

[[nodiscard]] bool is_empty(const Value& value) noexcept {
    const auto* chosen = std::get_if<Chosen>(&value.data);
    return std::holds_alternative<std::monostate>(value.data) ||
           (chosen != nullptr && !chosen->set);
}

// Whether the value and all of its parts are held.
[[nodiscard]] bool is_whole(const Value& value) { return !any_within(value, is_empty); }

[[nodiscard]] bool is_owner(const Value& value) noexcept {
    return std::holds_alternative<FakeFile>(value.data) ||
           std::holds_alternative<FakeString>(value.data) ||
           std::holds_alternative<FakeVec>(value.data);
}

[[nodiscard]] std::uint64_t count_values(const Value& value) {
    std::uint64_t count = 0;
    static_cast<void>(any_within(value, [&count](const Value& /*part*/) {
        ++count;
        return false;
    }));
    return count;
}

// The type of a part of a value of the type: of a field, an element or a payload of its case.
[[nodiscard]] TypeId type_of_part(const Module& module, TypeId type, const Value& value,
                                  std::size_t at) {
    const Type& of = module.types.get(type);
    if (of.kind == TypeKind::structure) {
        return module.structs[of.structure.index].fields[at].type;
    }
    if (const auto* chosen = std::get_if<Chosen>(&value.data)) {
        return module.enums[of.enumeration.index].cases[chosen->case_index].payloads[at];
    }
    return of.element;
}

// The length of an array, Vec, view, String or str.
[[nodiscard]] std::uint64_t length_of(const Value& value) noexcept {
    if (const auto* window = std::get_if<Window>(&value.data)) {
        return window->length;
    }
    if (const auto* text = std::get_if<Text>(&value.data)) {
        return text->length;
    }
    if (const auto* string = std::get_if<FakeString>(&value.data)) {
        return string->bytes->size();
    }
    return parts_of(value).size();
}

// Whether a byte of UTF-8 is inside a character and not its first: 10xxxxxx.
[[nodiscard]] constexpr bool is_continuation(char byte) noexcept {
    return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U;
}

// ----- Constants -----

// The parts of a constant, without the way they are spread.
[[nodiscard]] std::vector<ConstantId> parts_of(const Constant& constant) {
    if (const auto* made = std::get_if<StructConstant>(&constant.value)) {
        return made->fields;
    }
    if (const auto* chosen = std::get_if<CaseConstant>(&constant.value)) {
        return chosen->payloads;
    }
    std::vector<ConstantId> parts;
    if (const auto* array = std::get_if<ArrayConstant>(&constant.value)) {
        for (const ArrayPart& part : array->parts) {
            parts.push_back(part.value);
        }
    }
    return parts;
}

// The constant and everything that it is made of, each part before what has it.
[[nodiscard]] std::set<ConstantId> constants_within(const Module& module, ConstantId id) {
    std::set<ConstantId> needed{id};
    std::vector<ConstantId> left{id};
    while (!left.empty()) {
        const ConstantId next = left.back();
        left.pop_back();
        for (const ConstantId part : parts_of(module.constants[next.index])) {
            if (needed.insert(part).second) {
                left.push_back(part);
            }
        }
    }
    return needed;
}

// How many values a constant is, from the counts of its parts, or the largest number. A spread
// counts its array too, which is made as well.
[[nodiscard]] std::uint64_t count_of(const Constant& constant,
                                     const std::map<ConstantId, std::uint64_t>& counts) {
    std::uint64_t count = 1;
    for (const ConstantId part : parts_of(constant)) {
        const std::uint64_t more = counts.at(part);
        count = more > kMost - count ? kMost : count + more;
    }
    return count;
}

// The value of a constant, from those of its parts.
[[nodiscard]] Value value_of(const Constant& constant, const std::map<ConstantId, Value>& made) {
    if (const auto* integer = std::get_if<Integer>(&constant.value)) {
        return number(integer->magnitude, integer->negative);
    }
    if (const auto* flag = std::get_if<bool>(&constant.value)) {
        return {.data = *flag};
    }
    if (const auto* bytes = std::get_if<std::string>(&constant.value)) {
        return text(*bytes);
    }
    std::vector<Value> values;
    if (const auto* array = std::get_if<ArrayConstant>(&constant.value)) {
        for (const auto& [part, spread] : array->parts) {
            const Value& value = made.at(part);
            if (spread) {
                values.append_range(parts_of(value));
            } else {
                values.push_back(value);
            }
        }
        return parts(std::move(values));
    }
    for (const ConstantId part : parts_of(constant)) {
        values.push_back(made.at(part));
    }
    const auto* of_case = std::get_if<CaseConstant>(&constant.value);
    return of_case != nullptr ? chosen(of_case->case_index, std::move(values))
                              : parts(std::move(values));
}

// ----- Arguments -----

// A value that must be of a type.
struct Want {
    const Value* value;
    TypeId type;
};

// Whether the parts are one of each type; they are added to what is left to check.
template <typename TypeAt>
[[nodiscard]] bool add_wants(std::span<const Value> parts, std::uint64_t count,
                             const TypeAt& type_at, std::vector<Want>& left) {
    if (parts.size() != count) {
        return false;
    }
    for (std::size_t at = 0; at < parts.size(); ++at) {
        left.push_back({.value = &parts[at], .type = type_at(at)});
    }
    return true;
}

// Whether the value itself suits the type. What a view or a reference leads to is not looked at.
[[nodiscard]] bool suits(const Module& module, const Want& want, std::vector<Want>& left) {
    using enum TypeKind;
    const Type& type = module.types.get(want.type);
    const auto& data = want.value->data;
    const std::span<const Value> parts = parts_of(*want.value);
    const auto element = [&type](std::size_t /*at*/) { return type.element; };
    if (is_integer(type.kind)) {
        const auto* number = std::get_if<Number>(&data);
        return number != nullptr && fits(*number, type.kind);
    }
    switch (type.kind) {
        case boolean:
            return std::holds_alternative<bool>(data);
        case str:
            return std::holds_alternative<Text>(data);
        case reference:
            return std::holds_alternative<Reference>(data);
        case view:
        case view_mut:
            return std::holds_alternative<Window>(data);
        case TypeKind::file:
            return std::holds_alternative<FakeFile>(data);
        case TypeKind::allocator:
            return std::holds_alternative<FakeAllocator>(data);
        case TypeKind::string:
            return std::holds_alternative<FakeString>(data);
        case TypeKind::vec:
            return std::holds_alternative<FakeVec>(data) &&
                   parts.size() <= std::get<FakeVec>(data).capacity &&
                   add_wants(parts, parts.size(), element, left);
        case array:
            return std::holds_alternative<Parts>(data) &&
                   add_wants(parts, type.length, element, left);
        case structure: {
            const std::vector<Field>& fields = module.structs[type.structure.index].fields;
            return std::holds_alternative<Parts>(data) &&
                   add_wants(
                       parts, fields.size(), [&](std::size_t at) { return fields[at].type; }, left);
        }
        case enumeration: {
            const std::vector<Case>& cases = module.enums[type.enumeration.index].cases;
            const auto* chosen = std::get_if<Chosen>(&data);
            if (chosen == nullptr || !chosen->set || chosen->case_index >= cases.size()) {
                return false;
            }
            const std::vector<TypeId>& payloads = cases[chosen->case_index].payloads;
            return add_wants(
                parts, payloads.size(), [&](std::size_t at) { return payloads[at]; }, left);
        }
        default:
            return std::holds_alternative<std::monostate>(data);  // void
    }
}

[[nodiscard]] bool is_of(const Module& module, const Value& value, TypeId type) {
    std::vector<Want> left{{.value = &value, .type = type}};
    while (!left.empty()) {
        const Want want = left.back();
        left.pop_back();
        if (!suits(module, want, left)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool are_arguments(const Module& module, const Function& function,
                                 std::span<const Value> arguments) {
    if (arguments.size() != function.parameters.size()) {
        return false;
    }
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        if (!is_of(module, arguments[at], function.slots[function.parameters[at].index].type)) {
            return false;
        }
    }
    return true;
}

// ----- The machine -----

// Where a place leads. The path is of the storage that the place ends in; what comes before the
// root length belongs to what a view or a reference named, and a move does not empty it.
struct Target {
    const Place* place;
    Location at;
    std::size_t root_length{};
    TypeId type{};
};

// What is to be done next to clean up a value: its drop block, its parts, or it alone.
enum class Stage : std::uint8_t { block, parts, owner };

// The value stays where it is until then, so that its block can work on it.
struct Cleaning {
    Location at;
    TypeId type{};
    Stage stage = Stage::block;
};

struct Frame {
    FunctionId function{};
    BlockId block{};
    std::size_t next{};  // the instruction, or the terminator after the last
    std::vector<std::shared_ptr<Storage>> slots;
    std::optional<Target> destination = std::nullopt;  // of the result, in the frame before
    std::optional<Failure> failure = std::nullopt;     // that is recorded at the return
    // The last one comes first, and all of them before the next instruction. A block that one of
    // them runs has a frame of its own, and the others wait for it.
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<Cleaning> cleanings = {};
};

class Machine {
public:
    Machine(const Module& module, const Limits& limits, Fakes fakes)
        : module_{&module}, cleanup_{module}, layouts_{module}, steps_{limits.steps},
          depth_{limits.depth}, fakes_{std::move(fakes)} {}

    [[nodiscard]] Outcome run(FunctionId function, std::vector<Value> arguments) {
        adopt_blocks(module_->functions[function.index], arguments);
        enter(function, std::move(arguments), std::nullopt);
        while (!end_) {
            step();
        }
        return {.end = std::move(*end_),
                .events = fakes_.take_events(),
                .failures = std::move(failures_)};
    }

private:
    // ----- The memory of the arguments -----

    // Gives each Vec that has memory a block: those in the arguments and in what they refer to, in
    // the order of the parameters and of the parts, a Vec before its elements. The storage that a
    // view names is known by its elements alone.
    void adopt_blocks(const Function& entered, std::vector<Value>& arguments) {
        std::vector<std::pair<Value*, TypeId>> left;
        for (std::size_t at = arguments.size(); at > 0; --at) {
            left.emplace_back(&arguments[at - 1],
                              entered.slots[entered.parameters[at - 1].index].type);
        }
        while (!left.empty()) {
            const auto [value, type] = left.back();
            left.pop_back();
            const Type& of = module_->types.get(type);
            if (const auto* reference = std::get_if<Reference>(&value->data)) {
                if (reference->target.path.empty()) {
                    left.emplace_back(&reference->target.storage->value, of.element);
                }
            } else if (const auto* window = std::get_if<Window>(&value->data)) {
                add_elements(window->base.storage->value, of.element, left);
            } else if (auto* vec = std::get_if<FakeVec>(&value->data)) {
                fakes_.adopt(*vec, layouts_.of(of.element));
                add_elements(*value, of.element, left);
            } else if (std::holds_alternative<Parts>(value->data) && of.kind == TypeKind::array) {
                add_elements(*value, of.element, left);
            } else if (auto* fields = std::get_if<Parts>(&value->data)) {
                const std::vector<Field>& declared = module_->structs[of.structure.index].fields;
                for (std::size_t at = fields->values.size(); at > 0; --at) {
                    left.emplace_back(&fields->values[at - 1], declared[at - 1].type);
                }
            } else if (auto* chosen = std::get_if<Chosen>(&value->data)) {
                const std::vector<TypeId>& payloads =
                    module_->enums[of.enumeration.index].cases[chosen->case_index].payloads;
                for (std::size_t at = chosen->payloads.size(); at > 0; --at) {
                    left.emplace_back(&chosen->payloads[at - 1], payloads[at - 1]);
                }
            }
        }
    }

    // The elements of an array or a Vec, the first on top.
    static void add_elements(Value& value, TypeId element,
                             std::vector<std::pair<Value*, TypeId>>& left) {
        std::vector<Value>* elements = nullptr;
        if (auto* array = std::get_if<Parts>(&value.data)) {
            elements = &array->values;
        } else if (auto* vec = std::get_if<FakeVec>(&value.data)) {
            elements = &vec->elements;
        } else {
            return;
        }
        for (std::size_t at = elements->size(); at > 0; --at) {
            left.emplace_back(&(*elements)[at - 1], element);
        }
    }

    // ----- The end of the run -----

    // The first end is kept.
    void stop(End end) {
        if (!end_) {
            end_ = std::move(end);
        }
    }

    void fault(std::string message) {
        stop(Fault{
            .message = std::move(message), .function = frame().function, .block = frame().block});
    }

    void trap(TrapKind kind) { stop(Trap{.kind = kind, .span = span_}); }

    // Takes steps for work; false where too few are left.
    [[nodiscard]] bool spend(std::uint64_t steps) {
        if (steps > steps_) {
            stop(LimitReached{LimitKind::steps});
            return false;
        }
        steps_ -= steps;
        return true;
    }

    // ----- Frames -----

    [[nodiscard]] Frame& frame() { return frames_.back(); }

    [[nodiscard]] const Function& function() { return module_->functions[frame().function.index]; }

    // The function has a body.
    void enter(FunctionId id, std::vector<Value> arguments, std::optional<Target> destination) {
        if (frames_.size() >= depth_) {
            stop(LimitReached{LimitKind::depth});
            return;
        }
        const Function& callee = module_->functions[id.index];
        fakes_.entered(callee.name);
        Frame made{.function = id, .slots = {}, .destination = std::move(destination)};
        made.slots.reserve(callee.slots.size());
        for (std::size_t at = 0; at < callee.slots.size(); ++at) {
            made.slots.push_back(std::make_shared<Storage>());
        }
        for (std::size_t at = 0; at < arguments.size(); ++at) {
            made.slots[callee.parameters[at].index]->value = std::move(arguments[at]);
        }
        frames_.push_back(std::move(made));
    }

    void step() {
        if (!frame().cleanings.empty()) {
            clean_next();
            return;
        }
        if (!spend(1)) {
            return;
        }
        Frame& current = frame();
        const Block& block = function().blocks[current.block.index];
        if (current.next < block.instructions.size()) {
            const Instruction& instruction = block.instructions[current.next++];
            span_ = instruction.span;
            std::visit([this](const auto& data) { execute(data); }, instruction.data);
        } else {
            span_ = block.terminator_span;
            std::visit([this](const auto& end) { finish(end); }, block.terminator);
        }
    }

    void go_to(BlockId block) {
        frame().block = block;
        frame().next = 0;
    }

    // Whether a call can enter the function.
    [[nodiscard]] bool has_body(FunctionId id) {
        const Function& callee = module_->functions[id.index];
        if (callee.blocks.empty()) {
            fault(std::format("{} has no body", callee.name));
            return false;
        }
        return true;
    }

    // ----- Cleanup -----

    [[nodiscard]] std::optional<FunctionId> drop_block_of(TypeId type) const {
        const Type& of = module_->types.get(type);
        return of.kind == TypeKind::structure ? module_->structs[of.structure.index].drop
                                              : std::nullopt;
    }

    // Whether there is something to clean up, even in a value that is not whole.
    [[nodiscard]] bool holds_owner(const Value& value, TypeId type) {
        std::vector<std::pair<const Value*, TypeId>> left{{&value, type}};
        while (!left.empty()) {
            const auto [next, of] = left.back();
            left.pop_back();
            if (is_owner(*next) ||
                (std::holds_alternative<Parts>(next->data) && drop_block_of(of))) {
                return true;
            }
            const std::span<const Value> parts = parts_of(*next);
            for (std::size_t at = 0; at < parts.size(); ++at) {
                if (const TypeId part = type_of_part(*module_, of, *next, at);
                    cleanup_.needs(part)) {
                    left.emplace_back(&parts[at], part);
                }
            }
        }
        return false;
    }

    // Cleans up the value, which is whole, before the next instruction: the block of a struct, and
    // then its parts from the last to the first. It is empty after that.
    void clean(Location at, TypeId type) {
        frame().cleanings.push_back({.at = std::move(at), .type = type});
    }

    // The same for a value that is in no storage.
    void clean(Value value, TypeId type) {
        clean(Location{.storage = std::make_shared<Storage>(Storage{.value = std::move(value)}),
                       .path = {}},
              type);
    }

    void clean_next() {
        Cleaning next = std::move(frame().cleanings.back());
        frame().cleanings.pop_back();
        const std::optional<FunctionId> block = drop_block_of(next.type);
        if (next.stage == Stage::block && block) {
            if (has_body(*block)) {
                Value self{.data = Reference{next.at}};
                next.stage = Stage::parts;
                frame().cleanings.push_back(std::move(next));
                enter(*block, {std::move(self)}, std::nullopt);
            }
            return;
        }
        Value* value = &next.at.storage->value;
        for (const PathStep& step : next.at.path) {
            value = part_of(*value, step, Use::read);
            if (value == nullptr) {
                fault("a value is gone before its cleanup");
                return;
            }
        }
        if (next.stage == Stage::owner) {
            fakes_.clean(*value);
            *value = Value{};
            return;
        }
        if (block && !is_whole(*value)) {
            fault(std::format("{} leaves a value that is not whole",
                              module_->functions[block->index].name));
            return;
        }
        clean_parts(std::move(next), *value);
    }

    // The value is cleaned up after its parts.
    void clean_parts(Cleaning of, const Value& value) {
        std::vector<Cleaning>& left = frame().cleanings;
        left.push_back({.at = of.at, .type = of.type, .stage = Stage::owner});
        const std::span<const Value> parts = parts_of(value);
        const auto* chosen = std::get_if<Chosen>(&value.data);
        for (std::size_t at = 0; at < parts.size(); ++at) {
            const TypeId type = type_of_part(*module_, of.type, value, at);
            if (!cleanup_.needs(type)) {
                continue;
            }
            PathStep step{.index = at};
            if (chosen != nullptr) {
                step.payload = PayloadStep{.type = of.type,
                                           .case_index = chosen->case_index,
                                           .count = static_cast<std::uint32_t>(parts.size())};
            }
            Location part = of.at;
            part.path.push_back(step);
            left.push_back({.at = std::move(part), .type = type});
        }
    }

    // ----- Slots -----

    [[nodiscard]] std::string name_of(SlotId slot) {
        const std::string& name = function().slots[slot.index].name;
        return name.empty() ? std::format("%{}", slot.index) : name;
    }

    [[nodiscard]] std::string name_of(const Place& place) {
        if (const auto* global = std::get_if<GlobalId>(&place.root)) {
            return module_->globals[global->index].name;
        }
        return name_of(std::get<SlotId>(place.root));
    }

    [[nodiscard]] Value& value_in(SlotId slot) { return frame().slots[slot.index]->value; }

    // What the slot holds, which must be whole.
    [[nodiscard]] const Value* read(SlotId slot) {
        const Value& value = value_in(slot);
        if (!is_whole(value)) {
            fault(std::format("{} is read while it is empty", name_of(slot)));
            return nullptr;
        }
        return &value;
    }

    // The verifier has found that the slot is of the type T.
    template <typename T> [[nodiscard]] std::optional<T> read_as(SlotId slot) {
        const Value* value = read(slot);
        return value != nullptr ? std::optional{std::get<T>(value->data)} : std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint64_t> size_in(SlotId slot) {
        return read_as<Number>(slot).transform([](Number size) { return size.magnitude; });
    }

    // Only scalars, views and references are written so, which own nothing.
    void write(SlotId slot, Value value) { value_in(slot) = std::move(value); }

    // The value of an operand: moved out of its slot where its type needs cleanup, and else copied.
    // One of type void is empty.
    [[nodiscard]] std::optional<Value> take(SlotId slot) {
        const TypeId type = function().slots[slot.index].type;
        if (module_->types.get(type).kind == TypeKind::void_type) {
            return Value{};
        }
        if (read(slot) == nullptr) {
            return std::nullopt;
        }
        Value& value = value_in(slot);
        if (cleanup_.needs(type)) {
            return std::exchange(value, Value{});
        }
        return copy_of(value);
    }

    [[nodiscard]] std::optional<Value> copy_of(const Value& value) {
        if (!spend(count_values(value))) {
            return std::nullopt;
        }
        return value;
    }

    // ----- Places -----

    // What a place is for: to read it, to take its value away, or to write to it. A payload that is
    // written to may be of a case that is still to be built.
    enum class Use : std::uint8_t { read, take, build };

    [[nodiscard]] std::optional<Target> resolve(const Place& place, Use use) {
        Target target{.place = &place, .at = {}, .root_length = 0};
        TypeId type{};
        if (const auto* slot = std::get_if<SlotId>(&place.root)) {
            target.at.storage = frame().slots[slot->index];
            type = function().slots[slot->index].type;
        } else {
            const GlobalId id = std::get<GlobalId>(place.root);
            target.at.storage = global(id);
            type = module_->globals[id.index].type;
        }
        if (target.at.storage == nullptr) {
            return std::nullopt;
        }
        for (const Step& step : place.steps) {
            if (!advance(target, type, step, use)) {
                return std::nullopt;
            }
            // The verifier has followed the same steps.
            type = type_of_step(*module_, function(), type, step).value_or(type);
        }
        target.type = type;
        return target;
    }

    // Takes one step from a value of the type.
    [[nodiscard]] bool advance(Target& target, TypeId type, const Step& step, Use use) {
        std::vector<PathStep>& path = target.at.path;
        switch (step.kind) {
            case StepKind::field:
                path.push_back({.index = step.index});
                return true;
            case StepKind::payload: {
                const EnumId of = module_->types.get(type).enumeration;
                const std::size_t count =
                    module_->enums[of.index].cases[step.index].payloads.size();
                path.push_back(
                    {.index = step.position,
                     .payload = PayloadStep{.type = type,
                                            .case_index = step.index,
                                            .count = static_cast<std::uint32_t>(count)}});
                return true;
            }
            case StepKind::deref: {
                const Value* value = find_held(target, use, "followed");
                if (value == nullptr) {
                    return false;
                }
                Location to = std::get<Reference>(value->data).target;
                target.root_length = to.path.size();
                target.at = std::move(to);
                return true;
            }
            case StepKind::element: {
                const std::optional<std::uint64_t> index = size_in(step.subscript);
                return index && enter_element(target, *index, use);
            }
        }
        std::unreachable();
    }

    [[nodiscard]] bool enter_element(Target& target, std::uint64_t index, Use use) {
        const Value* value = find_held(target, use, "indexed");
        if (value == nullptr) {
            return false;
        }
        if (index >= length_of(*value)) {
            fault(std::format("{} has no element {}", name_of(*target.place), index));
            return false;
        }
        if (const auto* window = std::get_if<Window>(&value->data)) {
            const std::uint64_t from = window->offset;
            Location to = window->base;
            to.path.push_back({.index = from + index});
            target.root_length = to.path.size();
            target.at = std::move(to);
        } else {
            target.at.path.push_back({.index = index});
        }
        return true;
    }

    // The value at the target, which may be empty; a null pointer where it has no such part.
    [[nodiscard]] Value* find(const Target& target, Use use) {
        if (use != Use::read && target.at.storage->read_only) {
            fault(std::format("{} is in a global, which is read only", name_of(*target.place)));
            return nullptr;
        }
        Value* value = &target.at.storage->value;
        for (const PathStep& step : target.at.path) {
            if (step.payload && use == Use::build && !begin_case(target, *value, *step.payload)) {
                return nullptr;
            }
            value = part_of(*value, step, use);
            if (value == nullptr) {
                fault(std::format("{} has no such part", name_of(*target.place)));
                return nullptr;
            }
        }
        return value;
    }

    [[nodiscard]] static Value* part_of(Value& value, const PathStep& step, Use use) {
        std::vector<Value>* parts = nullptr;
        if (auto* chosen = std::get_if<Chosen>(&value.data); chosen != nullptr && step.payload) {
            const bool there = chosen->case_index == step.payload->case_index &&
                               (chosen->set || use == Use::build);
            parts = there ? &chosen->payloads : nullptr;
        } else if (auto* fields = std::get_if<Parts>(&value.data)) {
            parts = &fields->values;
        } else if (auto* vec = std::get_if<FakeVec>(&value.data)) {
            parts = &vec->elements;
        }
        if (parts == nullptr || step.index >= parts->size()) {
            return nullptr;
        }
        return &(*parts)[static_cast<std::size_t>(step.index)];
    }

    // Makes an enum ready for a payload of the case. One of that case is left as it is.
    [[nodiscard]] bool begin_case(const Target& target, Value& value, const PayloadStep& of) {
        const auto* chosen = std::get_if<Chosen>(&value.data);
        if (chosen != nullptr && chosen->case_index == of.case_index) {
            return true;
        }
        if (!may_overwrite(target, value, of.type)) {
            return false;
        }
        value.data = Chosen{
            .case_index = of.case_index, .payloads = std::vector<Value>(of.count), .set = false};
        return true;
    }

    [[nodiscard]] bool may_overwrite(const Target& target, const Value& value, TypeId type) {
        if (holds_owner(value, type)) {
            fault(std::format("{} is overwritten while it holds a value", name_of(*target.place)));
            return false;
        }
        return true;
    }

    // The value at the target, itself held but perhaps not all of its parts. What is done to it is
    // for the message.
    [[nodiscard]] Value* find_held(const Target& target, Use use, std::string_view done) {
        Value* value = find(target, use);
        if (value != nullptr && is_empty(*value)) {
            fault(std::format("{} is {} while it is empty", name_of(*target.place), done));
            return nullptr;
        }
        return value;
    }

    [[nodiscard]] Value* find_whole(const Target& target, Use use, std::string_view done) {
        Value* value = find(target, use);
        if (value != nullptr && !is_whole(*value)) {
            fault(std::format("{} is {} while it is empty", name_of(*target.place), done));
            return nullptr;
        }
        return value;
    }

    void store(const Target& target, Value value) {
        Value* old = find(target, Use::build);
        if (old != nullptr && may_overwrite(target, *old, target.type)) {
            *old = std::move(value);
        }
    }

    // Leaves the value empty, and with it each enum around it of which no payload is left.
    [[nodiscard]] std::optional<Value> move_out(const Target& target) {
        Value* source = find_whole(target, Use::take, "moved");
        if (source == nullptr) {
            return std::nullopt;
        }
        Value moved = std::exchange(*source, Value{});
        if (!empty_spent_cases(target)) {
            return std::nullopt;
        }
        return moved;
    }

    // From the innermost outwards, so that an enum in a payload counts for the one around it. It
    // ends at the root length: what a view or a reference was found in stays.
    [[nodiscard]] bool empty_spent_cases(const Target& moved) {
        Target around = moved;
        while (around.at.path.size() > around.root_length) {
            const bool payload = around.at.path.back().payload.has_value();
            around.at.path.pop_back();
            if (!payload) {
                continue;
            }
            Value* value = find(around, Use::take);
            if (value == nullptr) {
                return false;
            }
            if (std::ranges::all_of(std::get<Chosen>(value->data).payloads, [](const Value& part) {
                    return std::holds_alternative<std::monostate>(part.data);
                })) {
                *value = Value{};
            }
        }
        return true;
    }

    // ----- Globals -----

    // The storage of a global, made at its first use; none where its value is too large.
    [[nodiscard]] std::shared_ptr<Storage> global(GlobalId id) {
        const auto found = globals_.find(id);
        if (found != globals_.end()) {
            return found->second;
        }
        std::optional<Value> value = make_constant(module_->globals[id.index].value);
        if (!value) {
            return nullptr;
        }
        auto made =
            std::make_shared<Storage>(Storage{.value = std::move(*value), .read_only = true});
        globals_.emplace(id, made);
        return made;
    }

    // The parts of a constant come before it, so those it needs are counted and then made in order.
    // They are counted first because a few spreads can stand for more than fits in memory.
    [[nodiscard]] std::optional<Value> make_constant(ConstantId id) {
        const std::set<ConstantId> needed = constants_within(*module_, id);
        std::map<ConstantId, std::uint64_t> counts;
        for (const ConstantId each : needed) {
            const std::uint64_t count = count_of(module_->constants[each.index], counts);
            counts.emplace(each, count);
            if (!spend(count)) {
                return std::nullopt;
            }
        }
        std::map<ConstantId, Value> made;
        for (const ConstantId each : needed) {
            made.emplace(each, value_of(module_->constants[each.index], made));
        }
        return std::move(made.at(id));
    }

    // ----- Instructions -----

    void execute(const Const& made) {
        if (const auto* integer = std::get_if<Integer>(&made.value)) {
            write(made.dst, number(integer->magnitude, integer->negative));
        } else if (const auto* flag = std::get_if<bool>(&made.value)) {
            write(made.dst, {.data = *flag});
        } else {
            write(made.dst, text(std::get<std::string>(made.value)));
        }
    }

    void execute(const Ref& ref) {
        if (std::optional<Target> target = resolve(ref.source, Use::read);
            target && find_held(*target, Use::read, "lent") != nullptr) {
            write(ref.dst, {.data = Reference{std::move(target->at)}});
        }
    }

    // A view of a view, and a str of a str, is that one again.
    void execute(const View& view) {
        std::optional<Target> target = resolve(view.source, Use::read);
        if (!target) {
            return;
        }
        const Value* value = find_held(*target, Use::read, "viewed");
        if (value == nullptr) {
            return;
        }
        const std::uint64_t length = length_of(*value);
        if (std::holds_alternative<Window>(value->data) ||
            std::holds_alternative<Text>(value->data)) {
            write(view.dst, *value);
        } else if (const auto* string = std::get_if<FakeString>(&value->data)) {
            write(view.dst, {.data = Text{.bytes = string->bytes, .offset = 0, .length = length}});
        } else {
            write(view.dst,
                  {.data = Window{.base = std::move(target->at), .offset = 0, .length = length}});
        }
    }

    void execute(const Subview& cut) {
        const std::optional<std::uint64_t> lower = size_in(cut.lower);
        const std::optional<std::uint64_t> upper = size_in(cut.upper);
        const Value* base = read(cut.base);
        if (!lower || !upper || base == nullptr) {
            return;
        }
        if (*lower > *upper || *upper > length_of(*base)) {
            fault(std::format("{} has no range {} to {}", name_of(cut.base), *lower, *upper));
            return;
        }
        Value made = *base;
        if (auto* window = std::get_if<Window>(&made.data)) {
            window->offset += *lower;
            window->length = *upper - *lower;
        } else {
            auto& text = std::get<Text>(made.data);
            text.offset += *lower;
            text.length = *upper - *lower;
        }
        write(cut.dst, std::move(made));
    }

    void execute(const Len& len) {
        const std::optional<Target> target = resolve(len.source, Use::read);
        if (!target) {
            return;
        }
        if (const Value* value = find_held(*target, Use::read, "measured")) {
            write(len.dst, number(length_of(*value)));
        }
    }

    void execute(const Copy& copy) {
        const std::optional<Target> dst = resolve(copy.dst, Use::build);
        const std::optional<Target> source = resolve(copy.source, Use::read);
        if (!dst || !source) {
            return;
        }
        if (const Value* value = find_whole(*source, Use::read, "copied")) {
            if (std::optional<Value> made = copy_of(*value)) {
                store(*dst, std::move(*made));
            }
        }
    }

    void execute(const Move& move) {
        const std::optional<Target> dst = resolve(move.dst, Use::build);
        const std::optional<Target> source = resolve(move.source, Use::read);
        if (!dst || !source) {
            return;
        }
        if (std::optional<Value> value = move_out(*source)) {
            store(*dst, std::move(*value));
        }
    }

    void execute(const Drop& drop) {
        std::optional<Target> target = resolve(drop.place, Use::read);
        if (target && find_whole(*target, Use::take, "dropped") != nullptr) {
            clean(std::move(target->at), target->type);
        }
    }

    void execute(const SetCase& set) {
        const std::optional<Target> target = resolve(set.dst, Use::build);
        if (!target) {
            return;
        }
        Value* value = find(*target, Use::build);
        if (value == nullptr) {
            return;
        }
        const EnumId of = module_->types.get(target->type).enumeration;
        const std::vector<TypeId>& payloads =
            module_->enums[of.index].cases[set.case_index].payloads;
        if (!begin_case(*target, *value,
                        {.type = target->type,
                         .case_index = set.case_index,
                         .count = static_cast<std::uint32_t>(payloads.size())})) {
            return;
        }
        auto& chosen = std::get<Chosen>(value->data);
        if (!std::ranges::all_of(chosen.payloads, is_whole)) {
            fault(std::format("{} is set to a case without its payloads", name_of(set.dst)));
            return;
        }
        chosen.set = true;
    }

    void execute(const Aggregate& made) {
        const std::optional<Target> dst = resolve(made.dst, Use::build);
        if (!dst) {
            return;
        }
        std::vector<Value> values;
        for (const Operand& operand : made.parts) {
            std::optional<Value> part = take(operand.value);
            if (!part) {
                return;
            }
            if (operand.spread) {
                std::ranges::move(std::get<Parts>(part->data).values, std::back_inserter(values));
            } else {
                values.push_back(std::move(*part));
            }
        }
        store(*dst, made.case_index ? chosen(*made.case_index, std::move(values))
                                    : parts(std::move(values)));
    }

    // The result of a calculation, unless it is not a value of the type of the slot.
    void write_result(SlotId dst, std::optional<Number> result) {
        const TypeKind kind = module_->types.get(function().slots[dst.index].type).kind;
        if (!result || !fits(*result, kind)) {
            trap(TrapKind::overflow);
            return;
        }
        write(dst, {.data = *result});
    }

    void execute(const Unary& unary) {
        if (unary.op == UnaryOp::neg) {
            if (const std::optional<Number> operand = read_as<Number>(unary.operand)) {
                write_result(unary.dst, negated(*operand));
            }
        } else if (const std::optional<bool> operand = read_as<bool>(unary.operand)) {
            write(unary.dst, {.data = !*operand});
        }
    }

    void execute(const Binary& binary) {
        const std::optional<Number> lhs = read_as<Number>(binary.lhs);
        const std::optional<Number> rhs = read_as<Number>(binary.rhs);
        if (!lhs || !rhs) {
            return;
        }
        if ((binary.op == BinaryOp::div || binary.op == BinaryOp::rem) && rhs->magnitude == 0) {
            trap(TrapKind::zero_divisor);
            return;
        }
        write_result(binary.dst, calculate(binary.op, *lhs, *rhs));
    }

    void execute(const Compare& compare) {
        using enum CompareOp;
        const Value* lhs = read(compare.lhs);
        const Value* rhs = read(compare.rhs);
        if (lhs == nullptr || rhs == nullptr) {
            return;
        }
        // Bools are compared by eq and ne alone.
        const auto less = [](const Value& a, const Value& b) {
            return is_less(std::get<Number>(a.data), std::get<Number>(b.data));
        };
        bool result = false;
        switch (compare.op) {
            case eq:
                result = *lhs == *rhs;
                break;
            case ne:
                result = *lhs != *rhs;
                break;
            case lt:
                result = less(*lhs, *rhs);
                break;
            case le:
                result = !less(*rhs, *lhs);
                break;
            case gt:
                result = less(*rhs, *lhs);
                break;
            case ge:
                result = !less(*lhs, *rhs);
                break;
        }
        write(compare.dst, {.data = result});
    }

    void execute(const Convert& convert) {
        if (const std::optional<Number> operand = read_as<Number>(convert.operand)) {
            write(convert.dst, {.data = *operand});
        }
    }

    void execute(const CheckIndex& check) {
        const std::optional<std::uint64_t> index = size_in(check.index);
        const std::optional<std::uint64_t> length = size_in(check.length);
        if (index && length && *index >= *length) {
            trap(TrapKind::index);
        }
    }

    void execute(const CheckRange& check) {
        const std::optional<std::uint64_t> lower = size_in(check.lower);
        const std::optional<std::uint64_t> upper = size_in(check.upper);
        const std::optional<std::uint64_t> length = size_in(check.length);
        if (lower && upper && length && (*lower > *upper || *upper > *length)) {
            trap(TrapKind::range);
        }
    }

    void execute(const CheckBound& check) {
        const std::optional<std::uint64_t> offset = size_in(check.offset);
        const std::optional<std::uint64_t> length = size_in(check.length);
        if (offset && length && *offset > *length) {
            trap(check.kind);
        }
    }

    void execute(const CheckBoundary& check) {
        const std::optional<std::uint64_t> offset = size_in(check.offset);
        const Value* value = read(check.text);
        if (!offset || value == nullptr) {
            return;
        }
        const std::string_view bytes = bytes_of(std::get<Text>(value->data));
        if (*offset > bytes.size()) {
            fault(std::format("{} has no offset {}", name_of(check.text), *offset));
        } else if (*offset < bytes.size() && is_continuation(bytes[*offset])) {
            trap(TrapKind::range);
        }
    }

    void execute(const CheckAssert& check) {
        const std::optional<bool> condition = read_as<bool>(check.condition);
        if (condition && !*condition) {
            trap(TrapKind::assertion);
        }
    }

    void execute(const Call& call) {
        if (!has_body(call.callee)) {
            return;
        }
        std::optional<Target> destination;
        if (call.dst) {
            destination = resolve(*call.dst, Use::build);
            if (!destination) {
                return;
            }
        }
        if (std::optional<std::vector<Value>> arguments = take_all(call.arguments)) {
            enter(call.callee, std::move(*arguments), std::move(destination));
        }
    }

    [[nodiscard]] std::optional<std::vector<Value>> take_all(std::span<const SlotId> slots) {
        std::vector<Value> values;
        for (const SlotId slot : slots) {
            std::optional<Value> value = take(slot);
            if (!value) {
                return std::nullopt;
            }
            values.push_back(std::move(*value));
        }
        return values;
    }

    void execute(const CallBuiltin& call) {
        std::optional<Target> dst;
        if (call.dst) {
            dst = resolve(*call.dst, Use::build);
            if (!dst) {
                return;
            }
        }
        std::optional<std::vector<Value>> arguments = take_all(call.arguments);
        if (!arguments) {
            return;
        }
        const std::optional<Value> result = result_of(call, *arguments);
        if (!end_ && dst && result) {
            store(*dst, *result);
        }
    }

    void execute(const FailTest& failure) {
        Failure found{.site = span_, .values = {}};
        if (failure.error) {
            std::optional<Value> error = take(*failure.error);
            if (!error) {
                return;
            }
            found.values.push_back(*error);
            clean(*std::move(error), function().slots[failure.error->index].type);
        }
        frame().failure = std::move(found);
    }

    void record(Failure failure) {
        fakes_.failed(static_cast<std::uint32_t>(failures_.size()));
        failures_.push_back(std::move(failure));
    }

    // ----- Built-ins -----

    // What the built-in gives, or none where it gives nothing or the run ended. It owns the
    // arguments, so it cleans up those that it does not keep.
    [[nodiscard]] std::optional<Value> result_of(const CallBuiltin& call,
                                                 std::vector<Value>& arguments) {
        using enum Builtin;
        switch (call.builtin) {
            case file_open: {
                std::optional<Value> file =
                    fakes_.open(bytes_of(std::get<Text>(arguments[0].data)));
                return file ? chosen(kResultOk, {std::move(*file)}) : error_for(call);
            }
            case file_close:
                return done_if(fakes_.close(std::get<FakeFile>(arguments[0].data)), call);
            case get:
                return element_at(std::get<Window>(arguments[0].data),
                                  std::get<Number>(arguments[1].data).magnitude, call);
            case expect_equal:
                if (arguments[0] != arguments[1]) {
                    record({.site = span_, .values = std::move(arguments)});
                }
                return std::nullopt;
            case expect_error:
                expect_error_of(call);
                return std::nullopt;
            case allocator_heap:
                return allocator(0);
            case vec_new:
                return fakes_.new_vec(std::get<FakeAllocator>(arguments[0].data).provider);
            case vec_clear:
            case vec_push:
            case vec_reserve:
            case vec_push_reserved:
            case vec_allocator:
            case vec_clone:
            case vec_insert:
            case vec_remove:
            case vec_extend:
            case vec_pop:
                return on_vec(call, arguments);
        }
        std::unreachable();
    }

    // Both arguments are read where they are.
    void expect_error_of(const CallBuiltin& call) {
        const Value* actual = find_referent(call.arguments[0], Use::read);
        const Value* expected = find_referent(call.arguments[1], Use::read);
        if (actual == nullptr || expected == nullptr) {
            return;
        }
        const auto& result = std::get<Chosen>(actual->data);
        if (result.case_index == kResultErr && result.payloads[0] == *expected) {
            return;
        }
        std::optional<Value> found = copy_of(*actual);
        std::optional<Value> wanted = found ? copy_of(*expected) : std::nullopt;
        if (wanted) {
            Failure failure{.site = span_, .values = {}};
            failure.values.push_back(std::move(*found));
            failure.values.push_back(std::move(*wanted));
            record(std::move(failure));
        }
    }

    // What the reference in the slot leads to, which must be whole.
    [[nodiscard]] Value* find_referent(SlotId reference, Use use) {
        const Place place{.root = reference, .steps = {{.kind = StepKind::deref}}};
        const std::optional<Target> target = resolve(place, use);
        return target ? find_whole(*target, use, "used") : nullptr;
    }

    // The Vec is what the first argument refers to. allocator and clone only read it.
    [[nodiscard]] std::optional<Value> on_vec(const CallBuiltin& call,
                                              std::vector<Value>& arguments) {
        using enum Builtin;
        const bool reads = call.builtin == vec_allocator || call.builtin == vec_clone;
        Value* value = find_referent(call.arguments[0], reads ? Use::read : Use::take);
        if (value == nullptr) {
            return std::nullopt;
        }
        auto& vec = std::get<FakeVec>(value->data);
        const TypeId reference = function().slots[call.arguments[0].index].type;
        const TypeId element = module_->types.get(module_->types.get(reference).element).element;
        const TypeLayout layout = layouts_.of(element);
        const auto number_at = [&arguments](std::size_t at) {
            return std::get<Number>(arguments[at].data).magnitude;
        };
        switch (call.builtin) {
            case vec_clear:
                for (Value& each : std::exchange(vec.elements, {})) {
                    clean(std::move(each), element);
                }
                return std::nullopt;
            case vec_reserve:
                return done_if(fakes_.reserve(vec, number_at(1), layout), call);
            case vec_push:
                if (!fakes_.reserve(vec, 1, layout)) {
                    clean(std::move(arguments[1]), element);
                    return error_for(call);
                }
                vec.elements.push_back(std::move(arguments[1]));
                return chosen(kResultOk);
            case vec_push_reserved:
                if (vec.elements.size() >= vec.capacity) {
                    trap(TrapKind::no_capacity);
                    return std::nullopt;
                }
                vec.elements.push_back(std::move(arguments[1]));
                return chosen(kResultOk);
            case vec_allocator:
                return allocator(vec.provider);
            case vec_clone:
                return clone_of(vec, arguments[1], layout, call);
            case vec_insert:
                return insert_into(vec, number_at(1), arguments[2], element, call);
            case vec_remove:
                return remove_from(vec, number_at(1));
            case vec_extend:
                return extend_by(vec, std::get<Window>(arguments[1].data), layout, call);
            case vec_pop: {
                if (vec.elements.empty()) {
                    return chosen(kOptionNone);
                }
                Value last = std::move(vec.elements.back());
                vec.elements.pop_back();
                return chosen(kOptionSome, {std::move(last)});
            }
            case file_open:
            case file_close:
            case get:
            case expect_equal:
            case expect_error:
            case allocator_heap:
            case vec_new:
                break;  // none is on a Vec
        }
        std::unreachable();
    }

    [[nodiscard]] std::optional<Value> clone_of(const FakeVec& vec, const Value& through,
                                                const TypeLayout& layout, const CallBuiltin& call) {
        std::vector<Value> elements;
        for (const Value& element : vec.elements) {
            std::optional<Value> copied = copy_of(element);
            if (!copied) {
                return std::nullopt;
            }
            elements.push_back(std::move(*copied));
        }
        std::optional<Value> made = fakes_.clone_vec(
            std::move(elements), std::get<FakeAllocator>(through.data).provider, layout);
        return made ? std::optional{chosen(kResultOk, {std::move(*made)})} : error_for(call);
    }

    // The index is checked before any memory is asked for.
    [[nodiscard]] std::optional<Value> insert_into(FakeVec& vec, std::uint64_t index, Value& value,
                                                   TypeId element, const CallBuiltin& call) {
        if (index > vec.elements.size()) {
            trap(TrapKind::index);
            return std::nullopt;
        }
        if (!fakes_.reserve(vec, 1, layouts_.of(element))) {
            clean(std::move(value), element);
            return error_for(call);
        }
        vec.elements.insert(vec.elements.begin() + static_cast<std::ptrdiff_t>(index),
                            std::move(value));
        return chosen(kResultOk);
    }

    [[nodiscard]] std::optional<Value> remove_from(FakeVec& vec, std::uint64_t index) {
        if (index >= vec.elements.size()) {
            trap(TrapKind::index);
            return std::nullopt;
        }
        const auto at = vec.elements.begin() + static_cast<std::ptrdiff_t>(index);
        Value removed = std::move(*at);
        vec.elements.erase(at);
        return removed;
    }

    // The elements are copied before the Vec grows.
    [[nodiscard]] std::optional<Value> extend_by(FakeVec& vec, const Window& window,
                                                 const TypeLayout& layout,
                                                 const CallBuiltin& call) {
        std::vector<Value> copies;
        for (std::uint64_t index = 0; index < window.length; ++index) {
            std::optional<Value> copied = copy_element(window, index, call.arguments[1]);
            if (!copied) {
                return std::nullopt;
            }
            copies.push_back(std::move(*copied));
        }
        if (!fakes_.reserve(vec, copies.size(), layout)) {
            return error_for(call);
        }
        std::ranges::move(copies, std::back_inserter(vec.elements));
        return chosen(kResultOk);
    }

    // A copy of the element of a view at an index before its length. The view is in the slot.
    [[nodiscard]] std::optional<Value> copy_element(const Window& window, std::uint64_t index,
                                                    SlotId viewed) {
        const Place place{.root = viewed, .steps = {}};
        Target target{.place = &place, .at = window.base, .root_length = 0};
        target.at.path.push_back({.index = window.offset + index});
        const Value* element = find_whole(target, Use::read, "read");
        return element != nullptr ? copy_of(*element) : std::nullopt;
    }

    // The Option of an element of a view.
    [[nodiscard]] std::optional<Value> element_at(const Window& window, std::uint64_t index,
                                                  const CallBuiltin& call) {
        if (index >= window.length) {
            return chosen(kOptionNone);
        }
        std::optional<Value> made = copy_element(window, index, call.arguments[0]);
        return made ? std::optional{chosen(kOptionSome, {std::move(*made)})} : std::nullopt;
    }

    [[nodiscard]] std::optional<Value> done_if(bool succeeds, const CallBuiltin& call) {
        return succeeds ? std::optional{chosen(kResultOk)} : error_for(call);
    }

    // The error of a Result destination. No program names a case of IoError or AllocError, so it is
    // the first.
    [[nodiscard]] std::optional<Value> error_for(const CallBuiltin& call) {
        const TypeId type = call.dst
                                .transform([this](const Place& dst) {
                                    return type_of(*module_, function(), dst).value_or(TypeId{});
                                })
                                .value_or(TypeId{});
        const Enum& result = module_->enums[module_->types.get(type).enumeration.index];
        Value error = chosen(0);
        if (!is_of(*module_, error, result.cases[kResultErr].payloads[0])) {
            fault(std::format("the error type of {} has no first case without payloads",
                              to_string(call.builtin)));
            return std::nullopt;
        }
        return chosen(kResultErr, {std::move(error)});
    }

    // ----- Terminators -----

    void finish(std::monostate /*none*/) { fault("a block has no terminator"); }

    void finish(const Jump& jump) { go_to(jump.target); }

    void finish(const Branch& branch) {
        if (const std::optional<bool> condition = read_as<bool>(branch.condition)) {
            go_to(*condition ? branch.on_true : branch.on_false);
        }
    }

    void finish(const CaseTest& test) {
        const std::optional<Target> target = resolve(test.place, Use::read);
        const Value* value = target ? find_held(*target, Use::read, "tested") : nullptr;
        if (value == nullptr) {
            return;
        }
        const bool matches = std::get<Chosen>(value->data).case_index == test.case_index;
        go_to(matches ? test.on_match : test.on_other);
    }

    void finish(const Return& /*end*/) {
        const std::optional<SlotId> result = function().result;
        for (std::uint32_t at = 0; at < frame().slots.size(); ++at) {
            if (SlotId{at} != result &&
                holds_owner(value_in(SlotId{at}), function().slots[at].type)) {
                fault(std::format("the function returns while {} holds a value",
                                  name_of(SlotId{at})));
                return;
            }
        }
        if (result && !is_whole(value_in(*result))) {
            fault("the function returns without a result");
            return;
        }
        Value value = result ? std::move(value_in(*result)) : Value{};
        // A view of a slot of the function may outlive it, and finds nothing there.
        for (const std::shared_ptr<Storage>& slot : frame().slots) {
            slot->value = Value{};
        }
        if (std::optional<Failure> failure = std::move(frame().failure)) {
            record(*std::move(failure));
        }
        const std::optional<Target> destination = std::move(frame().destination);
        frames_.pop_back();
        if (frames_.empty()) {
            stop(std::move(value));
        } else if (destination) {
            store(*destination, std::move(value));
        }
    }

    void finish(const Unreachable& /*end*/) { fault("unreachable is reached"); }

    const Module* module_;
    CleanupMemo cleanup_;
    Layouts layouts_;
    std::uint64_t steps_;  // that are left
    std::uint32_t depth_;
    std::vector<Frame> frames_;
    std::map<GlobalId, std::shared_ptr<Storage>> globals_;  // those that were used
    Fakes fakes_;
    std::vector<Failure> failures_;
    Span span_{};  // of what runs
    std::optional<End> end_;
};

[[nodiscard]] Outcome refused(FunctionId function, std::string message) {
    return {.end = Fault{.message = std::move(message), .function = function}, .events = {}};
}

}  // namespace

// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so copying one copies its parts
ValueData::ValueData(const ValueData& other) = default;

ValueData& ValueData::operator=(const ValueData& other) { return *this = ValueData{other}; }

// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so comparing two compares their parts
bool operator==(const Parts& a, const Parts& b) = default;
// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so comparing two compares their parts
bool operator==(const Chosen& a, const Chosen& b) = default;

// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so comparing two compares their parts
bool operator==(const FakeVec& a, const FakeVec& b) {
    return a.resource == b.resource && a.capacity == b.capacity && a.provider == b.provider &&
           a.elements == b.elements;
}

// NOLINTNEXTLINE(misc-no-recursion): a value holds values, so comparing two compares their parts
bool operator==(const Value& a, const Value& b) = default;

Value number(std::uint64_t magnitude, bool negative) {
    return {.data = signed_number(magnitude, negative)};
}

Value text(std::string bytes) {
    const std::uint64_t length = bytes.size();
    return {.data = Text{.bytes = std::make_shared<const std::string>(std::move(bytes)),
                         .offset = 0,
                         .length = length}};
}

Value parts(std::vector<Value> values) { return {.data = Parts{std::move(values)}}; }

Value chosen(std::uint32_t case_index, std::vector<Value> payloads) {
    return {.data = Chosen{.case_index = case_index, .payloads = std::move(payloads), .set = true}};
}

std::shared_ptr<Storage> store(Value value) {
    return std::make_shared<Storage>(Storage{.value = std::move(value)});
}

Value reference_to(std::shared_ptr<Storage> storage) {
    return {.data = Reference{{.storage = std::move(storage), .path = {}}}};
}

Value view_of(std::shared_ptr<Storage> storage) {
    const std::uint64_t length = parts_of(storage->value).size();
    return {.data = Window{.base = {.storage = std::move(storage), .path = {}},
                           .offset = 0,
                           .length = length}};
}

Outcome run(const Module& module, FunctionId function, std::vector<Value> arguments,
            const Script& script, const Limits& limits) {
    if (const std::vector<Problem> problems = verify(module); !problems.empty()) {
        return refused(function,
                       std::format("the module does not verify: {}", problems.front().message));
    }
    if (function.index >= module.functions.size()) {
        return refused(function, "there is no such function");
    }
    if (module.functions[function.index].blocks.empty()) {
        return refused(function,
                       std::format("{} has no body", module.functions[function.index].name));
    }
    if (!are_arguments(module, module.functions[function.index], arguments)) {
        return refused(function, "the arguments are not of the types of the parameters");
    }
    Fakes fakes{script, arguments};
    return Machine{module, limits, std::move(fakes)}.run(function, std::move(arguments));
}

}  // namespace nex::ir::eval
