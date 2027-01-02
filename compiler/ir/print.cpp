// The text of a module. Nothing in it follows from the order in which types or constants were
// made: types are spelled out, and a constant that is used twice is numbered where it is met.
#include "ir/ir.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir {
namespace {

[[nodiscard]] constexpr std::string_view scalar_word(TypeKind kind) noexcept {
    using enum TypeKind;
    switch (kind) {
        case void_type:
            return "void";
        case boolean:
            return "bool";
        case i8:
            return "i8";
        case i16:
            return "i16";
        case i32:
            return "i32";
        case i64:
            return "i64";
        case u8:
            return "u8";
        case u16:
            return "u16";
        case u32:
            return "u32";
        case u64:
            return "u64";
        case isize:
            return "isize";
        case usize:
            return "usize";
        case str:
            return "str";
        case string:
            return "String";
        case file:
            return "File";
        case allocator:
            return "Allocator";
        case array:
        case view:
        case view_mut:
        case reference:
        case vec:
        case structure:
        case enumeration:
            return "";
    }
    std::unreachable();
}

[[nodiscard]] std::string quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (byte < 0x20 || byte == 0x7F) {
            out += std::format("\\x{:02x}", byte);
        } else {
            out += c;
        }
    }
    return out + "\"";
}

[[nodiscard]] std::string integer_text(Integer value) {
    return std::format("{}{}", value.negative ? "-" : "", value.magnitude);
}

[[nodiscard]] std::string slot_name(SlotId slot) { return std::format("%{}", slot.index); }

[[nodiscard]] std::string block_name(BlockId block) { return std::format("b{}", block.index); }

[[nodiscard]] std::string slot_list(const std::vector<SlotId>& slots) {
    std::string out;
    for (const SlotId slot : slots) {
        out += std::format("{}{}", out.empty() ? "" : ", ", slot_name(slot));
    }
    return out;
}

// A constant and the type it is read at.
struct Typed {
    ConstantId constant{};
    TypeId type{};
};

// The text of a constant before one of its parts, and the part.
struct Piece {
    std::string before;
    Typed part{};
};

// The text of a constant, cut where its parts go.
struct Cut {
    std::vector<Piece> parts;
    std::string last;
};

class Printer {
public:
    explicit Printer(const Module& module) : module_{&module} {}

    [[nodiscard]] std::string text() {
        std::string out;
        for (const Struct& one : module_->structs) {
            out += struct_line(one);
        }
        for (const Enum& one : module_->enums) {
            out += enum_line(one);
        }
        append_globals(out);
        for (const Export& one : module_->exports) {
            out += std::format("export {} = {}\n", one.name,
                               module_->functions[one.function.index].name);
        }
        for (const Function& function : module_->functions) {
            append_function(out, function);
        }
        return out;
    }

private:
    // An element type was made before the type that has it, so the loop ends.
    [[nodiscard]] std::string type_name(TypeId id) const {
        std::string before;
        std::string after;
        while (true) {
            const Type& type = module_->types.get(id);
            switch (type.kind) {
                case TypeKind::array:
                    before += '[';
                    after.insert(0, std::format("; {}]", type.length));
                    break;
                case TypeKind::view:
                    before += "View<";
                    after.insert(0, ">");
                    break;
                case TypeKind::view_mut:
                    before += "ViewMut<";
                    after.insert(0, ">");
                    break;
                case TypeKind::vec:
                    before += "Vec<";
                    after.insert(0, ">");
                    break;
                case TypeKind::reference:
                    before += '&';
                    break;
                case TypeKind::structure:
                    return std::format("{}{}{}", before,
                                       module_->structs[type.structure.index].name, after);
                case TypeKind::enumeration:
                    return std::format("{}{}{}", before,
                                       module_->enums[type.enumeration.index].name, after);
                default:
                    return std::format("{}{}{}", before, scalar_word(type.kind), after);
            }
            id = type.element;
        }
    }

    [[nodiscard]] std::string type_list(const std::vector<TypeId>& types) const {
        std::string out;
        for (const TypeId type : types) {
            out += std::format("{}{}", out.empty() ? "" : ", ", type_name(type));
        }
        return out;
    }

