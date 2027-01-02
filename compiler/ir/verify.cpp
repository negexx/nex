// The checks of a module, in three stages: the types, declarations and globals; the slots and
// signatures of the functions; and their blocks. Each stage reads what the one before found sound.
#include "ir/c_signature.hpp"
#include "ir/ir.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir {
namespace {

[[nodiscard]] bool fits(Integer value, TypeKind kind) noexcept {
    if (!is_integer(kind)) {
        return false;
    }
    const std::uint64_t all = std::numeric_limits<std::uint64_t>::max() >> (64 - bit_width(kind));
    if (!is_signed(kind)) {
        return value.magnitude <= all && (!value.negative || value.magnitude == 0);
    }
    const std::uint64_t most = all >> 1U;
    return value.magnitude <= (value.negative ? most + 1 : most);
}

// Whether every value of one integer kind is a value of the other.
[[nodiscard]] constexpr bool holds_all(TypeKind target, TypeKind source) noexcept {
    if (!is_integer(target) || !is_integer(source)) {
        return false;
    }
    if (is_signed(target) == is_signed(source)) {
        return bit_width(target) >= bit_width(source);
    }
    return is_signed(target) && bit_width(target) > bit_width(source);
}

[[nodiscard]] constexpr bool has_element(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == array || kind == view || kind == view_mut || kind == reference || kind == vec;
}

[[nodiscard]] std::uint64_t saturated_sum(std::uint64_t a, std::uint64_t b) noexcept {
    return a > std::numeric_limits<std::uint64_t>::max() - b
               ? std::numeric_limits<std::uint64_t>::max()
               : a + b;
}

// The types, structs, enums, constants and globals.
class Declarations {
public:
    Declarations(const Module& module, std::vector<Problem>& problems)
        : module_{&module}, problems_{&problems} {}

    void check() {
        check_types();
        check_members();
        if (problems_->empty()) {
            check_by_value();
        }
        if (problems_->empty()) {
            check_constants();
        }
        if (problems_->empty()) {
            check_globals();
        }
    }

private:
    void fail(std::string message) { problems_->push_back({.message = std::move(message)}); }

    [[nodiscard]] bool known(TypeId type) const noexcept {
        return type.index < module_->types.size();
    }

    // An element type is made before the type that has it, so that no type is its own element.
    void check_types() {
        for (std::uint32_t at = 0; at < module_->types.size(); ++at) {
            const Type& type = module_->types.get({at});
            const bool element = !has_element(type.kind) || type.element.index < at;
            const bool structure =
                type.kind != TypeKind::structure || type.structure.index < module_->structs.size();
            const bool enumeration = type.kind != TypeKind::enumeration ||
                                     type.enumeration.index < module_->enums.size();
            if (!element || !structure || !enumeration) {
                fail(std::format("type {} names what is not there", at));
            }
        }
    }

    void check_members() {
        for (const Struct& one : module_->structs) {
            for (const Field& field : one.fields) {
                if (!known(field.type)) {
                    fail(std::format("struct {}: field {} has no type", one.name, field.name));
                }
            }
        }
        for (const Enum& one : module_->enums) {
            for (const Case& each : one.cases) {
                if (!std::ranges::all_of(each.payloads,
                                         [this](TypeId type) { return known(type); })) {
                    fail(std::format("enum {}: case {} has no type", one.name, each.name));
                }
            }
        }
    }

    // The types that a value of the type holds by value. A view, a reference and a Vec hold
    // theirs elsewhere.
    [[nodiscard]] std::vector<TypeId> by_value(const Type& type) const {
        std::vector<TypeId> parts;
        if (type.kind == TypeKind::array) {
            parts.push_back(type.element);
        } else if (type.kind == TypeKind::structure) {
            for (const Field& field : module_->structs[type.structure.index].fields) {
                parts.push_back(field.type);
            }
        } else if (type.kind == TypeKind::enumeration) {
            for (const Case& one : module_->enums[type.enumeration.index].cases) {
                parts.append_range(one.payloads);
            }
        }
        return parts;
    }

    // A walk in depth with its own stack. A type that is met while it is open holds itself.
    void check_by_value() {
        enum class Seen : std::uint8_t { no, open, done };

        struct Open {
            TypeId type{};
            std::vector<TypeId> parts;
            std::size_t next{};
        };

        std::vector<Seen> seen(module_->types.size(), Seen::no);
        std::vector<Open> open;
        const auto enter = [&](TypeId type) {
            seen[type.index] = Seen::open;
            open.push_back({.type = type, .parts = by_value(module_->types.get(type)), .next = 0});
        };
        for (std::uint32_t at = 0; at < module_->types.size(); ++at) {
            if (seen[at] == Seen::no) {
                enter({at});
            }
            while (!open.empty()) {
                Open& top = open.back();
                if (top.next == top.parts.size()) {
                    seen[top.type.index] = Seen::done;
                    open.pop_back();
                    continue;
                }
                const TypeId part = top.parts[top.next++];
                if (seen[part.index] == Seen::open) {
                    fail(std::format("type {} holds itself by value", part.index));
                    return;
                }
                if (seen[part.index] == Seen::no) {
                    enter(part);
                }
            }
        }
    }

