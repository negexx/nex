// The sizes, alignments and offsets of the types of a module.
#include "ir/layout.hpp"

#include "ir/ir.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::ir {
namespace {

constexpr std::uint32_t kPointer = 8;

// A number of bytes that stays at the greatest number once it does not fit.
struct Bytes {
    std::uint64_t count{};
    bool too_large{};
};

constexpr Bytes kTooLarge = {.count = std::numeric_limits<std::uint64_t>::max(), .too_large = true};

[[nodiscard]] constexpr Bytes plus(Bytes a, Bytes b) noexcept {
    if (a.too_large || b.too_large || b.count > kTooLarge.count - a.count) {
        return kTooLarge;
    }
    return {.count = a.count + b.count, .too_large = false};
}

// None of what is too large is nothing.
[[nodiscard]] constexpr Bytes times(Bytes each, std::uint64_t number) noexcept {
    if (number == 0) {
        return {};
    }
    if (each.too_large || each.count > kTooLarge.count / number) {
        return kTooLarge;
    }
    return {.count = each.count * number, .too_large = false};
}

[[nodiscard]] constexpr Bytes round_up(Bytes bytes, std::uint32_t align) noexcept {
    const std::uint64_t past = bytes.count % align;
    return plus(bytes, {.count = past == 0 ? 0 : align - past, .too_large = false});
}

[[nodiscard]] constexpr Bytes size_of(const TypeLayout& layout) noexcept {
    return {.count = layout.size, .too_large = layout.too_large};
}

[[nodiscard]] constexpr TypeLayout layout_of(Bytes size, std::uint32_t align) noexcept {
    return {.size = size.count, .align = align, .too_large = size.too_large};
}

// Parts one after the other, as in a struct.
class Row {
public:
    // The offset of the part.
    [[nodiscard]] Bytes add(const TypeLayout& part) noexcept {
        const Bytes offset = round_up(end_, part.align);
        end_ = plus(offset, size_of(part));
        align_ = std::max(align_, part.align);
        return offset;
    }

    [[nodiscard]] TypeLayout whole() const noexcept {
        return layout_of(round_up(end_, align_), align_);
    }

private:
    Bytes end_;
    std::uint32_t align_{1};
};

// The bytes that hold the index of every case.
[[nodiscard]] constexpr std::uint32_t tag_bytes_for(std::size_t cases) noexcept {
    if (cases <= 0x100) {
        return 1;
    }
    return cases <= 0x1'0000 ? 2 : 4;
}

// Calls visit with each type that a value of the type holds by value.
void for_each_part(const Module& module, const Type& type, const auto& visit) {
    if (type.kind == TypeKind::array) {
        visit(type.element);
    } else if (type.kind == TypeKind::structure) {
        std::ranges::for_each(module.structs[type.structure.index].fields, visit, &Field::type);
    } else if (type.kind == TypeKind::enumeration) {
        for (const Case& one : module.enums[type.enumeration.index].cases) {
            std::ranges::for_each(one.payloads, visit);
        }
    }
}

}  // namespace

// A walk in depth with its own stack, as a struct may come before the types of its fields. A type
// stays on the stack while its parts, which are put above it, are laid out.
Layouts::Layouts(const Module& module)
    : types_(module.types.size()), fields_(module.structs.size()), enums_(module.enums.size()) {
    enum class State : std::uint8_t { waiting, open, done };

    std::vector<State> states(module.types.size(), State::waiting);
    std::vector<TypeId> stack;
    const auto push = [&](TypeId part) {
        if (states[part.index] == State::waiting) {
            stack.push_back(part);
        }
    };
    for (std::uint32_t at = 0; at < states.size(); ++at) {
        push({at});
        while (!stack.empty()) {
            const TypeId top = stack.back();
            const Type& type = module.types.get(top);
            State& state = states[top.index];
            if (state == State::waiting) {
                state = State::open;
                for_each_part(module, type, push);
                continue;
            }
            // One that is done was on the stack twice.
            if (state == State::open) {
                types_[top.index] = lay_out(module, type);
                state = State::done;
            }
            stack.pop_back();
        }
    }
    // What no type names is not laid out yet.
    for (std::uint32_t at = 0; at < fields_.size(); ++at) {
        if (fields_[at].size() != module.structs[at].fields.size()) {
            std::ignore = lay_out(module, StructId{at});
        }
    }
    for (std::uint32_t at = 0; at < enums_.size(); ++at) {
        if (enums_[at].tag_bytes == 0) {
            std::ignore = lay_out(module, EnumId{at});
        }
    }
}

