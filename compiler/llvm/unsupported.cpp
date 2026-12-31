// What of a module has IR but no native code (slice 10). It must name everything that emit would
// refuse in a module from the lowering, so it goes by the types of what a function uses: a String
// anywhere in one is enough.
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"
#include "llvm/native.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

// The most bytes of the slots of one function, which are all on the stack.
constexpr std::uint64_t kMostSlotBytes = std::uint64_t{512} << 20U;

// What is not supported, in words; none where all is.
using Found = std::optional<std::string>;

// Calls visit with each type that a value of the type holds or leads to. A String is not supported
// whatever it holds, and an Allocator holds nothing.
void for_each_part(const ir::Module& module, const ir::Type& type, const auto& visit) {
    using enum ir::TypeKind;
    switch (type.kind) {
        case array:
        case view:
        case view_mut:
        case reference:
        case vec:
            visit(type.element);
            break;
        case structure:
            std::ranges::for_each(module.structs[type.structure.index].fields, visit,
                                  &ir::Field::type);
            break;
        case enumeration:
            for (const ir::Case& one : module.enums[type.enumeration.index].cases) {
                std::ranges::for_each(one.payloads, visit);
            }
            break;
        default:
            break;
    }
}

// What a type is not supported for by itself.
[[nodiscard]] Found own_lack(ir::TypeKind kind, const ir::TypeLayout& layout) {
    if (kind == ir::TypeKind::string) {
        return "a String";
    }
    if (layout.too_large || layout.size > kMostObjectBytes) {
        return std::format("a value larger than {} bytes", kMostObjectBytes);
    }
    return std::nullopt;
}

// The same for every type of a module, with what it gets from its parts. It goes from each part to
// the types that hold it, so it neither calls itself nor walks a type twice.
[[nodiscard]] std::vector<Found> lacks_of(const ir::Module& module, const ir::Layouts& layouts) {
    std::vector<Found> lacks(module.types.size());
    std::vector<std::vector<ir::TypeId>> holders(module.types.size());
    std::vector<ir::TypeId> left;
    for (std::uint32_t at = 0; at < lacks.size(); ++at) {
        const ir::TypeId id{at};
        const ir::Type& type = module.types.get(id);
        for_each_part(module, type, [&](ir::TypeId part) { holders[part.index].push_back(id); });
        lacks[at] = own_lack(type.kind, layouts.of(id));
        if (lacks[at]) {
            left.push_back(id);
        }
    }
    while (!left.empty()) {
        const ir::TypeId part = left.back();
        left.pop_back();
        for (const ir::TypeId holder : holders[part.index]) {
            if (!lacks[holder.index]) {
                lacks[holder.index] = lacks[part.index];
                left.push_back(holder);
            }
        }
    }
    return lacks;
}

// Where in the source the first of what is found is.
struct At {
    Span span{};
    std::string what;
};

// Keeps the first by its place in the source. Of two that begin at one place the inner one comes
// first, as it is evaluated first.
void offer(std::optional<At>& first, Span span, Found what) {
    if (what && (!first || std::tuple{span.begin, span.end} <
                               std::tuple{first->span.begin, first->span.end})) {
        first = At{.span = span, .what = *std::move(what)};
    }
}

// The operations of a Vec that have no native code yet.
[[nodiscard]] Found not_emitted(ir::Builtin builtin) {
    using enum ir::Builtin;
    switch (builtin) {
        case vec_clear:
            return "Vec.clear";
        case vec_push:
            return "Vec.push";
        case vec_reserve:
            return "Vec.reserve";
        case vec_push_reserved:
            return "Vec.push_reserved";
        case vec_clone:
            return "Vec.clone";
        case vec_insert:
            return "Vec.insert";
        case vec_remove:
            return "Vec.remove";
        case vec_extend:
            return "Vec.extend";
        case vec_pop:
            return "Vec.pop";
        default:
            return std::nullopt;
    }
}

class Check {
public:
    explicit Check(const ir::Module& module)
        : module_{&module}, layouts_{module}, lacks_{lacks_of(module, layouts_)} {}

    // The first thing of the function that is not supported. Its signature comes first in the
    // source, and what has no place of its own there is reported at the whole function.
    [[nodiscard]] std::optional<At> first_of(const ir::Function& function) const {
        if (Found found = in_signature(function)) {
            return At{.span = function.span, .what = *std::move(found)};
        }
        std::optional<At> first = in_body(function);
        if (!first) {
            offer(first, function.span, in_slots(function));
        }
        return first;
    }

private:
    [[nodiscard]] Found of_type(ir::TypeId type) const { return lacks_[type.index]; }

    [[nodiscard]] Found of(const ir::Function& function, ir::SlotId slot) const {
        return of_type(function.slots[slot.index].type);
    }