    // A part comes before its constant, so one pass in order counts the elements of every array.
    void check_constants() {
        lengths_.assign(module_->constants.size(), std::nullopt);
        for (std::uint32_t at = 0; at < module_->constants.size(); ++at) {
            const Constant& constant = module_->constants[at];
            const auto before = [at](ConstantId part) { return part.index < at; };
            bool ordered = true;
            if (const auto* made = std::get_if<StructConstant>(&constant.value)) {
                ordered = std::ranges::all_of(made->fields, before);
            } else if (const auto* chosen = std::get_if<CaseConstant>(&constant.value)) {
                ordered = std::ranges::all_of(chosen->payloads, before);
            } else if (const auto* array = std::get_if<ArrayConstant>(&constant.value)) {
                ordered = std::ranges::all_of(array->parts, before, &ArrayPart::value);
                if (ordered) {
                    count_elements(at, *array);
                }
            }
            if (!ordered) {
                fail(std::format("constant {} has a part that is not before it", at));
            }
        }
    }

    void count_elements(std::uint32_t at, const ArrayConstant& array) {
        std::uint64_t length = 0;
        for (const ArrayPart& part : array.parts) {
            if (part.spread && !lengths_[part.value.index]) {
                fail(std::format("constant {} spreads what is no array", at));
                return;
            }
            length =
                saturated_sum(length, part.spread ? lengths_[part.value.index].value_or(0) : 1);
        }
        lengths_[at] = length;
    }

    // What a constant must be: a value of the type, or, of a spread, an array of such values.
    struct Want {
        ConstantId constant{};
        TypeId type{};
        bool elements{};
    };

    // Each pair is checked once, however many constants share it.
    void check_globals() {
        std::set<std::tuple<ConstantId, TypeId, bool>> seen;
        std::vector<Want> left;
        for (const Global& global : module_->globals) {
            if (!known(global.type) || global.value.index >= module_->constants.size()) {
                fail(std::format("global {} names what is not there", global.name));
                continue;
            }
            left.assign({{.constant = global.value, .type = global.type}});
            while (!left.empty()) {
                const Want want = left.back();
                left.pop_back();
                if (!seen.emplace(want.constant, want.type, want.elements).second) {
                    continue;
                }
                if (!matches(want, left)) {
                    fail(std::format("global {}: its value is not of its type", global.name));
                    break;
                }
            }
        }
    }

    // Whether the constant itself fits; its parts are added to what is left to check.
    [[nodiscard]] bool matches(const Want& want, std::vector<Want>& left) const {
        const Constant& constant = module_->constants[want.constant.index];
        if (want.elements) {
            const auto* array = std::get_if<ArrayConstant>(&constant.value);
            if (array != nullptr) {
                add_parts(*array, want.type, left);
            }
            return array != nullptr;
        }
        const Type& type = module_->types.get(want.type);
        if (const auto* number = std::get_if<Integer>(&constant.value)) {
            return fits(*number, type.kind);
        }
        if (std::holds_alternative<bool>(constant.value)) {
            return type.kind == TypeKind::boolean;
        }
        if (std::holds_alternative<std::string>(constant.value)) {
            return type.kind == TypeKind::str;
        }
        if (const auto* array = std::get_if<ArrayConstant>(&constant.value)) {
            if (type.kind != TypeKind::array || lengths_[want.constant.index] != type.length) {
                return false;
            }
            add_parts(*array, type.element, left);
            return true;
        }
        if (const auto* made = std::get_if<StructConstant>(&constant.value)) {
            if (type.kind != TypeKind::structure) {
                return false;
            }
            const std::vector<Field>& fields = module_->structs[type.structure.index].fields;
            if (made->fields.size() != fields.size()) {
                return false;
            }
            for (std::size_t at = 0; at < fields.size(); ++at) {
                left.push_back({.constant = made->fields[at], .type = fields[at].type});
            }
            return true;
        }
        const auto& chosen = std::get<CaseConstant>(constant.value);
        if (type.kind != TypeKind::enumeration) {
            return false;
        }
        const std::vector<Case>& cases = module_->enums[type.enumeration.index].cases;
        if (chosen.case_index >= cases.size() ||
            chosen.payloads.size() != cases[chosen.case_index].payloads.size()) {
            return false;
        }
        for (std::size_t at = 0; at < chosen.payloads.size(); ++at) {
            left.push_back(
                {.constant = chosen.payloads[at], .type = cases[chosen.case_index].payloads[at]});
        }
        return true;
    }

