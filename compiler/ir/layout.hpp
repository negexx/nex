// Where the parts of a value are in memory, on a 64-bit target. The backend, C headers and tests
// read it, so it knows nothing of LLVM.
#pragma once

#include "ir/ir.hpp"

#include <cstdint>
#include <vector>

namespace nex::ir {

// The size is a multiple of the alignment, so it is also the stride of an array. too_large: the
// size does not fit 64 bits, and is then the greatest number there is. A size that fits may still
// be more than a backend takes.
struct TypeLayout {
    std::uint64_t size{};
    std::uint32_t align{1};
    bool too_large{};
};

// The layouts of all types of a module, found once. The types must verify. The module is not read
// after the constructor, so a type that is made later has no layout here.
//
// - An integer or a bool has its width. A reference, a File and an Allocator are a pointer; a view
//   and a str are a pointer and a length; a String is a pointer, a length and a capacity, and a Vec
//   has its provider after those.
// - The fields of a struct keep their declaration order, each at the next multiple of its
//   alignment.
// - An enum has its tag, the case index, at 0. The payloads of each case are laid out as a struct
//   of their own, at the first multiple of that struct's alignment after the tag.
// - void, an empty struct and an array of no elements have size 0. The array keeps the alignment
//   of its element; the others have 1.
class Layouts {
public:
    explicit Layouts(const Module& module);

    [[nodiscard]] TypeLayout of(TypeId type) const;

    // An offset past 64 bits, in a type that is too large, is the greatest number too.
    [[nodiscard]] std::uint64_t field_offset(StructId of, std::uint32_t field) const;

    // 1, 2 or 4.
    [[nodiscard]] std::uint32_t tag_bytes(EnumId of) const;

    // From the start of the enum.
    [[nodiscard]] std::uint64_t payload_offset(EnumId of, std::uint32_t of_case,
                                               std::uint32_t position) const;

private:
    struct EnumParts {
        std::uint32_t tag_bytes{};
        std::vector<std::vector<std::uint64_t>> payloads;  // the offsets, by case
    };

    // The parts of the type are laid out before it. A struct or an enum keeps its offsets.
    [[nodiscard]] TypeLayout lay_out(const Module& module, const Type& type);
    [[nodiscard]] TypeLayout lay_out(const Module& module, StructId id);
    [[nodiscard]] TypeLayout lay_out(const Module& module, EnumId id);

    std::vector<TypeLayout> types_;
    std::vector<std::vector<std::uint64_t>> fields_;  // the offsets, by struct
    std::vector<EnumParts> enums_;
};

}  // namespace nex::ir