    [[nodiscard]] std::string struct_line(const Struct& one) const {
        std::string fields;
        for (const Field& field : one.fields) {
            fields += std::format("{}{}: {}", fields.empty() ? " " : ", ", field.name,
                                  type_name(field.type));
        }
        const std::string drop =
            one.drop ? std::format(" drop {}", module_->functions[one.drop->index].name) : "";
        return std::format("struct {} {{{}{}}}{}\n", one.name, fields, fields.empty() ? "" : " ",
                           drop);
    }

    [[nodiscard]] std::string enum_line(const Enum& one) const {
        std::string cases;
        for (const Case& each : one.cases) {
            cases += std::format("{}{}", cases.empty() ? " " : ", ", each.name);
            if (!each.payloads.empty()) {
                cases += std::format("({})", type_list(each.payloads));
            }
        }
        return std::format("enum {} {{{}{}}}\n", one.name, cases, cases.empty() ? "" : " ");
    }

    [[nodiscard]] Cut cut(Typed of) const {
        const Constant& constant = module_->constants[of.constant.index];
        const Type& type = module_->types.get(of.type);
        if (const auto* number = std::get_if<Integer>(&constant.value)) {
            return {.parts = {}, .last = integer_text(*number)};
        }
        if (const auto* truth = std::get_if<bool>(&constant.value)) {
            return {.parts = {}, .last = std::format("{}", *truth)};
        }
        if (const auto* text = std::get_if<std::string>(&constant.value)) {
            return {.parts = {}, .last = quoted(*text)};
        }
        if (const auto* array = std::get_if<ArrayConstant>(&constant.value)) {
            return cut_array(*array, of.type);
        }
        if (const auto* made = std::get_if<StructConstant>(&constant.value)) {
            return cut_struct(*made, type);
        }
        return cut_case(std::get<CaseConstant>(constant.value), type);
    }

    [[nodiscard]] Cut cut_array(const ArrayConstant& array, TypeId type) const {
        const TypeId element = module_->types.get(type).element;
        std::vector<Piece> parts;
        for (const ArrayPart& part : array.parts) {
            std::string before = parts.empty() ? "[" : ", ";
            before += part.spread ? ".." : "";
            // A spread source is read at the array's own type: its elements are the same.
            parts.push_back(
                {.before = std::move(before),
                 .part = {.constant = part.value, .type = part.spread ? type : element}});
        }
        std::string last = parts.empty() ? "[]" : "]";
        return {.parts = std::move(parts), .last = std::move(last)};
    }

    [[nodiscard]] Cut cut_struct(const StructConstant& made, const Type& type) const {
        std::vector<Piece> parts;
        const Struct& declared = module_->structs[type.structure.index];
        for (std::size_t at = 0; at < made.fields.size(); ++at) {
            const Field& field = declared.fields[at];
            parts.push_back({.before = at == 0
                                           ? std::format("{} {{ {}: ", declared.name, field.name)
                                           : std::format(", {}: ", field.name),
                             .part = {.constant = made.fields[at], .type = field.type}});
        }
        std::string last = parts.empty() ? std::format("{} {{}}", declared.name) : " }";
        return {.parts = std::move(parts), .last = std::move(last)};
    }

    [[nodiscard]] Cut cut_case(const CaseConstant& made, const Type& type) const {
        std::vector<Piece> parts;
        const Enum& declared = module_->enums[type.enumeration.index];
        const Case& chosen = declared.cases[made.case_index];
        const std::string name = std::format("{}.{}", declared.name, chosen.name);
        parts.reserve(made.payloads.size());
        for (std::size_t at = 0; at < made.payloads.size(); ++at) {
            parts.push_back({.before = at == 0 ? name + "(" : std::string{", "},
                             .part = {.constant = made.payloads[at], .type = chosen.payloads[at]}});
        }
        std::string last = parts.empty() ? name : std::string{")"};
        return {.parts = std::move(parts), .last = std::move(last)};
    }