    static void add_parts(const ArrayConstant& array, TypeId element, std::vector<Want>& left) {
        for (const ArrayPart& part : array.parts) {
            left.push_back({.constant = part.value, .type = element, .elements = part.spread});
        }
    }

    const Module* module_;
    std::vector<Problem>* problems_;
    // The elements of each array constant; none for the others.
    std::vector<std::optional<std::uint64_t>> lengths_;
};

void check_signature(const Module& module, FunctionId id, std::vector<Problem>& problems) {
    const Function& function = module.functions[id.index];
    const auto fail = [&](std::string_view why) {
        problems.push_back({.function = id, .message = std::format("{}: {}", function.name, why)});
    };
    const auto known = [&module](TypeId type) { return type.index < module.types.size(); };
    const auto there = [&function](SlotId slot) { return slot.index < function.slots.size(); };
    if (!known(function.result_type) || !std::ranges::all_of(function.slots, known, &Slot::type)) {
        fail("a type is not there");
        return;
    }
    if (!std::ranges::all_of(function.parameters, there)) {
        fail("a parameter is not there");
    }
    const bool gives = !function.blocks.empty() &&
                       module.types.get(function.result_type).kind != TypeKind::void_type;
    if (function.result.has_value() != gives) {
        fail("there is a result slot exactly where a body gives a value");
    } else if (gives && (!there(*function.result) ||
                         function.slots[function.result->index].type != function.result_type)) {
        fail("the result slot is not of the result type");
    }
}

// The function of a drop block takes a reference to the struct and gives nothing. The signatures
// must be sound.
void check_drops(const Module& module, std::vector<Problem>& problems) {
    for (std::uint32_t at = 0; at < module.structs.size(); ++at) {
        const Struct& one = module.structs[at];
        if (!one.drop) {
            continue;
        }
        const auto fail = [&](std::string_view why) {
            problems.push_back({.message = std::format("struct {}: {}", one.name, why)});
        };
        if (one.drop->index >= module.functions.size()) {
            fail("its drop function is not there");
            continue;
        }
        const Function& function = module.functions[one.drop->index];
        const auto takes_self = [&] {
            if (function.parameters.size() != 1) {
                return false;
            }
            const Type& type =
                module.types.get(function.slots[function.parameters.front().index].type);
            if (type.kind != TypeKind::reference) {
                return false;
            }
            const Type& self = module.types.get(type.element);
            return self.kind == TypeKind::structure && self.structure == StructId{at};
        };
        if (function.test || !takes_self() ||
            module.types.get(function.result_type).kind != TypeKind::void_type) {
            fail("its drop function does not take a reference to it and give nothing");
        }
    }
}

// A program starts with the entry, which takes nothing and gives nothing, an i32 or a Result with
// no value. The signatures must be sound.
void check_entry(const Module& module, std::vector<Problem>& problems) {
    if (!module.entry) {
        return;
    }
    const FunctionId id = *module.entry;
    if (id.index >= module.functions.size()) {
        problems.push_back({.message = "the entry is not there"});
        return;
    }
    const Function& function = module.functions[id.index];
    const auto fail = [&](std::string_view why) {
        problems.push_back({.function = id, .message = std::format("{}: {}", function.name, why)});
    };
    if (function.test) {
        fail("the entry is a test");
    }
    if (!function.parameters.empty()) {
        fail("the entry has a parameter");
    }
    const Type& result = module.types.get(function.result_type);
    // The IR does not mark a Result, so this goes by its shape; lowering lets no other enum here.
    const auto no_value = [&module](EnumId id_of) {
        const std::vector<Case>& cases = module.enums[id_of.index].cases;
        return cases.size() == 2 && cases[kResultOk].payloads.empty() &&
               cases[kResultErr].payloads.size() <= 1;  // none for an error of void
    };
    if (result.kind != TypeKind::void_type && result.kind != TypeKind::i32 &&
        (result.kind != TypeKind::enumeration || !no_value(result.enumeration))) {
        fail("the entry gives no status");
    }
}

// C calls a function by a name that it can take and by a signature that it has. The signatures of
// the functions must be sound.
void check_exports(const Module& module, std::vector<Problem>& problems) {
    if (module.entry && !module.exports.empty()) {
        problems.push_back({.message = "a module with an entry has exports"});
    }
    const auto is_c_name = [](std::string_view name) {
        constexpr std::string_view kDigits{"0123456789"};
        constexpr std::string_view kLetters{"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"};
        return !is_reserved_c_name(name) && !kDigits.contains(name.front()) &&
               std::ranges::all_of(name, [&](char c) {
                   return c == '_' || kDigits.contains(c) || kLetters.contains(c);
               });
    };
    std::set<std::string_view> names;
    for (const Export& one : module.exports) {
        const auto fail = [&](std::string_view why) {
            problems.push_back({.message = std::format("the export {}: {}", one.name, why)});
        };
        if (!is_c_name(one.name)) {
            fail("C cannot call a function by the name");
        } else if (!names.insert(one.name).second) {
            fail("another export has the name");
        }
        if (const auto signature = c_signature(module, one); !signature) {
            fail(signature.error());
        } else if (module.functions[one.function.index].test) {
            fail("the function is a test");
        }
    }
}

// The blocks of one function. Each instruction reports its first fault only.
class Body {
public:
    Body(const Module& module, FunctionId id, CleanupMemo& cleanup, std::vector<Problem>& problems)
        : module_{&module}, function_{&module.functions[id.index]}, id_{id}, cleanup_{&cleanup},
          problems_{&problems} {}

