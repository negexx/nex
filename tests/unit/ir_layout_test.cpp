// The layout of types on hand-built modules. Every size and offset is worked out by hand.
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "ir_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace nex::ir::fixture {
namespace {

constexpr std::uint64_t kMost = std::numeric_limits<std::uint64_t>::max();

// Layouts are compared as text, so that a failure shows them.
[[nodiscard]] std::string sized(std::uint64_t size, std::uint32_t align) {
    return std::format("size {} align {}", size, align);
}

[[nodiscard]] std::string too_large(std::uint32_t align) {
    return sized(kMost, align) + " too large";
}

[[nodiscard]] std::string show(const Layouts& layouts, TypeId type) {
    const TypeLayout layout = layouts.of(type);
    return sized(layout.size, layout.align) + (layout.too_large ? " too large" : "");
}

// The layouts of a module whose types verify, as Layouts asks.
[[nodiscard]] Layouts lay_out(Builder& b) {
    for (const Problem& problem : verify(b.module())) {
        ADD_FAILURE() << problem.message;
    }
    return Layouts{b.module()};
}

// A struct with a field of each type.
[[nodiscard]] TypeId struct_of(Builder& b, const std::vector<TypeId>& types) {
    std::vector<Field> fields;
    fields.reserve(types.size());
    for (const TypeId type : types) {
        fields.push_back({.name = std::format("f{}", fields.size()), .type = type});
    }
    return b.structure(std::format("m.S{}", b.module().structs.size()), std::move(fields));
}

// An enum with a case for each list of payloads.
[[nodiscard]] TypeId enum_of(Builder& b, const std::vector<std::vector<TypeId>>& cases) {
    std::vector<Case> made;
    made.reserve(cases.size());
    for (const std::vector<TypeId>& payloads : cases) {
        made.push_back({.name = std::format("c{}", made.size()), .payloads = payloads});
    }
    return b.enumeration(std::format("m.E{}", b.module().enums.size()), std::move(made));
}

[[nodiscard]] StructId struct_id(Builder& b, TypeId type) {
    return b.module().types.get(type).structure;
}

[[nodiscard]] EnumId enum_id(Builder& b, TypeId type) {
    return b.module().types.get(type).enumeration;
}

[[nodiscard]] std::vector<std::uint64_t> field_offsets(Builder& b, const Layouts& layouts,
                                                       TypeId type) {
    const StructId id = struct_id(b, type);
    std::vector<std::uint64_t> offsets;
    offsets.reserve(b.module().structs[id.index].fields.size());
    for (std::uint32_t at = 0; at < b.module().structs[id.index].fields.size(); ++at) {
        offsets.push_back(layouts.field_offset(id, at));
    }
    return offsets;
}

[[nodiscard]] std::vector<std::uint64_t> payload_offsets(Builder& b, const Layouts& layouts,
                                                         TypeId type, std::uint32_t of_case) {
    const EnumId id = enum_id(b, type);
    const std::vector<Case>& cases = b.module().enums[id.index].cases;
    std::vector<std::uint64_t> offsets;
    offsets.reserve(cases[of_case].payloads.size());
    for (std::uint32_t at = 0; at < cases[of_case].payloads.size(); ++at) {
        offsets.push_back(layouts.payload_offset(id, of_case, at));
    }
    return offsets;
}

using Offsets = std::vector<std::uint64_t>;

TEST(IrLayout, ScalarsHaveTheirWidth) {
    Builder b;
    using enum TypeKind;

    struct Row {
        TypeKind kind{};
        std::string expected;
    };

    const std::vector<Row> rows = {
        {.kind = void_type, .expected = sized(0, 1)}, {.kind = boolean, .expected = sized(1, 1)},
        {.kind = i8, .expected = sized(1, 1)},        {.kind = u8, .expected = sized(1, 1)},
        {.kind = i16, .expected = sized(2, 2)},       {.kind = u16, .expected = sized(2, 2)},
        {.kind = i32, .expected = sized(4, 4)},       {.kind = u32, .expected = sized(4, 4)},
        {.kind = i64, .expected = sized(8, 8)},       {.kind = u64, .expected = sized(8, 8)},
        {.kind = isize, .expected = sized(8, 8)},     {.kind = usize, .expected = sized(8, 8)},
        {.kind = str, .expected = sized(16, 8)},      {.kind = string, .expected = sized(24, 8)},
        {.kind = file, .expected = sized(8, 8)},
    };
    for (const Row& row : rows) {
        b.type(row.kind);
    }
    const Layouts layouts = lay_out(b);
    for (const Row& row : rows) {
        EXPECT_EQ(show(layouts, b.type(row.kind)), row.expected) << +std::to_underlying(row.kind);
    }
}

// What the element is does not matter, even where it is too large itself.
TEST(IrLayout, ReferencesViewsAndVecsHoldNoElement) {
    Builder b;
    const TypeId huge = b.array(b.type(TypeKind::u64), std::uint64_t{1} << 61U);
    const TypeId reference = b.reference(huge);
    const TypeId view = b.view(huge);
    const TypeId view_mut = b.view_mut(huge);
    const TypeId vec = b.vec(huge);
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, reference), sized(8, 8));
    EXPECT_EQ(show(layouts, view), sized(16, 8));
    EXPECT_EQ(show(layouts, view_mut), sized(16, 8));
    // Data, length, capacity and provider (ADR 0050, row 12).
    EXPECT_EQ(show(layouts, vec), sized(32, 8));
}