TypeLayout Layouts::lay_out(const Module& module, const Type& type) {
    using enum TypeKind;
    switch (type.kind) {
        case void_type:
            return {};
        case boolean:
            return {.size = 1, .align = 1};
        case i8:
        case i16:
        case i32:
        case i64:
        case u8:
        case u16:
        case u32:
        case u64:
        case isize:
        case usize: {
            const std::uint32_t bytes = bit_width(type.kind) / 8;
            return {.size = bytes, .align = bytes};
        }
        case reference:
        case file:
        case allocator:
            return {.size = kPointer, .align = kPointer};
        case view:
        case view_mut:
        case str:
            return {.size = std::uint64_t{2} * kPointer, .align = kPointer};
        case vec:
            return {.size = std::uint64_t{4} * kPointer, .align = kPointer};
        case string:
            return {.size = std::uint64_t{3} * kPointer, .align = kPointer};
        case array: {
            const TypeLayout& element = types_[type.element.index];
            return layout_of(times(size_of(element), type.length), element.align);
        }
        case structure:
            return lay_out(module, type.structure);
        case enumeration:
            return lay_out(module, type.enumeration);
    }
    std::unreachable();
}

TypeLayout Layouts::lay_out(const Module& module, StructId id) {
    const std::vector<Field>& fields = module.structs[id.index].fields;
    std::vector<std::uint64_t>& offsets = fields_[id.index];
    offsets.reserve(fields.size());
    Row row;
    for (const Field& field : fields) {
        offsets.push_back(row.add(types_[field.type.index]).count);
    }
    return row.whole();
}

TypeLayout Layouts::lay_out(const Module& module, EnumId id) {
    const std::vector<Case>& cases = module.enums[id.index].cases;
    EnumParts& parts = enums_[id.index];
    parts.tag_bytes = tag_bytes_for(cases.size());
    parts.payloads.reserve(cases.size());
    const Bytes tag = {.count = parts.tag_bytes, .too_large = false};
    Bytes end = tag;
    std::uint32_t align = parts.tag_bytes;
    for (const Case& one : cases) {
        Row row;
        std::vector<std::uint64_t>& offsets = parts.payloads.emplace_back();
        offsets.reserve(one.payloads.size());
        for (const TypeId payload : one.payloads) {
            offsets.push_back(row.add(types_[payload.index]).count);
        }
        const TypeLayout whole = row.whole();
        const Bytes start = round_up(tag, whole.align);
        for (std::uint64_t& offset : offsets) {
            offset = plus(start, {.count = offset, .too_large = false}).count;
        }
        const Bytes case_end = plus(start, size_of(whole));
        end = {.count = std::max(end.count, case_end.count),
               .too_large = end.too_large || case_end.too_large};
        align = std::max(align, whole.align);
    }
    return layout_of(round_up(end, align), align);
}

TypeLayout Layouts::of(TypeId type) const { return types_[type.index]; }

std::uint64_t Layouts::field_offset(StructId of, std::uint32_t field) const {
    return fields_[of.index][field];
}

std::uint32_t Layouts::tag_bytes(EnumId of) const { return enums_[of.index].tag_bytes; }

std::uint64_t Layouts::payload_offset(EnumId of, std::uint32_t of_case,
                                      std::uint32_t position) const {
    return enums_[of.index].payloads[of_case][position];
}

}  // namespace nex::ir