    // Written with a stack of its own: the text left to write, the next on top. A part that has a
    // number is written by it.
    [[nodiscard]] std::string constant_text(Typed of) const {
        std::string out;
        std::vector<std::variant<std::string, Typed>> left;
        const auto open = [this, &left](Typed whole) {
            Cut made = cut(whole);
            left.emplace_back(std::move(made.last));
            for (std::size_t at = made.parts.size(); at > 0; --at) {
                left.emplace_back(made.parts[at - 1].part);
                left.emplace_back(std::move(made.parts[at - 1].before));
            }
        };
        open(of);
        while (!left.empty()) {
            const std::variant<std::string, Typed> next = std::move(left.back());
            left.pop_back();
            if (const auto* text = std::get_if<std::string>(&next)) {
                out += *text;
                continue;
            }
            const Typed part = std::get<Typed>(next);
            if (const auto number = numbers_.find(part.constant); number != numbers_.end()) {
                const auto [constant, at] = *number;
                out += std::format("#{}", at);
            } else {
                open(part);
            }
        }
        return out;
    }

    // The texts, and the constants that have parts, that are used more than once, in the order in
    // which a walk over the globals leaves them, so that each comes after those that it uses.
    [[nodiscard]] std::vector<Typed> shared_constants() const {
        std::map<ConstantId, std::uint32_t> uses;
        std::vector<Typed> left_order;

        struct Visit {
            Typed of{};
            bool leaving{};
        };

        std::vector<Visit> stack;
        for (std::size_t at = module_->globals.size(); at > 0; --at) {
            const Global& global = module_->globals[at - 1];
            stack.push_back({.of = {.constant = global.value, .type = global.type}});
        }
        while (!stack.empty()) {
            const Visit visit = stack.back();
            stack.pop_back();
            if (visit.leaving) {
                left_order.push_back(visit.of);
                continue;
            }
            if (++uses[visit.of.constant] > 1) {
                continue;
            }
            const Cut made = cut(visit.of);
            const Constant& constant = module_->constants[visit.of.constant.index];
            if (made.parts.empty() && !std::holds_alternative<std::string>(constant.value)) {
                continue;
            }
            stack.push_back({.of = visit.of, .leaving = true});
            for (std::size_t at = made.parts.size(); at > 0; --at) {
                stack.push_back({.of = made.parts[at - 1].part});
            }
        }
        std::erase_if(left_order, [&uses](const Typed& of) { return uses[of.constant] == 1; });
        return left_order;
    }

    void append_globals(std::string& out) {
        for (const Typed& of : shared_constants()) {
            const std::size_t number = numbers_.size();
            out += std::format("const #{} = {}\n", number, constant_text(of));
            numbers_.emplace(of.constant, number);
        }
        for (const Global& global : module_->globals) {
            const auto found = numbers_.find(global.value);
            std::string value;
            if (found != numbers_.end()) {
                const auto [constant, number] = *found;
                value = std::format("#{}", number);
            } else {
                value = constant_text({.constant = global.value, .type = global.type});
            }
            out += std::format("global @{}: {} = {}\n", global.name, type_name(global.type), value);
        }
    }

    [[nodiscard]] std::string place_name(const Place& place) const {
        std::string out;
        TypeId type{};
        if (const auto* slot = std::get_if<SlotId>(&place.root)) {
            out = slot_name(*slot);
            type = function_->slots[slot->index].type;
        } else {
            const Global& global = module_->globals[std::get<GlobalId>(place.root).index];
            out = '@';
            out += global.name;
            type = global.type;
        }
        for (const Step& step : place.steps) {
            const Type& data = module_->types.get(type);
            switch (step.kind) {
                case StepKind::deref:
                    out += ".*";
                    break;
                case StepKind::field:
                    out += '.';
                    out += module_->structs[data.structure.index].fields[step.index].name;
                    break;
                case StepKind::element:
                    out += std::format("[{}]", slot_name(step.subscript));
                    break;
                case StepKind::payload:
                    out += std::format(
                        ".{}.{}", module_->enums[data.enumeration.index].cases[step.index].name,
                        step.position);
                    break;
            }
            type = type_of_step(*module_, *function_, type, step).value_or(type);
        }
        return out;
    }