TEST(IrLayout, AnAllocatorIsOnePointerAndAStringThreeWords) {
    Builder b;
    const TypeId allocator = b.type(TypeKind::allocator);
    const TypeId string = b.type(TypeKind::string);
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, allocator), sized(8, 8));
    EXPECT_EQ(show(layouts, string), sized(24, 8));
}

TEST(IrLayout, StructFieldsKeepTheirOrderWithPadding) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId u16 = b.type(TypeKind::u16);
    const TypeId u32 = b.type(TypeKind::u32);
    const TypeId u64 = b.type(TypeKind::u64);
    const TypeId mixed = struct_of(b, {u8, u32, u8, u16, u64, u8});
    const TypeId tail = struct_of(b, {u32, u8});
    const TypeId nested = struct_of(b, {u8, tail, u8});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(field_offsets(b, layouts, mixed), (Offsets{0, 4, 8, 10, 16, 24}));
    EXPECT_EQ(show(layouts, mixed), sized(32, 8));
    EXPECT_EQ(field_offsets(b, layouts, tail), (Offsets{0, 4}));
    EXPECT_EQ(show(layouts, tail), sized(8, 4));
    EXPECT_EQ(field_offsets(b, layouts, nested), (Offsets{0, 4, 12}));
    EXPECT_EQ(show(layouts, nested), sized(16, 4));
}

TEST(IrLayout, NestedArraysAreElementsInARow) {
    Builder b;
    const TypeId padded = struct_of(b, {b.type(TypeKind::u32), b.type(TypeKind::u8)});
    const TypeId row = b.array(padded, 3);
    const TypeId grid = b.array(row, 5);
    const TypeId holder = struct_of(b, {b.type(TypeKind::u8), grid, b.type(TypeKind::u8)});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, row), sized(24, 4));
    EXPECT_EQ(show(layouts, grid), sized(120, 4));
    EXPECT_EQ(field_offsets(b, layouts, holder), (Offsets{0, 4, 124}));
    EXPECT_EQ(show(layouts, holder), sized(128, 4));
}

// Lowering drops a field of void, but the types may still have one.
TEST(IrLayout, PartsOfNoSizeTakeNoSpace) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId nothing = b.type(TypeKind::void_type);
    const TypeId empty = struct_of(b, {});
    const TypeId empties = b.array(empty, kMost);
    const TypeId none = b.array(b.type(TypeKind::u64), 0);
    const TypeId packed = struct_of(b, {u8, empty, nothing, empties, u8});
    const TypeId aligned = struct_of(b, {u8, none});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, empty), sized(0, 1));
    EXPECT_EQ(show(layouts, empties), sized(0, 1));
    EXPECT_EQ(show(layouts, none), sized(0, 8));
    EXPECT_EQ(field_offsets(b, layouts, packed), (Offsets{0, 1, 1, 1, 1}));
    EXPECT_EQ(show(layouts, packed), sized(2, 1));
    EXPECT_EQ(field_offsets(b, layouts, aligned), (Offsets{0, 8}));
    EXPECT_EQ(show(layouts, aligned), sized(8, 8));
}