    // The type of a constant is that of its expanded value, so its size needs no expansion.
    [[nodiscard]] Found of_global(ir::GlobalId global) const {
        const ir::TypeId type = module_->globals[global.index].type;
        const ir::TypeLayout layout = layouts_.of(type);
        if (layout.too_large || layout.size > kMostConstantBytes) {
            return std::format("a constant larger than {} bytes", kMostConstantBytes);
        }
        return of_type(type);
    }

    // What a step leads to is a part of the type of the root.
    [[nodiscard]] Found of(const ir::Function& function, const ir::Place& place) const {
        if (const auto* slot = std::get_if<ir::SlotId>(&place.root)) {
            return of(function, *slot);
        }
        return of_global(std::get<ir::GlobalId>(place.root));
    }

    [[nodiscard]] Found of(const ir::Function& function,
                           const std::optional<ir::Place>& place) const {
        return place ? of(function, *place) : std::nullopt;
    }

    [[nodiscard]] Found of(const ir::Function& function,
                           const std::vector<ir::SlotId>& slots) const {
        for (const ir::SlotId slot : slots) {
            if (Found found = of(function, slot)) {
                return found;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] Found of(const ir::Function& function,
                           const std::vector<ir::Operand>& parts) const {
        for (const ir::Operand& part : parts) {
            if (Found found = of(function, part.value)) {
                return found;
            }
        }
        return std::nullopt;
    }

    // What an instruction reads or writes that can be of an unsupported type. Its other operands
    // are scalars and str. The source comes first, so that a constant is named as one.
    [[nodiscard]] Found in_operands(const ir::Function& function, const auto& data) const {
        Found found;
        const auto look = [&](const auto& operand) {
            if (!found) {
                found = of(function, operand);
            }
        };
        if constexpr (requires { data.source; }) {
            look(data.source);
        }
        if constexpr (requires { data.dst; }) {
            look(data.dst);
        }
        if constexpr (requires { data.place; }) {
            look(data.place);
        }
        if constexpr (requires { data.arguments; }) {
            look(data.arguments);
        }
        if constexpr (requires { data.parts; }) {
            look(data.parts);
        }
        return found;
    }

    [[nodiscard]] Found in_instruction(const ir::Function& function,
                                       const ir::InstructionData& data) const {
        Found found = std::visit([&](const auto& one) { return in_operands(function, one); }, data);
        if (found) {
            return found;
        }
        if (std::holds_alternative<ir::FailTest>(data)) {
            return "a test that fails by an error";
        }
        const auto* call = std::get_if<ir::CallBuiltin>(&data);
        if (call != nullptr && call->builtin == ir::Builtin::expect_equal) {
            return "expect.equal";
        }
        if (call != nullptr && call->builtin == ir::Builtin::expect_error) {
            return "expect.error";
        }
        return call != nullptr ? not_emitted(call->builtin) : std::nullopt;
    }

    [[nodiscard]] Found in_signature(const ir::Function& function) const {
        if (Found found = of(function, function.parameters)) {
            return found;
        }
        return of_type(function.result_type);
    }

    [[nodiscard]] std::optional<At> in_body(const ir::Function& function) const {
        std::optional<At> first;
        for (const ir::Block& block : function.blocks) {
            for (const ir::Instruction& instruction : block.instructions) {
                offer(first, instruction.span, in_instruction(function, instruction.data));
            }
            if (const auto* test = std::get_if<ir::CaseTest>(&block.terminator)) {
                offer(first, block.terminator_span, of(function, test->place));
            }
        }
        return first;
    }

    // A slot that no instruction names, such as one of code on no path, and all of them together.
    [[nodiscard]] Found in_slots(const ir::Function& function) const {
        std::uint64_t bytes = 0;
        for (const ir::Slot& slot : function.slots) {
            if (Found found = of_type(slot.type)) {
                return found;
            }
            // No size here is too large, so the sum cannot wrap before it is past the limit.
            bytes = std::min(bytes + layouts_.of(slot.type).size, kMostSlotBytes + 1);
        }
        if (bytes > kMostSlotBytes) {
            return std::format("a function with more than {} bytes of local values",
                               kMostSlotBytes);
        }
        return std::nullopt;
    }

    const ir::Module* module_;
    ir::Layouts layouts_;
    std::vector<Found> lacks_;  // by TypeId
};

}  // namespace

std::vector<Diagnostic> unsupported(const ir::Module& module) {
    const Check check{module};
    std::vector<Diagnostic> found;
    for (const ir::Function& function : module.functions) {
        // One without a body has its report from the lowering.
        if (function.blocks.empty()) {
            continue;
        }
        if (const std::optional<At> first = check.first_of(function)) {
            found.push_back(
                {.code = kNotSupported,
                 .severity = Severity::error,
                 .message = std::format("{} is not supported in native code yet: a limit of this "
                                        "compiler, not a rule of the language",
                                        first->what),
                 .primary = first->span,
                 .related = {},
                 .help = std::nullopt});
        }
    }
    return found;
}

}  // namespace nex::native