    void check() {
        for (std::uint32_t at = 0; at < function_->blocks.size(); ++at) {
            block_ = BlockId{at};
            const Block& block = function_->blocks[at];
            for (const Instruction& instruction : block.instructions) {
                failed_ = false;
                std::visit([this](const auto& data) { check(data); }, instruction.data);
            }
            failed_ = false;
            std::visit([this](const auto& end) { check_end(end); }, block.terminator);
        }
    }

private:
    void fail(std::string_view word, std::string_view why) {
        if (!failed_) {
            problems_->push_back(
                {.function = id_, .block = block_, .message = std::format("{}: {}", word, why)});
            failed_ = true;
        }
    }

    void require(bool holds, std::string_view word, std::string_view why) {
        if (!holds) {
            fail(word, why);
        }
    }

    [[nodiscard]] std::optional<TypeId> place(std::string_view word, const Place& at) {
        const std::expected<TypeId, std::string> type = type_of(*module_, *function_, at);
        if (!type) {
            fail(word, type.error());
            return std::nullopt;
        }
        return *type;
    }

    [[nodiscard]] std::optional<TypeId> slot(std::string_view word, SlotId of) {
        return place(word, {.root = of, .steps = {}});
    }

    // The type of a place that is written to, moved out of or borrowed for writing: none of a
    // global, and none through an element of a View.
    [[nodiscard]] std::optional<TypeId> written(std::string_view word, const Place& at) {
        const std::optional<TypeId> type = place(word, at);
        if (!type) {
            return std::nullopt;
        }
        const auto* root = std::get_if<SlotId>(&at.root);
        if (root == nullptr) {
            fail(word, "a global is read only");
            return std::nullopt;
        }
        TypeId from = function_->slots[root->index].type;
        for (const Step& step : at.steps) {
            if (step.kind == StepKind::element && kind(from) == TypeKind::view) {
                fail(word, "the elements of a View are read only");
                return std::nullopt;
            }
            from = type_of_step(*module_, *function_, from, step).value_or(from);
        }
        return type;
    }

    [[nodiscard]] const Type& data(TypeId type) const noexcept { return module_->types.get(type); }

    [[nodiscard]] TypeKind kind(TypeId type) const noexcept { return data(type).kind; }

    // Whether the slot is there and of the kind.
    void require_slot(SlotId of, TypeKind wanted, std::string_view word, std::string_view why) {
        const std::optional<TypeId> type = slot(word, of);
        if (type) {
            require(kind(*type) == wanted, word, why);
        }
    }

    void check(const Const& made) {
        const std::optional<TypeId> dst = slot("const", made.dst);
        if (!dst) {
            return;
        }
        bool suits = false;
        if (const auto* number = std::get_if<Integer>(&made.value)) {
            suits = fits(*number, kind(*dst));
        } else if (std::holds_alternative<bool>(made.value)) {
            suits = kind(*dst) == TypeKind::boolean;
        } else {
            suits = kind(*dst) == TypeKind::str;
        }
        require(suits, "const", "the value is not of the type");
    }

    void check(const Copy& copy) {
        const std::optional<TypeId> dst = written("copy", copy.dst);
        const std::optional<TypeId> source = place("copy", copy.source);
        if (dst && source) {
            require(*dst == *source, "copy", "the types differ");
            require(!cleanup_->needs(*source), "copy", "a value with cleanup is moved, not copied");
        }
    }