TEST(IrLayout, EachCaseIsAStructAfterTheTag) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId u16 = b.type(TypeKind::u16);
    const TypeId u32 = b.type(TypeKind::u32);
    const TypeId u64 = b.type(TypeKind::u64);
    const TypeId nothing = b.type(TypeKind::void_type);
    const TypeId bare = enum_of(b, {{}, {}});
    const TypeId option = enum_of(b, {{u32}, {}});
    // The struct of case 0 starts at 8 and not at 1, as it has a u64.
    const TypeId several = enum_of(b, {{u8, u64}, {u16, u8, u16}, {}, {nothing}});
    // The case that ends last is not the one that is aligned most: 1 + 17 rounds up to 24.
    const TypeId longest = enum_of(b, {{u64}, {b.array(u8, 17)}});
    const TypeId outer = enum_of(b, {{option}, {u8}});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, bare), sized(1, 1));
    EXPECT_EQ(show(layouts, option), sized(8, 4));
    EXPECT_EQ(payload_offsets(b, layouts, option, 0), Offsets{4});
    EXPECT_EQ(show(layouts, several), sized(24, 8));
    EXPECT_EQ(payload_offsets(b, layouts, several, 0), (Offsets{8, 16}));
    EXPECT_EQ(payload_offsets(b, layouts, several, 1), (Offsets{2, 4, 6}));
    EXPECT_EQ(payload_offsets(b, layouts, several, 3), Offsets{1});
    EXPECT_EQ(show(layouts, longest), sized(24, 8));
    EXPECT_EQ(payload_offsets(b, layouts, longest, 1), Offsets{1});
    EXPECT_EQ(show(layouts, outer), sized(12, 4));
    EXPECT_EQ(payload_offsets(b, layouts, outer, 0), Offsets{4});
}

TEST(IrLayout, TagGrowsWithTheNumberOfCases) {
    struct Row {
        std::size_t cases{};
        std::uint32_t tag{};
    };

    for (const auto& [cases, tag] : std::vector<Row>{{.cases = 0, .tag = 1},
                                                     {.cases = 1, .tag = 1},
                                                     {.cases = 256, .tag = 1},
                                                     {.cases = 257, .tag = 2},
                                                     {.cases = 65536, .tag = 2},
                                                     {.cases = 65537, .tag = 4}}) {
        Builder b;
        const TypeId bare = enum_of(b, std::vector<std::vector<TypeId>>(cases));
        std::vector<std::vector<TypeId>> with_byte(cases);
        with_byte.resize(std::max<std::size_t>(cases, 1));
        with_byte.back().push_back(b.type(TypeKind::u8));
        const TypeId byte = enum_of(b, with_byte);
        const Layouts layouts = lay_out(b);
        EXPECT_EQ(layouts.tag_bytes(enum_id(b, bare)), tag) << cases;
        EXPECT_EQ(show(layouts, bare), sized(tag, tag)) << cases;
        // The byte comes right after the tag, and the size is a multiple of the tag's.
        EXPECT_EQ(
            payload_offsets(b, layouts, byte, static_cast<std::uint32_t>(with_byte.size()) - 1),
            Offsets{tag})
            << cases;
        EXPECT_EQ(show(layouts, byte), sized(std::uint64_t{2} * tag, tag)) << cases;
    }
}