    // The enum of a place of an enum type.
    [[nodiscard]] const Enum& enum_of(const Place& place) const {
        const TypeId type = type_of(*module_, *function_, place).value_or(TypeId{});
        return module_->enums[module_->types.get(type).enumeration.index];
    }

    [[nodiscard]] static std::string text_of(const Const& made) {
        std::string value;
        if (const auto* number = std::get_if<Integer>(&made.value)) {
            value = integer_text(*number);
        } else if (const auto* truth = std::get_if<bool>(&made.value)) {
            value = std::format("{}", *truth);
        } else {
            value = quoted(std::get<std::string>(made.value));
        }
        return std::format("{} = const {}", slot_name(made.dst), value);
    }

    [[nodiscard]] std::string text_of(const Copy& copy) const {
        return std::format("{} = copy {}", place_name(copy.dst), place_name(copy.source));
    }

    [[nodiscard]] std::string text_of(const Move& move) const {
        return std::format("{} = move {}", place_name(move.dst), place_name(move.source));
    }

    [[nodiscard]] static std::string text_of(const Unary& unary) {
        return std::format("{} = {} {}", slot_name(unary.dst),
                           unary.op == UnaryOp::neg ? "neg" : "not", slot_name(unary.operand));
    }

    [[nodiscard]] static std::string text_of(const Binary& binary) {
        return std::format("{} = {} {}, {}", slot_name(binary.dst), to_string(binary.op),
                           slot_name(binary.lhs), slot_name(binary.rhs));
    }

    [[nodiscard]] static std::string text_of(const Compare& compare) {
        return std::format("{} = {} {}, {}", slot_name(compare.dst), to_string(compare.op),
                           slot_name(compare.lhs), slot_name(compare.rhs));
    }

    [[nodiscard]] static std::string text_of(const Convert& convert) {
        return std::format("{} = convert {}", slot_name(convert.dst), slot_name(convert.operand));
    }

    [[nodiscard]] std::string text_of(const Ref& ref) const {
        return std::format("{} = ref {}", slot_name(ref.dst), place_name(ref.source));
    }

    [[nodiscard]] std::string text_of(const View& view) const {
        return std::format("{} = view {}", slot_name(view.dst), place_name(view.source));
    }

    [[nodiscard]] static std::string text_of(const Subview& view) {
        return std::format("{} = subview {}[{}..{}]", slot_name(view.dst), slot_name(view.base),
                           slot_name(view.lower), slot_name(view.upper));
    }

    [[nodiscard]] std::string text_of(const Len& len) const {
        return std::format("{} = len {}", slot_name(len.dst), place_name(len.source));
    }

    [[nodiscard]] static std::string text_of(const CheckIndex& check) {
        return std::format("check_index {}, {}", slot_name(check.index), slot_name(check.length));
    }

    [[nodiscard]] static std::string text_of(const CheckRange& check) {
        return std::format("check_range {}, {}, {}", slot_name(check.lower), slot_name(check.upper),
                           slot_name(check.length));
    }

    [[nodiscard]] static std::string text_of(const CheckBound& check) {
        return std::format("check_bound {} {}, {}",
                           check.kind == TrapKind::index ? "index" : "range",
                           slot_name(check.offset), slot_name(check.length));
    }

    [[nodiscard]] static std::string text_of(const CheckBoundary& check) {
        return std::format("check_boundary {}, {}", slot_name(check.text), slot_name(check.offset));
    }

    [[nodiscard]] static std::string text_of(const CheckAssert& check) {
        return std::format("check_assert {}", slot_name(check.condition));
    }