    void check(const Move& move) {
        const std::optional<TypeId> dst = written("move", move.dst);
        const std::optional<TypeId> source = written("move", move.source);
        if (dst && source) {
            require(*dst == *source, "move", "the types differ");
        }
    }

    void check(const Unary& unary) {
        const std::string_view word = unary.op == UnaryOp::neg ? "neg" : "not";
        const std::optional<TypeId> dst = slot(word, unary.dst);
        const std::optional<TypeId> operand = slot(word, unary.operand);
        if (!dst || !operand) {
            return;
        }
        require(*dst == *operand, word, "the types differ");
        require(unary.op == UnaryOp::neg ? is_signed(kind(*dst)) : kind(*dst) == TypeKind::boolean,
                word, "the operator does not take the type");
    }

    void check(const Binary& binary) {
        const std::string_view word = to_string(binary.op);
        const std::optional<TypeId> dst = slot(word, binary.dst);
        const std::optional<TypeId> lhs = slot(word, binary.lhs);
        const std::optional<TypeId> rhs = slot(word, binary.rhs);
        if (dst && lhs && rhs) {
            require(*dst == *lhs && *dst == *rhs, word, "the types differ");
            require(is_integer(kind(*dst)), word, "the operands are not integers");
        }
    }

    void check(const Compare& compare) {
        const std::string_view word = to_string(compare.op);
        const std::optional<TypeId> dst = slot(word, compare.dst);
        const std::optional<TypeId> lhs = slot(word, compare.lhs);
        const std::optional<TypeId> rhs = slot(word, compare.rhs);
        if (!dst || !lhs || !rhs) {
            return;
        }
        const bool equality = compare.op == CompareOp::eq || compare.op == CompareOp::ne;
        require(kind(*dst) == TypeKind::boolean, word, "the result is not a bool");
        require(*lhs == *rhs, word, "the operands differ");
        require(is_integer(kind(*lhs)) || (equality && kind(*lhs) == TypeKind::boolean), word,
                "the operator does not take the type");
    }

    void check(const Convert& convert) {
        const std::optional<TypeId> dst = slot("convert", convert.dst);
        const std::optional<TypeId> operand = slot("convert", convert.operand);
        if (dst && operand) {
            require(holds_all(kind(*dst), kind(*operand)), "convert",
                    "the target does not hold every value of the source");
        }
    }

    void check(const Ref& ref) {
        const std::optional<TypeId> dst = slot("ref", ref.dst);
        const std::optional<TypeId> source = place("ref", ref.source);
        if (dst && source) {
            require(kind(*dst) == TypeKind::reference && data(*dst).element == *source, "ref",
                    "the slot is not a reference to the type of the place");
        }
    }

    // Whether a view of the type to can be formed of a value of the type from.
    [[nodiscard]] bool views(TypeId to, TypeId from) const noexcept {
        using enum TypeKind;
        const Type& target = data(to);
        const Type& source = data(from);
        if (target.kind == str) {
            return source.kind == str || source.kind == string;
        }
        if (target.kind != view && target.kind != view_mut) {
            return false;
        }
        // A ViewMut does not become a View.
        const bool owner = source.kind == array || source.kind == vec;
        return (owner || source.kind == target.kind) && source.element == target.element;
    }

    void check(const View& view) {
        const std::optional<TypeId> dst = slot("view", view.dst);
        const bool exclusive = dst && kind(*dst) == TypeKind::view_mut;
        const std::optional<TypeId> source =
            exclusive ? written("view", view.source) : place("view", view.source);
        if (dst && source) {
            require(views(*dst, *source), "view", "there is no such view of the place");
        }
    }

    void check(const Subview& cut) {
        using enum TypeKind;
        const std::optional<TypeId> dst = slot("subview", cut.dst);
        const std::optional<TypeId> base = slot("subview", cut.base);
        require_slot(cut.lower, usize, "subview", "a bound is not a usize");
        require_slot(cut.upper, usize, "subview", "a bound is not a usize");
        if (dst && base) {
            const TypeKind of = kind(*base);
            require(*dst == *base &&
                        (of == TypeKind::view || of == TypeKind::view_mut || of == TypeKind::str),
                    "subview", "the base is not a view of the type of the result");
        }
    }

    void check(const Len& len) {
        using enum TypeKind;
        require_slot(len.dst, usize, "len", "the result is not a usize");
        const std::optional<TypeId> source = place("len", len.source);
        if (source) {
            const TypeKind of = kind(*source);
            require(of == array || of == TypeKind::view || of == view_mut || of == vec ||
                        of == str || of == string,
                    "len", "the place has no length");
        }
    }