TEST(IrLayout, SizesSaturateAndNeverWrap) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId u64 = b.type(TypeKind::u64);
    const TypeId half = b.array(u8, std::uint64_t{1} << 63U);
    const TypeId greatest = b.array(u8, kMost);
    const TypeId wraps_to_0 = b.array(u64, std::uint64_t{1} << 61U);
    const TypeId wraps_to_8 = b.array(u64, (std::uint64_t{1} << 61U) + 1);
    const TypeId two_halves = struct_of(b, {half, half, u8});
    const TypeId one_more = struct_of(b, {greatest, u8});
    // 8 + (2^64 - 10) fits, but not once it is rounded up to a multiple of 8.
    const TypeId padded = struct_of(b, {u64, b.array(u8, kMost - 9)});
    const TypeId later = struct_of(b, {u8, wraps_to_8, u8});
    const TypeId in_case = enum_of(b, {{u8}, {greatest}, {u8, wraps_to_0, u8}});
    const TypeId none = b.array(wraps_to_8, 0);
    const TypeId again = b.array(wraps_to_8, 2);
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, half), sized(std::uint64_t{1} << 63U, 1));
    EXPECT_EQ(show(layouts, greatest), sized(kMost, 1));
    EXPECT_EQ(show(layouts, wraps_to_0), too_large(8));
    EXPECT_EQ(show(layouts, wraps_to_8), too_large(8));
    EXPECT_EQ(show(layouts, two_halves), too_large(1));
    EXPECT_EQ(field_offsets(b, layouts, two_halves), (Offsets{0, std::uint64_t{1} << 63U, kMost}));
    EXPECT_EQ(show(layouts, one_more), too_large(1));
    EXPECT_EQ(field_offsets(b, layouts, one_more), (Offsets{0, kMost}));
    EXPECT_EQ(show(layouts, padded), too_large(8));
    EXPECT_EQ(show(layouts, later), too_large(8));
    EXPECT_EQ(field_offsets(b, layouts, later), (Offsets{0, 8, kMost}));
    EXPECT_EQ(show(layouts, in_case), too_large(8));
    EXPECT_EQ(payload_offsets(b, layouts, in_case, 1), Offsets{1});
    EXPECT_EQ(payload_offsets(b, layouts, in_case, 2), (Offsets{8, 16, kMost}));
    EXPECT_EQ(show(layouts, none), sized(0, 8));
    EXPECT_EQ(show(layouts, again), too_large(8));
}

TEST(IrLayout, AnUnusedHugeTypeChangesNothingElse) {
    Builder b;
    const TypeId u32 = b.type(TypeKind::u32);
    const TypeId huge = b.array(b.array(u32, kMost), kMost);
    const TypeId pair = struct_of(b, {u32, u32});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, huge), too_large(4));
    EXPECT_EQ(show(layouts, pair), sized(8, 4));
    EXPECT_EQ(field_offsets(b, layouts, pair), (Offsets{0, 4}));
}

// Each struct is made before the type of its second field, as where lowering meets it first.
TEST(IrLayout, DeepTypesNeedNoRecursion) {
    constexpr std::uint32_t kDepth = 100'000;
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId u64 = b.type(TypeKind::u64);
    const TypeId outermost = {u64.index + 1};
    for (std::uint32_t at = 0; at < kDepth; ++at) {
        const TypeId made = struct_of(b, {u8, {outermost.index + at + 1}});
        ASSERT_EQ(made, (TypeId{outermost.index + at}));
    }
    const TypeId innermost = struct_of(b, {u64});
    const Layouts layouts = lay_out(b);
    // Each level adds a byte and the padding to 8.
    EXPECT_EQ(show(layouts, innermost), sized(8, 8));
    EXPECT_EQ(show(layouts, outermost), sized(800'008, 8));
    EXPECT_EQ(field_offsets(b, layouts, outermost), (Offsets{0, 8}));
}

// Every level holds the next one twice, so a walk of each path would take 2^63 steps.
TEST(IrLayout, SharedTypesAreLaidOutOnce) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId outermost = {u8.index + 1};
    for (std::uint32_t at = 0; at < 64; ++at) {
        const TypeId next = {outermost.index + at + 1};
        ASSERT_EQ(struct_of(b, {next, next}), (TypeId{outermost.index + at}));
    }
    const TypeId innermost = struct_of(b, {u8});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(show(layouts, innermost), sized(1, 1));
    EXPECT_EQ(show(layouts, {outermost.index + 1}), sized(std::uint64_t{1} << 63U, 1));
    EXPECT_EQ(show(layouts, outermost), too_large(1));
    EXPECT_EQ(field_offsets(b, layouts, outermost), (Offsets{0, std::uint64_t{1} << 63U}));
}

// A module that verifies may have a struct or an enum that no type names.
TEST(IrLayout, DeclarationsWithoutATypeHaveOffsets) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId u32 = b.type(TypeKind::u32);
    b.module().structs.push_back(
        {.name = "m.S", .fields = {{.name = "a", .type = u8}, {.name = "b", .type = u32}}});
    b.module().enums.push_back({.name = "m.E", .cases = {{.name = "c", .payloads = {u32, u8}}}});
    const Layouts layouts = lay_out(b);
    EXPECT_EQ(layouts.field_offset(StructId{0}, 1), 4U);
    EXPECT_EQ(layouts.tag_bytes(EnumId{0}), 1U);
    EXPECT_EQ(layouts.payload_offset(EnumId{0}, 0, 1), 8U);
}

}  // namespace
}  // namespace nex::ir::fixture