    [[nodiscard]] std::string text_of(const Aggregate& made) const {
        const TypeId type = type_of(*module_, *function_, made.dst).value_or(TypeId{});
        const Type& data = module_->types.get(type);
        std::string parts;
        for (std::size_t at = 0; at < made.parts.size(); ++at) {
            parts += at == 0 ? "" : ", ";
            if (data.kind == TypeKind::structure) {
                parts += module_->structs[data.structure.index].fields[at].name;
                parts += ": ";
            }
            parts += made.parts[at].spread ? ".." : "";
            parts += slot_name(made.parts[at].value);
        }
        std::string what;
        if (data.kind == TypeKind::structure) {
            what = std::format("{} {{ {} }}", type_name(type), parts);
        } else if (data.kind == TypeKind::array) {
            what = std::format("[{}]", parts);
        } else {
            const Case& chosen =
                module_->enums[data.enumeration.index].cases[made.case_index.value_or(0)];
            what = std::format("{}.{}", type_name(type), chosen.name);
            if (!made.parts.empty()) {
                what += std::format("({})", parts);
            }
        }
        return std::format("{} = aggregate {}", place_name(made.dst), what);
    }

    // "place = ", where the instruction has a destination.
    [[nodiscard]] std::string into(const std::optional<Place>& dst) const {
        return dst ? place_name(*dst) + " = " : std::string{};
    }

    [[nodiscard]] std::string text_of(const Call& call) const {
        return std::format("{}call {}({})", into(call.dst),
                           module_->functions[call.callee.index].name, slot_list(call.arguments));
    }

    [[nodiscard]] std::string text_of(const CallBuiltin& call) const {
        return std::format("{}call_builtin {}({})", into(call.dst), to_string(call.builtin),
                           slot_list(call.arguments));
    }

    [[nodiscard]] std::string text_of(const SetCase& set) const {
        return std::format("set_case {} .{}", place_name(set.dst),
                           enum_of(set.dst).cases[set.case_index].name);
    }

    [[nodiscard]] std::string text_of(const Drop& drop) const {
        return std::format("drop {}", place_name(drop.place));
    }

    [[nodiscard]] static std::string text_of(const FailTest& fail) {
        return fail.error ? std::format("fail_test {}", slot_name(*fail.error))
                          : std::string{"fail_test"};
    }

    [[nodiscard]] std::string terminator_text(const Terminator& end) const {
        if (const auto* jump = std::get_if<Jump>(&end)) {
            return std::format("jump {}", block_name(jump->target));
        }
        if (const auto* branch = std::get_if<Branch>(&end)) {
            return std::format("branch {}, {}, {}", slot_name(branch->condition),
                               block_name(branch->on_true), block_name(branch->on_false));
        }
        if (const auto* test = std::get_if<CaseTest>(&end)) {
            return std::format("case_test {} .{}, {}, {}", place_name(test->place),
                               enum_of(test->place).cases[test->case_index].name,
                               block_name(test->on_match), block_name(test->on_other));
        }
        if (std::holds_alternative<Return>(end)) {
            return "return";
        }
        return std::holds_alternative<Unreachable>(end) ? "unreachable" : "<no terminator>";
    }

    void append_function(std::string& out, const Function& function) {
        function_ = &function;
        out += function.test
                   ? std::format("test {}", function.name)
                   : std::format("fn {}({}) -> {}", function.name, slot_list(function.parameters),
                                 type_name(function.result_type));
        out += function.blocks.empty() ? " (no body)\n" : "\n";
        for (std::uint32_t at = 0; at < function.slots.size(); ++at) {
            const Slot& slot = function.slots[at];
            out += std::format("  {} {}{}{}: {}\n",
                               function.result == SlotId{at} ? "result" : "slot", slot_name({at}),
                               slot.name.empty() ? "" : " ", slot.name, type_name(slot.type));
        }
        for (std::uint32_t at = 0; at < function.blocks.size(); ++at) {
            const Block& block = function.blocks[at];
            out += std::format("{}:\n", block_name({at}));
            for (const Instruction& instruction : block.instructions) {
                // A default capture: some overloads are static and use no member.
                const std::string line =
                    std::visit([&](const auto& data) { return text_of(data); }, instruction.data);
                out += std::format("  {}\n", line);
            }
            out += std::format("  {}\n", terminator_text(block.terminator));
        }
    }

    const Module* module_;
    const Function* function_{};  // the one being written
    std::map<ConstantId, std::size_t> numbers_;
};

}  // namespace

std::string print(const Module& module) { return Printer{module}.text(); }

}  // namespace nex::ir