    void require_sizes(std::string_view word, std::initializer_list<SlotId> slots) {
        for (const SlotId one : slots) {
            require_slot(one, TypeKind::usize, word, "an operand is not a usize");
        }
    }

    void check(const CheckIndex& check) {
        require_sizes("check_index", {check.index, check.length});
    }

    void check(const CheckRange& check) {
        require_sizes("check_range", {check.lower, check.upper, check.length});
    }

    void check(const CheckBound& check) {
        require(check.kind == TrapKind::index || check.kind == TrapKind::range, "check_bound",
                "a bound traps index or range");
        require_sizes("check_bound", {check.offset, check.length});
    }

    void check(const CheckBoundary& check) {
        require_slot(check.text, TypeKind::str, "check_boundary", "the text is not a str");
        require_sizes("check_boundary", {check.offset});
    }

    void check(const CheckAssert& check) {
        require_slot(check.condition, TypeKind::boolean, "check_assert",
                     "the condition is not a bool");
    }

    // Whether the parts are there, none is a spread, and they are of the types in order.
    void require_parts(const std::vector<Operand>& parts, const std::vector<TypeId>& types) {
        require(parts.size() == types.size(), "aggregate", "the number of parts differs");
        for (std::size_t at = 0; at < std::min(parts.size(), types.size()); ++at) {
            require(!parts[at].spread, "aggregate", "only an array takes a spread");
            const std::optional<TypeId> part = slot("aggregate", parts[at].value);
            if (part) {
                require(*part == types[at], "aggregate", "a part is of another type");
            }
        }
    }

    void require_elements(const std::vector<Operand>& parts, const Type& array) {
        std::uint64_t length = 0;
        for (const Operand& operand : parts) {
            const std::optional<TypeId> part = slot("aggregate", operand.value);
            if (!part) {
                return;
            }
            if (!operand.spread) {
                require(*part == array.element, "aggregate", "an element is of another type");
                length = saturated_sum(length, 1);
            } else if (kind(*part) == TypeKind::array && data(*part).element == array.element) {
                length = saturated_sum(length, data(*part).length);
            } else {
                fail("aggregate", "a spread is not an array of the element type");
                return;
            }
        }
        require(length == array.length, "aggregate", "the number of elements differs");
    }

    void check(const Aggregate& made) {
        const std::optional<TypeId> dst = written("aggregate", made.dst);
        if (!dst) {
            return;
        }
        const Type& type = data(*dst);
        require(made.case_index.has_value() == (type.kind == TypeKind::enumeration), "aggregate",
                "a case is named for an enum alone");
        if (type.kind == TypeKind::structure) {
            std::vector<TypeId> fields;
            for (const Field& field : module_->structs[type.structure.index].fields) {
                fields.push_back(field.type);
            }
            require_parts(made.parts, fields);
        } else if (type.kind == TypeKind::array) {
            require_elements(made.parts, type);
        } else if (type.kind == TypeKind::enumeration && made.case_index) {
            const std::vector<Case>& cases = module_->enums[type.enumeration.index].cases;
            if (made.case_index.value_or(0) >= cases.size()) {
                fail("aggregate", "there is no such case");
                return;
            }
            require_parts(made.parts, cases[made.case_index.value_or(0)].payloads);
        } else {
            fail("aggregate", "the type is not built of parts");
        }
    }

    // The types of the arguments; none where one is not there.
    [[nodiscard]] std::optional<std::vector<TypeId>>
    argument_types(std::string_view word, const std::vector<SlotId>& arguments) {
        std::vector<TypeId> types;
        for (const SlotId argument : arguments) {
            const std::optional<TypeId> type = slot(word, argument);
            if (!type) {
                return std::nullopt;
            }
            types.push_back(*type);
        }
        return types;
    }

    void check(const Call& call) {
        if (call.callee.index >= module_->functions.size()) {
            fail("call", "there is no such function");
            return;
        }
        const Function& callee = module_->functions[call.callee.index];
        const std::optional<std::vector<TypeId>> arguments = argument_types("call", call.arguments);
        std::vector<TypeId> parameters;
        parameters.reserve(callee.parameters.size());
        for (const SlotId parameter : callee.parameters) {
            parameters.push_back(callee.slots[parameter.index].type);
        }
        if (arguments) {
            require(*arguments == parameters, "call", "the arguments are not the parameters");
        }
        const bool gives = kind(callee.result_type) != TypeKind::void_type;
        require(call.dst.has_value() == gives, "call",
                "there is a destination exactly where the callee gives a value");
        if (call.dst) {
            const std::optional<TypeId> dst = written("call", *call.dst);
            if (dst) {
                require(*dst == callee.result_type, "call", "the destination is of another type");
            }
        }
    }

    // The enum of a type that is one with two cases, as an Option and a Result are.
    [[nodiscard]] const Enum* two_cases(std::optional<TypeId> type) const noexcept {
        if (!type || kind(*type) != TypeKind::enumeration) {
            return nullptr;
        }
        const Enum& of = module_->enums[data(*type).enumeration.index];
        return of.cases.size() == 2 ? &of : nullptr;
    }

    // Whether the type is a Result whose ok holds these.
    [[nodiscard]] bool is_result(std::optional<TypeId> type, const std::vector<TypeId>& ok) const {
        const Enum* of = two_cases(type);
        return of != nullptr && of->cases[kResultOk].payloads == ok &&
               of->cases[kResultErr].payloads.size() == 1;
    }

    // Whether the type is an Option of the element.
    [[nodiscard]] bool is_option(std::optional<TypeId> type, TypeId element) const {
        const Enum* of = two_cases(type);
        return of != nullptr && of->cases[kOptionSome].payloads == std::vector{element} &&
               of->cases[kOptionNone].payloads.empty();
    }

    // The element of a reference to a Vec; none for any other type.
    [[nodiscard]] std::optional<TypeId> borrowed_element(TypeId type) const noexcept {
        if (kind(type) != TypeKind::reference || kind(data(type).element) != TypeKind::vec) {
            return std::nullopt;
        }
        return data(data(type).element).element;
    }

    [[nodiscard]] static std::size_t argument_count(Builtin builtin) noexcept {
        using enum Builtin;
        switch (builtin) {
            case allocator_heap:
                return 0;
            case file_open:
            case file_close:
            case vec_clear:
            case vec_new:
            case vec_allocator:
            case vec_pop:
                return 1;
            case vec_push:
            case vec_reserve:
            case vec_push_reserved:
            case vec_clone:
            case vec_remove:
            case vec_extend:
            case get:
            case expect_equal:
            case expect_error:
                return 2;
            case vec_insert:
                return 3;
        }
        std::unreachable();
    }

    // Whether it is a View of elements of the type, which a copy of them needs to have no cleanup.
    [[nodiscard]] bool copyable_view(TypeId type, std::optional<TypeId> element) const {
        return kind(type) == TypeKind::view && data(type).element == element &&
               !cleanup_->needs(data(type).element);
    }

    [[nodiscard]] bool arguments_suit(Builtin builtin, const std::vector<TypeId>& of) const {
        using enum Builtin;
        if (of.size() != argument_count(builtin)) {
            return false;
        }
        switch (builtin) {
            case file_open:
                return kind(of[0]) == TypeKind::str;
            case file_close:
                return kind(of[0]) == TypeKind::file;
            case vec_clear:
                return borrowed_element(of[0]).has_value();
            case vec_push:
            case vec_push_reserved:
                return borrowed_element(of[0]) == of[1];
            case vec_reserve:
                return borrowed_element(of[0]) && kind(of[1]) == TypeKind::usize;
            // get copies the element, which one with cleanup does not allow.
            case get:
                return (kind(of[0]) == TypeKind::view || kind(of[0]) == TypeKind::view_mut) &&
                       !cleanup_->needs(data(of[0]).element) && kind(of[1]) == TypeKind::usize;
            case expect_equal:
                return of[0] == of[1] &&
                       (is_integer(kind(of[0])) || kind(of[0]) == TypeKind::boolean);
            case expect_error: {
                if (kind(of[0]) != TypeKind::reference || kind(of[1]) != TypeKind::reference) {
                    return false;
                }
                const Enum* result = two_cases(data(of[0]).element);
                return result != nullptr &&
                       result->cases[kResultErr].payloads == std::vector{data(of[1]).element};
            }
            case allocator_heap:
                return true;
            case vec_new:
                return kind(of[0]) == TypeKind::allocator;
            case vec_allocator:
            case vec_pop:
                return borrowed_element(of[0]).has_value();
            case vec_clone: {
                const std::optional<TypeId> element = borrowed_element(of[0]);
                return element && !cleanup_->needs(*element) && kind(of[1]) == TypeKind::allocator;
            }
            case vec_insert:
                return borrowed_element(of[0]) == of[2] && kind(of[1]) == TypeKind::usize;
            case vec_remove:
                return borrowed_element(of[0]) && kind(of[1]) == TypeKind::usize;
            case vec_extend: {
                const std::optional<TypeId> element = borrowed_element(of[0]);
                return element && copyable_view(of[1], element);
            }
        }
        std::unreachable();
    }

    // The arguments are of the right types already.
    [[nodiscard]] bool destination_suits(Builtin builtin, std::optional<TypeId> dst,
                                         const std::vector<TypeId>& of) const {
        using enum Builtin;
        switch (builtin) {
            case file_open: {
                const Enum* result = two_cases(dst);
                return result != nullptr && result->cases[kResultOk].payloads.size() == 1 &&
                       kind(result->cases[kResultOk].payloads[0]) == TypeKind::file &&
                       result->cases[kResultErr].payloads.size() == 1;
            }
            case file_close:
            case vec_push:
            case vec_reserve:
            case vec_insert:
            case vec_extend:
                return is_result(dst, {});
            case allocator_heap:
            case vec_allocator:
                return dst && kind(*dst) == TypeKind::allocator;
            case vec_new:
                return dst && kind(*dst) == TypeKind::vec;
            case vec_clone:
                return is_result(dst, {data(of[0]).element});
            case vec_remove:
                return dst == borrowed_element(of[0]);
            case vec_pop:
                return is_option(dst, data(data(of[0]).element).element);
            case get:
                return is_option(dst, data(of[0]).element);
            case vec_clear:
            case vec_push_reserved:
            case expect_equal:
            case expect_error:
                return !dst;
        }
        std::unreachable();
    }

    void check(const CallBuiltin& call) {
        const std::optional<std::vector<TypeId>> arguments =
            argument_types("call_builtin", call.arguments);
        const std::optional<TypeId> dst =
            call.dst ? written("call_builtin", *call.dst) : std::nullopt;
        if (!arguments || (call.dst && !dst)) {
            return;
        }
        if (!arguments_suit(call.builtin, *arguments)) {
            fail("call_builtin",
                 std::format("the arguments do not suit {}", to_string(call.builtin)));
            return;
        }
        require(destination_suits(call.builtin, dst, *arguments), "call_builtin",
                "the destination does not suit");
    }

    // Whether the type is of an enum that has the case.
    void require_case(std::string_view word, std::optional<TypeId> type, std::uint32_t case_index) {
        if (type) {
            require(kind(*type) == TypeKind::enumeration &&
                        case_index < module_->enums[data(*type).enumeration.index].cases.size(),
                    word, "there is no such case");
        }
    }

    void check(const SetCase& set) {
        require_case("set_case", written("set_case", set.dst), set.case_index);
    }

    void check(const Drop& drop) {
        const std::optional<TypeId> type = written("drop", drop.place);
        if (type) {
            require(cleanup_->needs(*type), "drop", "the type has nothing to clean up");
        }
    }

    void check(const FailTest& failure) {
        require(function_->test, "fail_test", "this is not a test");
        require(!failure.error || slot("fail_test", *failure.error).has_value(), "fail_test",
                "no such slot");
    }

    void require_block(std::string_view word, BlockId target) {
        require(target.index < function_->blocks.size(), word, "there is no such block");
    }

    void check_end(std::monostate /*none*/) { fail("block", "there is no terminator"); }

    void check_end(const Jump& jump) { require_block("jump", jump.target); }

    void check_end(const Branch& branch) {
        require_slot(branch.condition, TypeKind::boolean, "branch", "the condition is not a bool");
        require_block("branch", branch.on_true);
        require_block("branch", branch.on_false);
    }

    void check_end(const CaseTest& test) {
        require_case("case_test", place("case_test", test.place), test.case_index);
        require_block("case_test", test.on_match);
        require_block("case_test", test.on_other);
    }

    void check_end(const Return& /*end*/) {}

    void check_end(const Unreachable& /*end*/) {}

    const Module* module_;
    const Function* function_;
    FunctionId id_;
    CleanupMemo* cleanup_;
    std::vector<Problem>* problems_;
    BlockId block_{};
    bool failed_{};  // the instruction has reported
};

}  // namespace

std::vector<Problem> verify(const Module& module) {
    std::vector<Problem> problems;
    Declarations{module, problems}.check();
    if (!problems.empty()) {
        return problems;
    }
    for (std::uint32_t at = 0; at < module.functions.size(); ++at) {
        check_signature(module, {at}, problems);
    }
    if (problems.empty()) {
        check_drops(module, problems);
        check_entry(module, problems);
        check_exports(module, problems);
    }
    if (!problems.empty()) {
        return problems;
    }
    CleanupMemo cleanup{module};
    for (std::uint32_t at = 0; at < module.functions.size(); ++at) {
        Body{module, {at}, cleanup, problems}.check();
    }
    return problems;
}

}  // namespace nex::ir
