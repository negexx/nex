// The verifier, the type of a place and what needs cleanup, on hand-built modules.
#include "ir/ir.hpp"
#include "ir_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir::fixture {
namespace {

// One function with a slot of each type that the faults need, and one block.
struct Tiny {
    Builder b;
    TypeId nothing = b.type(TypeKind::void_type);
    TypeId u8_type = b.type(TypeKind::u8);
    TypeId pair_type = b.structure(
        "m.P", {{.name = "a", .type = u8_type}, {.name = "f", .type = b.type(TypeKind::file)}});
    TypeId option_type = b.enumeration(
        "Option<u8>", {{.name = "some", .payloads = {u8_type}}, {.name = "none", .payloads = {}}});
    FunctionId f = b.function("m.f", nothing);
    SlotId flag = b.slot(f, b.type(TypeKind::boolean));
    SlotId byte = b.slot(f, u8_type);
    SlotId wide = b.slot(f, b.type(TypeKind::i32));
    SlotId size = b.slot(f, b.type(TypeKind::usize));
    SlotId file = b.slot(f, b.type(TypeKind::file));
    SlotId pair = b.slot(f, pair_type);
    SlotId option = b.slot(f, option_type);
    SlotId two = b.slot(f, b.array(u8_type, 2));
    SlotId window = b.slot(f, b.view(u8_type));
    SlotId buffer = b.slot(f, b.vec(u8_type));
    BlockId entry = b.block(f);
};

void emit(Tiny& tiny, InstructionData data) { tiny.b.emit(tiny.f, tiny.entry, std::move(data)); }

// The problems of the module, with a return where no other terminator is set.
std::vector<Problem> check(Tiny& tiny) {
    Terminator& end = tiny.b.get(tiny.f).blocks[0].terminator;
    if (std::holds_alternative<std::monostate>(end)) {
        end = Return{};
    }
    return verify(tiny.b.module());
}

// The globals and the other things that the writes to them need.
struct Globals {
    GlobalId byte{};
    GlobalId two{};
    GlobalId option{};
    GlobalId file{};
};

struct Spare {
    SlotId file{};
    SlotId exclusive{};
    FunctionId g{};
};

// Slots of a view, or of a ViewMut, of each kind of element.
struct Spots {
    SlotId bytes{};
    SlotId arrays{};
    SlotId options{};
    SlotId files{};
    SlotId exclusive{};
};

// The messages, for a failure to show.
std::string all(const std::vector<Problem>& problems) {
    std::string out;
    for (const Problem& problem : problems) {
        out += problem.message + "\n";
    }
    return out;
}

// One problem, in the entry block of the function, that begins with the word.
void expect_fault(Tiny& tiny, std::string_view word) {
    const std::vector<Problem> found = check(tiny);
    ASSERT_EQ(found.size(), 1U) << word << "\n" << all(found);
    EXPECT_EQ(found[0].function, tiny.f) << found[0].message;
    EXPECT_EQ(found[0].block, tiny.entry) << found[0].message;
    EXPECT_TRUE(found[0].message.starts_with(word)) << found[0].message;
}

template <typename Make> void expect_instruction_fault(std::string_view word, Make make) {
    Tiny tiny;
    emit(tiny, make(tiny));
    expect_fault(tiny, word);
}

TEST(IrVerify, AModuleWithEveryInstructionHasNoProblem) {
    const std::vector<Problem> found = verify(everything());
    EXPECT_TRUE(found.empty()) << all(found);
}

TEST(IrVerify, ABlockWithoutATerminator) {
    Tiny tiny;
    const std::vector<Problem> found = verify(tiny.b.module());
    ASSERT_EQ(found.size(), 1U) << all(found);
    EXPECT_EQ(found[0].block, tiny.entry);
}

TEST(IrVerify, AJumpToNoBlock) {
    Tiny tiny;
    tiny.b.end(tiny.f, tiny.entry, Jump{BlockId{7}});
    expect_fault(tiny, "jump");
}

TEST(IrVerify, Branches) {
    Tiny on_byte;
    on_byte.b.end(
        on_byte.f, on_byte.entry,
        Branch{.condition = on_byte.byte, .on_true = on_byte.entry, .on_false = on_byte.entry});
    expect_fault(on_byte, "branch");

    Tiny nowhere;
    nowhere.b.end(
        nowhere.f, nowhere.entry,
        Branch{.condition = nowhere.flag, .on_true = nowhere.entry, .on_false = BlockId{3}});
    expect_fault(nowhere, "branch");
}

TEST(IrVerify, CaseTests) {
    Tiny no_enum;
    no_enum.b.end(no_enum.f, no_enum.entry,
                  CaseTest{.place = at(no_enum.byte),
                           .case_index = 0,
                           .on_match = no_enum.entry,
                           .on_other = no_enum.entry});
    expect_fault(no_enum, "case_test");

    Tiny no_case;
    no_case.b.end(no_case.f, no_case.entry,
                  CaseTest{.place = at(no_case.option),
                           .case_index = 2,
                           .on_match = no_case.entry,
                           .on_other = no_case.entry});
    expect_fault(no_case, "case_test");
}

TEST(IrVerify, PlacesThatAreNotThere) {
    const auto read = [](Tiny& t, Place source) {
        return Copy{.dst = at(t.byte), .source = std::move(source)};
    };
    expect_instruction_fault("copy", [&](Tiny& t) { return read(t, at(SlotId{99})); });
    expect_instruction_fault("copy", [&](Tiny& t) { return read(t, at(GlobalId{0})); });
    expect_instruction_fault("copy", [&](Tiny& t) { return read(t, at(t.byte, {deref()})); });
    expect_instruction_fault("copy", [&](Tiny& t) { return read(t, at(t.byte, {field(0)})); });
    expect_instruction_fault("copy", [&](Tiny& t) { return read(t, at(t.pair, {field(2)})); });
    expect_instruction_fault("copy",
                             [&](Tiny& t) { return read(t, at(t.byte, {element(t.size)})); });
    expect_instruction_fault("copy",
                             [&](Tiny& t) { return read(t, at(t.two, {element(t.byte)})); });
    expect_instruction_fault("copy",
                             [&](Tiny& t) { return read(t, at(t.two, {element(SlotId{99})})); });
    expect_instruction_fault("copy",
                             [&](Tiny& t) { return read(t, at(t.option, {payload(2, 0)})); });
    expect_instruction_fault("copy",
                             [&](Tiny& t) { return read(t, at(t.option, {payload(0, 1)})); });
}

TEST(IrVerify, Values) {
    expect_instruction_fault("const",
                             [](Tiny& t) { return Const{.dst = t.byte, .value = number(256)}; });
    expect_instruction_fault(
        "const", [](Tiny& t) { return Const{.dst = t.byte, .value = number(1, true)}; });
    expect_instruction_fault(
        "const", [](Tiny& t) { return Const{.dst = t.wide, .value = number(2147483648)}; });
    expect_instruction_fault("const", [](Tiny& t) { return Const{.dst = t.byte, .value = true}; });
    expect_instruction_fault(
        "const", [](Tiny& t) { return Const{.dst = t.byte, .value = std::string{"x"}}; });
    expect_instruction_fault("copy",
                             [](Tiny& t) { return Copy{.dst = at(t.byte), .source = at(t.wide)}; });
    expect_instruction_fault("copy",
                             [](Tiny& t) { return Copy{.dst = at(t.file), .source = at(t.file)}; });
    expect_instruction_fault("move",
                             [](Tiny& t) { return Move{.dst = at(t.byte), .source = at(t.file)}; });
}

TEST(IrVerify, Operators) {
    expect_instruction_fault(
        "neg", [](Tiny& t) { return Unary{.op = UnaryOp::neg, .dst = t.byte, .operand = t.byte}; });
    expect_instruction_fault("not", [](Tiny& t) {
        return Unary{.op = UnaryOp::logical_not, .dst = t.byte, .operand = t.byte};
    });
    expect_instruction_fault("add", [](Tiny& t) {
        return Binary{.op = BinaryOp::add, .dst = t.byte, .lhs = t.byte, .rhs = t.wide};
    });
    expect_instruction_fault("add", [](Tiny& t) {
        return Binary{.op = BinaryOp::add, .dst = t.flag, .lhs = t.flag, .rhs = t.flag};
    });
    expect_instruction_fault("eq", [](Tiny& t) {
        return Compare{.op = CompareOp::eq, .dst = t.byte, .lhs = t.byte, .rhs = t.byte};
    });
    expect_instruction_fault("eq", [](Tiny& t) {
        return Compare{.op = CompareOp::eq, .dst = t.flag, .lhs = t.byte, .rhs = t.wide};
    });
    expect_instruction_fault("lt", [](Tiny& t) {
        return Compare{.op = CompareOp::lt, .dst = t.flag, .lhs = t.flag, .rhs = t.flag};
    });
}

// The reference, Integer types and conversions: a conversion keeps every value.
TEST(IrVerify, ConvertKeepsEveryValue) {
    using enum TypeKind;

    struct Row {
        TypeKind from;
        TypeKind to;
        bool holds;
    };

    for (const Row row :
         {Row{.from = u8, .to = u16, .holds = true}, Row{.from = u8, .to = i16, .holds = true},
          Row{.from = u32, .to = i64, .holds = true}, Row{.from = i32, .to = isize, .holds = true},
          Row{.from = u64, .to = usize, .holds = true}, Row{.from = u8, .to = u8, .holds = true},
          Row{.from = u16, .to = u8, .holds = false}, Row{.from = u8, .to = i8, .holds = false},
          Row{.from = i8, .to = u64, .holds = false}, Row{.from = u64, .to = i64, .holds = false},
          Row{.from = i64, .to = i32, .holds = false},
          Row{.from = boolean, .to = u8, .holds = false},
          Row{.from = u8, .to = boolean, .holds = false}}) {
        Tiny tiny;
        const SlotId from = tiny.b.slot(tiny.f, tiny.b.type(row.from));
        const SlotId to = tiny.b.slot(tiny.f, tiny.b.type(row.to));
        emit(tiny, Convert{.dst = to, .operand = from});
        EXPECT_EQ(check(tiny).empty(), row.holds)
            << std::format("{} to {}", static_cast<int>(row.from), static_cast<int>(row.to));
    }
}

TEST(IrVerify, ReferencesAndViews) {
    expect_instruction_fault("ref",
                             [](Tiny& t) { return Ref{.dst = t.byte, .source = at(t.byte)}; });
    expect_instruction_fault("view",
                             [](Tiny& t) { return View{.dst = t.window, .source = at(t.byte)}; });
    expect_instruction_fault("view",
                             [](Tiny& t) { return View{.dst = t.byte, .source = at(t.two)}; });
    expect_instruction_fault("subview", [](Tiny& t) {
        return Subview{.dst = t.window, .base = t.window, .lower = t.byte, .upper = t.size};
    });
    expect_instruction_fault("subview", [](Tiny& t) {
        return Subview{.dst = t.window, .base = t.two, .lower = t.size, .upper = t.size};
    });
    expect_instruction_fault("len",
                             [](Tiny& t) { return Len{.dst = t.size, .source = at(t.byte)}; });
    expect_instruction_fault("len",
                             [](Tiny& t) { return Len{.dst = t.byte, .source = at(t.two)}; });
}

// A ViewMut does not become a View (the reference, Forming a view).
TEST(IrVerify, AViewOfAViewMutIsNotAView) {
    Tiny tiny;
    const SlotId exclusive = tiny.b.slot(tiny.f, tiny.b.view_mut(tiny.u8_type));
    emit(tiny, View{.dst = tiny.window, .source = at(exclusive)});
    expect_fault(tiny, "view");
}

TEST(IrVerify, Checks) {
    expect_instruction_fault("check_index",
                             [](Tiny& t) { return CheckIndex{.index = t.byte, .length = t.size}; });
    expect_instruction_fault("check_range", [](Tiny& t) {
        return CheckRange{.lower = t.size, .upper = t.size, .length = t.byte};
    });
    expect_instruction_fault("check_bound", [](Tiny& t) {
        return CheckBound{.kind = TrapKind::overflow, .offset = t.size, .length = t.size};
    });
    expect_instruction_fault("check_bound", [](Tiny& t) {
        return CheckBound{.kind = TrapKind::index, .offset = t.wide, .length = t.size};
    });
    // The text is a str, not a String or a view of bytes, and the offset a usize.
    expect_instruction_fault("check_boundary", [](Tiny& t) {
        return CheckBoundary{.text = t.window, .offset = t.size};
    });
    expect_instruction_fault("check_boundary", [](Tiny& t) {
        const SlotId owned = t.b.slot(t.f, t.b.type(TypeKind::string));
        return CheckBoundary{.text = owned, .offset = t.size};
    });
    expect_instruction_fault("check_boundary", [](Tiny& t) {
        const SlotId text = t.b.slot(t.f, t.b.type(TypeKind::str));
        return CheckBoundary{.text = text, .offset = t.byte};
    });
    expect_instruction_fault("check_assert",
                             [](Tiny& t) { return CheckAssert{.condition = t.byte}; });
}

TEST(IrVerify, Aggregates) {
    // Too few fields, a wrong field type, a spread into a struct, a case on a struct.
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.pair), .parts = {{.value = t.byte}}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.pair), .parts = {{.value = t.wide}, {.value = t.file}}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.pair),
                         .parts = {{.value = t.byte, .spread = true}, {.value = t.file}}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{
            .dst = at(t.pair), .case_index = 0, .parts = {{.value = t.byte}, {.value = t.file}}};
    });
    // Three elements in two places, a wrong element, a spread of what is no array.
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.two),
                         .parts = {{.value = t.byte}, {.value = t.two, .spread = true}}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.two), .parts = {{.value = t.byte}, {.value = t.wide}}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.two), .parts = {{.value = t.byte, .spread = true}}};
    });
    // No case, no such case, a wrong payload, and a scalar.
    expect_instruction_fault("aggregate",
                             [](Tiny& t) { return Aggregate{.dst = at(t.option), .parts = {}}; });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.option), .case_index = 2, .parts = {}};
    });
    expect_instruction_fault("aggregate", [](Tiny& t) {
        return Aggregate{.dst = at(t.option), .case_index = 0, .parts = {{.value = t.wide}}};
    });
    expect_instruction_fault("aggregate",
                             [](Tiny& t) { return Aggregate{.dst = at(t.byte), .parts = {}}; });
}

TEST(IrVerify, Calls) {
    // m.g takes a u8 and returns a u8.
    const auto with_g = [](Tiny& t) {
        const FunctionId g = t.b.function("m.g", t.u8_type);
        const SlotId x = t.b.slot(g, t.u8_type);
        t.b.get(g).parameters = {x};
        return g;
    };
    const auto check = [&](auto make) {
        Tiny tiny;
        const FunctionId g = with_g(tiny);
        emit(tiny, make(tiny, g));
        expect_fault(tiny, "call");
    };
    check([](Tiny& t, FunctionId g) {
        return Call{.dst = at(t.byte), .callee = g, .arguments = {}};
    });
    check([](Tiny& t, FunctionId g) {
        return Call{.dst = at(t.byte), .callee = g, .arguments = {t.wide}};
    });
    check([](Tiny& t, FunctionId g) { return Call{.callee = g, .arguments = {t.byte}}; });
    check([](Tiny& t, FunctionId g) {
        return Call{.dst = at(t.wide), .callee = g, .arguments = {t.byte}};
    });
    check([](Tiny& t, FunctionId /*g*/) {
        return Call{.callee = FunctionId{9}, .arguments = {t.byte}};
    });
    // m.f itself returns nothing.
    check([](Tiny& t, FunctionId /*g*/) {
        return Call{.dst = at(t.byte), .callee = t.f, .arguments = {}};
    });
}

TEST(IrVerify, BuiltinCalls) {
    const auto fault = [](Builtin builtin, auto make) {
        Tiny tiny;
        CallBuiltin call = make(tiny);
        call.builtin = builtin;
        emit(tiny, std::move(call));
        expect_fault(tiny, "call_builtin");
    };
    const auto takes = [](SlotId Tiny::* argument) {
        return [argument](Tiny& t) { return CallBuiltin{.arguments = {t.*argument}}; };
    };
    fault(Builtin::file_open, takes(&Tiny::byte));
    fault(Builtin::file_close, takes(&Tiny::byte));
    // The Vec itself where a reference to it is wanted.
    fault(Builtin::vec_clear, takes(&Tiny::buffer));
    fault(Builtin::vec_push, takes(&Tiny::buffer));
    fault(Builtin::vec_reserve, takes(&Tiny::buffer));
    fault(Builtin::vec_push_reserved, takes(&Tiny::buffer));
    fault(Builtin::get, takes(&Tiny::window));
    fault(Builtin::expect_error, takes(&Tiny::option));
    fault(Builtin::expect_equal,
          [](Tiny& t) { return CallBuiltin{.arguments = {t.byte, t.wide}}; });
}

// The operations of a Vec and Allocator.heap (ADR 0050, rows 20 and 22).
struct GrowingTypes {
    Tiny t;
    TypeId file = t.b.type(TypeKind::file);
    TypeId usize = t.b.type(TypeKind::usize);
    TypeId allocator = t.b.type(TypeKind::allocator);
    TypeId bytes = t.b.vec(t.u8_type);
    TypeId files = t.b.vec(file);
    TypeId error = t.b.enumeration("E", {{.name = "e", .payloads = {}}});
};

struct Growing : GrowingTypes {
    TypeId result(std::vector<TypeId> ok) {
        return t.b.enumeration(
            "R", {{.name = "ok", .payloads = std::move(ok)}, {.name = "err", .payloads = {error}}});
    }

    TypeId option(TypeId of) {
        return t.b.enumeration(
            "O", {{.name = "some", .payloads = {of}}, {.name = "none", .payloads = {}}});
    }

    SlotId slot(TypeId type) { return t.b.slot(t.f, type); }

    // The problems of one call. A destination of a type is a new slot.
    std::size_t problems(Builtin builtin, std::optional<TypeId> dst,
                         const std::vector<TypeId>& arguments) {
        std::vector<SlotId> slots;
        slots.reserve(arguments.size());
        for (const TypeId argument : arguments) {
            slots.push_back(slot(argument));
        }
        const std::optional<Place> into =
            dst ? std::optional{at(slot(*dst))} : std::optional<Place>{};
        emit(t, CallBuiltin{.dst = into, .builtin = builtin, .arguments = slots});
        const std::size_t found = check(t).size();
        t.b.get(t.f).blocks[0].instructions.clear();
        return found;
    }
};

TEST(IrVerify, VecAndAllocatorBuiltinsThatFit) {
    Growing g;
    const TypeId held = g.t.b.reference(g.bytes);
    const TypeId owning = g.t.b.reference(g.files);
    using enum Builtin;
    EXPECT_EQ(g.problems(allocator_heap, g.allocator, {}), 0U);
    EXPECT_EQ(g.problems(vec_new, g.files, {g.allocator}), 0U);
    EXPECT_EQ(g.problems(vec_allocator, g.allocator, {owning}), 0U);
    EXPECT_EQ(g.problems(vec_clone, g.result({g.bytes}), {held, g.allocator}), 0U);
    EXPECT_EQ(g.problems(vec_insert, g.result({}), {owning, g.usize, g.file}), 0U);
    EXPECT_EQ(g.problems(vec_remove, g.file, {owning, g.usize}), 0U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {held, g.t.b.view(g.t.u8_type)}), 0U);
    EXPECT_EQ(g.problems(vec_pop, g.option(g.file), {owning}), 0U);
}

TEST(IrVerify, VecAndAllocatorBuiltinsThatDoNot) {
    Growing g;
    const TypeId held = g.t.b.reference(g.bytes);
    const TypeId owning = g.t.b.reference(g.files);
    const TypeId view = g.t.b.view(g.t.u8_type);
    using enum Builtin;
    // The count of the arguments.
    EXPECT_EQ(g.problems(allocator_heap, g.allocator, {g.allocator}), 1U);
    EXPECT_EQ(g.problems(vec_new, g.bytes, {}), 1U);
    EXPECT_EQ(g.problems(vec_allocator, g.allocator, {held, g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_clone, g.result({g.bytes}), {held}), 1U);
    EXPECT_EQ(g.problems(vec_insert, g.result({}), {held, g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_remove, g.t.u8_type, {held}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {held}), 1U);
    EXPECT_EQ(g.problems(vec_pop, g.option(g.t.u8_type), {held, g.usize}), 1U);
    // The types of the arguments.
    EXPECT_EQ(g.problems(vec_new, g.bytes, {g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_allocator, g.allocator, {g.bytes}), 1U);
    EXPECT_EQ(g.problems(vec_clone, g.result({g.bytes}), {held, g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_insert, g.result({}), {held, g.t.u8_type, g.t.u8_type}), 1U);
    EXPECT_EQ(g.problems(vec_insert, g.result({}), {held, g.usize, g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_remove, g.t.u8_type, {held, g.t.u8_type}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {held, g.bytes}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {held, g.t.b.view(g.usize)}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {held, g.t.b.view_mut(g.t.u8_type)}), 1U);
    EXPECT_EQ(g.problems(vec_pop, g.option(g.t.u8_type), {g.bytes}), 1U);
    // clone and extend copy the elements, which one with cleanup does not allow.
    EXPECT_EQ(g.problems(vec_clone, g.result({g.files}), {owning, g.allocator}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({}), {owning, g.t.b.view(g.file)}), 1U);
    // The destination.
    EXPECT_EQ(g.problems(allocator_heap, g.usize, {}), 1U);
    EXPECT_EQ(g.problems(vec_new, g.allocator, {g.allocator}), 1U);
    EXPECT_EQ(g.problems(vec_new, std::nullopt, {g.allocator}), 1U);
    EXPECT_EQ(g.problems(vec_allocator, g.usize, {held}), 1U);
    EXPECT_EQ(g.problems(vec_clone, g.result({g.files}), {held, g.allocator}), 1U);
    EXPECT_EQ(g.problems(vec_insert, std::nullopt, {held, g.usize, g.t.u8_type}), 1U);
    EXPECT_EQ(g.problems(vec_remove, g.usize, {held, g.usize}), 1U);
    EXPECT_EQ(g.problems(vec_extend, g.result({g.bytes}), {held, view}), 1U);
    EXPECT_EQ(g.problems(vec_pop, g.option(g.usize), {held}), 1U);
}

// An allocator owns nothing.
TEST(IrVerify, AnAllocatorIsNotDroppedAndIsCopied) {
    expect_instruction_fault(
        "drop", [](Tiny& t) { return Drop{at(t.b.slot(t.f, t.b.type(TypeKind::allocator)))}; });
    Tiny t;
    const TypeId allocator = t.b.type(TypeKind::allocator);
    const SlotId from = t.b.slot(t.f, allocator);
    emit(t, Copy{.dst = at(t.b.slot(t.f, allocator)), .source = at(from)});
    EXPECT_TRUE(check(t).empty());
}

// It reads the Result and the error, so it takes a reference to each.
TEST(IrVerify, AnExpectedErrorTakesReferences) {
    enum class Pass : std::uint8_t { by_reference, by_value };
    const auto problems = [](Pass result, Pass wanted, bool same_error) {
        Tiny t;
        const TypeId error = t.b.enumeration("E", {{.name = "e", .payloads = {}}});
        const TypeId done =
            t.b.enumeration("Result<void, E>",
                            {{.name = "ok", .payloads = {}}, {.name = "err", .payloads = {error}}});
        const auto argument = [&t](TypeId type, Pass pass) {
            return t.b.slot(t.f, pass == Pass::by_reference ? t.b.reference(type) : type);
        };
        const SlotId actual = argument(done, result);
        const SlotId expected = argument(same_error ? error : t.u8_type, wanted);
        emit(t, CallBuiltin{.builtin = Builtin::expect_error, .arguments = {actual, expected}});
        return check(t).size();
    };
    using enum Pass;
    EXPECT_EQ(problems(by_reference, by_reference, true), 0U);
    EXPECT_EQ(problems(by_value, by_value, true), 1U);
    EXPECT_EQ(problems(by_value, by_reference, true), 1U);
    EXPECT_EQ(problems(by_reference, by_value, true), 1U);
    EXPECT_EQ(problems(by_reference, by_reference, false), 1U);
}

// Each built-in as it is meant to be called.
TEST(IrVerify, BuiltinCallsThatFit) {
    Tiny t;
    const TypeId file = t.b.type(TypeKind::file);
    const TypeId str = t.b.type(TypeKind::str);
    const TypeId size = t.b.type(TypeKind::usize);
    const TypeId error = t.b.enumeration("E", {{.name = "e", .payloads = {}}});
    const TypeId opened =
        t.b.enumeration("Result<File, E>",
                        {{.name = "ok", .payloads = {file}}, {.name = "err", .payloads = {error}}});
    const TypeId done = t.b.enumeration(
        "Result<void, E>", {{.name = "ok", .payloads = {}}, {.name = "err", .payloads = {error}}});
    const SlotId path = t.b.slot(t.f, str);
    const SlotId open_result = t.b.slot(t.f, opened);
    const SlotId done_result = t.b.slot(t.f, done);
    const SlotId actual = t.b.slot(t.f, t.b.reference(done));
    const SlotId expected = t.b.slot(t.f, t.b.reference(error));
    const SlotId borrowed = t.b.slot(t.f, t.b.reference(t.b.vec(t.u8_type)));
    const SlotId count = t.b.slot(t.f, size);
    const auto call = [&t](Builtin builtin, std::optional<SlotId> dst,
                           std::vector<SlotId> arguments) {
        emit(t, CallBuiltin{.dst = dst ? std::optional{at(*dst)} : std::nullopt,
                            .builtin = builtin,
                            .arguments = std::move(arguments)});
    };
    call(Builtin::file_open, open_result, {path});
    call(Builtin::file_close, done_result, {t.file});
    call(Builtin::vec_clear, std::nullopt, {borrowed});
    call(Builtin::vec_push, done_result, {borrowed, t.byte});
    call(Builtin::vec_reserve, done_result, {borrowed, count});
    call(Builtin::vec_push_reserved, std::nullopt, {borrowed, t.byte});
    call(Builtin::get, t.option, {t.window, count});
    call(Builtin::expect_equal, std::nullopt, {t.byte, t.byte});
    call(Builtin::expect_error, std::nullopt, {actual, expected});

    const std::vector<Problem> found = check(t);
    EXPECT_TRUE(found.empty()) << all(found);
}

TEST(IrVerify, SetCaseDropAndFailTest) {
    expect_instruction_fault("set_case",
                             [](Tiny& t) { return SetCase{.dst = at(t.byte), .case_index = 0}; });
    expect_instruction_fault("set_case",
                             [](Tiny& t) { return SetCase{.dst = at(t.option), .case_index = 2}; });
    expect_instruction_fault("drop", [](Tiny& t) { return Drop{at(t.byte)}; });
    expect_instruction_fault("drop", [](Tiny& t) { return Drop{at(t.window)}; });
    expect_instruction_fault("fail_test", [](Tiny& t) { return FailTest{t.byte}; });
}

TEST(IrVerify, TheSlotsOfAFunction) {
    const auto one_fault = [](Tiny& tiny) {
        const std::vector<Problem> found = check(tiny);
        ASSERT_EQ(found.size(), 1U) << all(found);
        EXPECT_EQ(found[0].function, tiny.f);
        EXPECT_FALSE(found[0].block.has_value());
    };
    Tiny bad_type;
    bad_type.b.slot(bad_type.f, TypeId{999});
    one_fault(bad_type);

    Tiny bad_parameter;
    bad_parameter.b.get(bad_parameter.f).parameters = {SlotId{99}};
    one_fault(bad_parameter);

    Tiny no_result;
    no_result.b.get(no_result.f).result_type = no_result.u8_type;
    one_fault(no_result);

    Tiny wrong_result;
    wrong_result.b.get(wrong_result.f).result_type = wrong_result.u8_type;
    wrong_result.b.get(wrong_result.f).result = wrong_result.wide;
    one_fault(wrong_result);

    Tiny void_result;
    void_result.b.get(void_result.f).result = void_result.byte;
    one_fault(void_result);
}

// A fault of the types, declarations or globals is of no function.
TEST(IrVerify, DeclarationsAndGlobals) {
    const auto one_fault = [](const Module& module) {
        const std::vector<Problem> found = verify(module);
        ASSERT_EQ(found.size(), 1U) << all(found);
        EXPECT_FALSE(found[0].function.has_value()) << found[0].message;
    };
    {
        Builder b;
        b.view(TypeId{50});
        one_fault(b.module());
    }
    {
        Builder b;
        static_cast<void>(
            b.module().types.intern({.kind = TypeKind::structure, .structure = StructId{0}}));
        one_fault(b.module());
    }
    {
        Builder b;
        static_cast<void>(b.module().types.intern({.kind = TypeKind::enumeration}));
        one_fault(b.module());
    }
    {
        Builder b;
        b.structure("m.S", {{.name = "a", .type = TypeId{50}}});
        one_fault(b.module());
    }
    {
        Builder b;
        b.enumeration("m.E", {{.name = "a", .payloads = {TypeId{50}}}});
        one_fault(b.module());
    }
}

TEST(IrVerify, GlobalsThatAreNotOfTheirType) {
    const auto one_fault = [](const Module& module) {
        const std::vector<Problem> found = verify(module);
        ASSERT_EQ(found.size(), 1U) << all(found);
        EXPECT_FALSE(found[0].function.has_value()) << found[0].message;
    };
    const auto global = [&one_fault](auto make) {
        Builder b;
        const auto [type, value] = make(b);
        b.global("m.g", type, value);
        one_fault(b.module());
    };
    using Made = std::pair<TypeId, ConstantId>;
    global(
        [](Builder& b) { return Made{b.type(TypeKind::u8), b.constant({.value = number(256)})}; });
    global([](Builder& b) { return Made{b.type(TypeKind::u8), ConstantId{3}}; });
    // A part that does not come before its constant.
    global([](Builder& b) {
        return Made{b.array(b.type(TypeKind::u8), 1),
                    b.constant({.value = ArrayConstant{{{.value = ConstantId{0}}}}})};
    });
    global([](Builder& b) {
        const ConstantId one = b.constant({.value = number(1)});
        return Made{b.array(b.type(TypeKind::u8), 2),
                    b.constant({.value = ArrayConstant{{{.value = one}}}})};
    });
    global([](Builder& b) {
        const ConstantId yes = b.constant({.value = true});
        return Made{b.array(b.type(TypeKind::u8), 1),
                    b.constant({.value = ArrayConstant{{{.value = yes}}}})};
    });
    global([](Builder& b) {
        const ConstantId one = b.constant({.value = number(1)});
        return Made{b.array(b.type(TypeKind::u8), 1),
                    b.constant({.value = ArrayConstant{{{.value = one, .spread = true}}}})};
    });
    global([](Builder& b) {
        const TypeId s = b.structure("m.S", {{.name = "a", .type = b.type(TypeKind::u8)}});
        return Made{s, b.constant({.value = StructConstant{}})};
    });
    global([](Builder& b) {
        const TypeId e = b.enumeration("m.E", {{.name = "a", .payloads = {}}});
        return Made{e, b.constant({.value = CaseConstant{.case_index = 1, .payloads = {}}})};
    });
}

// The other views: of an owner for a ViewMut, of a view of the same kind, and of a str.
TEST(IrVerify, ViewsThatAreThere) {
    Tiny t;
    const TypeId str = t.b.type(TypeKind::str);
    const SlotId exclusive = t.b.slot(t.f, t.b.view_mut(t.u8_type));
    const SlotId text = t.b.slot(t.f, t.b.type(TypeKind::string));
    const SlotId slice = t.b.slot(t.f, str);
    emit(t, View{.dst = exclusive, .source = at(t.two)});
    emit(t, View{.dst = exclusive, .source = at(exclusive)});
    emit(t, View{.dst = t.window, .source = at(t.buffer)});
    emit(t, View{.dst = t.window, .source = at(t.window)});
    emit(t, View{.dst = slice, .source = at(text)});
    emit(t, View{.dst = slice, .source = at(slice)});
    emit(t, Subview{.dst = slice, .base = slice, .lower = t.size, .upper = t.size});
    emit(t, Len{.dst = t.size, .source = at(text)});

    const std::vector<Problem> found = check(t);
    EXPECT_TRUE(found.empty()) << all(found);
}

// Each level spreads the one below twice, so a check that followed every use would not end.
TEST(IrVerify, ConstantsOfEveryShapeThatFit) {
    Builder b;
    const TypeId i8 = b.type(TypeKind::i8);
    const TypeId str = b.type(TypeKind::str);
    const TypeId pair = b.structure("m.P", {{.name = "a", .type = i8}, {.name = "b", .type = str}});
    const TypeId shape = b.enumeration("m.E", {{.name = "one", .payloads = {pair}}});
    const ConstantId least = b.constant({.value = number(128, true)});
    const ConstantId text = b.constant({.value = std::string{"x"}});
    const ConstantId made = b.constant({.value = StructConstant{{least, text}}});
    b.global("m.e", shape,
             b.constant({.value = CaseConstant{.case_index = 0, .payloads = {made}}}));
    ConstantId last = b.constant({.value = ArrayConstant{{{.value = least}}}});
    std::uint64_t length = 1;
    for (int level = 0; level < 40; ++level) {
        last = b.constant({.value = ArrayConstant{{{.value = last, .spread = true},
                                                   {.value = last, .spread = true}}}});
        length *= 2;
    }
    b.global("m.big", b.array(i8, length), last);

    const std::vector<Problem> found = verify(b.module());
    EXPECT_TRUE(found.empty()) << all(found);
}

// A global is a constant: nothing writes to it, moves out of it or gets a ViewMut of it.
TEST(IrVerify, GlobalsAreReadOnly) {
    // A global of the type, holding the constant, in a new module.
    const auto check_write = [](std::string_view word, auto make) {
        Tiny t;
        const ConstantId one = t.b.constant({.value = number(1)});
        const ConstantId pair =
            t.b.constant({.value = ArrayConstant{{{.value = one}, {.value = one}}}});
        const ConstantId none =
            t.b.constant({.value = CaseConstant{.case_index = kOptionNone, .payloads = {}}});
        const TypeId maybe_file = t.b.enumeration(
            "Option<File>", {{.name = "some", .payloads = {t.b.type(TypeKind::file)}},
                             {.name = "none", .payloads = {}}});
        const Globals globals{.byte = t.b.global("m.byte", t.u8_type, one),
                              .two = t.b.global("m.two", t.b.array(t.u8_type, 2), pair),
                              .option = t.b.global("m.option", t.option_type, none),
                              .file = t.b.global("m.file", maybe_file, none)};
        const SlotId spare = t.b.slot(t.f, maybe_file);
        const SlotId exclusive = t.b.slot(t.f, t.b.view_mut(t.u8_type));
        const FunctionId g = t.b.function("m.g", t.u8_type);
        t.b.get(g).result = t.b.slot(g, t.u8_type);
        t.b.end(g, t.b.block(g), Return{});
        emit(t, make(t, globals, Spare{.file = spare, .exclusive = exclusive, .g = g}));
        expect_fault(t, word);
    };
    check_write("copy", [](Tiny& t, const Globals& global, const Spare& /*spare*/) {
        return Copy{.dst = at(global.byte), .source = at(t.byte)};
    });
    check_write("move", [](Tiny& t, const Globals& global, const Spare& /*spare*/) {
        return Move{.dst = at(global.byte), .source = at(t.byte)};
    });
    check_write("move", [](Tiny& /*t*/, const Globals& global, const Spare& spare) {
        return Move{.dst = at(spare.file), .source = at(global.file)};
    });
    check_write("aggregate", [](Tiny& t, const Globals& global, const Spare& /*spare*/) {
        return Aggregate{.dst = at(global.two), .parts = {{.value = t.byte}, {.value = t.byte}}};
    });
    check_write("call", [](Tiny& /*t*/, const Globals& global, const Spare& spare) {
        return Call{.dst = at(global.byte), .callee = spare.g, .arguments = {}};
    });
    check_write("call_builtin", [](Tiny& t, const Globals& global, const Spare& /*spare*/) {
        return CallBuiltin{
            .dst = at(global.option), .builtin = Builtin::get, .arguments = {t.window, t.size}};
    });
    check_write("set_case", [](Tiny& /*t*/, const Globals& global, const Spare& /*spare*/) {
        return SetCase{.dst = at(global.option), .case_index = kOptionNone};
    });
    check_write("drop", [](Tiny& /*t*/, const Globals& global, const Spare& /*spare*/) {
        return Drop{at(global.file)};
    });
    check_write("view", [](Tiny& /*t*/, const Globals& global, const Spare& spare) {
        return View{.dst = spare.exclusive, .source = at(global.two)};
    });
}

// An element of a View is read only, however far into it the place goes.
TEST(IrVerify, ASharedViewIsNotWrittenThrough) {
    const auto through = [](TypeKind kind, auto make) {
        Tiny t;
        const TypeId two = t.b.array(t.u8_type, 2);
        const Spots spots{.bytes = t.b.slot(t.f, t.b.of_element(kind, t.u8_type)),
                          .arrays = t.b.slot(t.f, t.b.of_element(kind, two)),
                          .options = t.b.slot(t.f, t.b.of_element(kind, t.option_type)),
                          .files = t.b.slot(t.f, t.b.of_element(kind, t.b.type(TypeKind::file))),
                          .exclusive = t.b.slot(t.f, t.b.view_mut(t.u8_type))};
        emit(t, make(t, spots));
        return check(t);
    };
    const auto check_write = [&through](std::string_view word, auto make) {
        const std::vector<Problem> shared = through(TypeKind::view, make);
        ASSERT_EQ(shared.size(), 1U) << word << "\n" << all(shared);
        EXPECT_TRUE(shared[0].message.starts_with(word)) << shared[0].message;
        const std::vector<Problem> exclusive = through(TypeKind::view_mut, make);
        EXPECT_TRUE(exclusive.empty()) << word << "\n" << all(exclusive);
    };
    check_write("copy", [](Tiny& t, const Spots& spots) {
        return Copy{.dst = at(spots.bytes, {element(t.size)}), .source = at(t.byte)};
    });
    check_write("move", [](Tiny& t, const Spots& spots) {
        return Move{.dst = at(spots.arrays, {element(t.size), element(t.size)}),
                    .source = at(t.byte)};
    });
    check_write("move", [](Tiny& t, const Spots& spots) {
        return Move{.dst = at(t.file), .source = at(spots.files, {element(t.size)})};
    });
    check_write("aggregate", [](Tiny& t, const Spots& spots) {
        return Aggregate{.dst = at(spots.arrays, {element(t.size)}),
                         .parts = {{.value = t.byte}, {.value = t.byte}}};
    });
    check_write("set_case", [](Tiny& t, const Spots& spots) {
        return SetCase{.dst = at(spots.options, {element(t.size)}), .case_index = kOptionNone};
    });
    check_write("drop", [](Tiny& t, const Spots& spots) {
        return Drop{at(spots.files, {element(t.size)})};
    });
    check_write("view", [](Tiny& t, const Spots& spots) {
        return View{.dst = spots.exclusive, .source = at(spots.arrays, {element(t.size)})};
    });
}

// get copies the element out, so an element with cleanup would have two owners.
TEST(IrVerify, GetDoesNotCopyAnElementWithCleanup) {
    Tiny t;
    const TypeId file = t.b.type(TypeKind::file);
    const TypeId maybe = t.b.enumeration(
        "Option<File>", {{.name = "some", .payloads = {file}}, {.name = "none", .payloads = {}}});
    const SlotId files = t.b.slot(t.f, t.b.view(file));
    const SlotId found = t.b.slot(t.f, maybe);
    emit(t, CallBuiltin{.dst = at(found), .builtin = Builtin::get, .arguments = {files, t.size}});
    expect_fault(t, "call_builtin");
}

TEST(IrVerify, ExpectEqualTakesIntegersOrBools) {
    for (const bool fits : {true, false}) {
        Tiny t;
        const SlotId first = fits ? t.flag : t.pair;
        emit(t, CallBuiltin{.builtin = Builtin::expect_equal, .arguments = {first, first}});
        EXPECT_EQ(check(t).empty(), fits);
    }
    Tiny t;
    const SlotId text = t.b.slot(t.f, t.b.type(TypeKind::str));
    emit(t, CallBuiltin{.builtin = Builtin::expect_equal, .arguments = {text, text}});
    expect_fault(t, "call_builtin");
}

TEST(IrVerify, ATypeDoesNotHoldItselfByValue) {
    const auto one_fault = [](const Module& module) {
        const std::vector<Problem> found = verify(module);
        ASSERT_EQ(found.size(), 1U) << all(found);
        EXPECT_FALSE(found[0].function.has_value()) << found[0].message;
    };
    {
        Builder b;
        const TypeId node = b.structure("m.S", {});
        b.module().structs[0].fields = {{.name = "a", .type = node}};
        one_fault(b.module());
    }
    {
        Builder b;
        const TypeId node = b.structure("m.S", {});
        b.module().structs[0].fields = {{.name = "a", .type = b.array(node, 0)}};
        one_fault(b.module());
    }
    {
        // Through an enum: struct S { a: Option<S> }.
        Builder b;
        const TypeId node = b.structure("m.S", {});
        const TypeId maybe = b.enumeration("Option<m.S>", {{.name = "some", .payloads = {node}},
                                                           {.name = "none", .payloads = {}}});
        b.module().structs[0].fields = {{.name = "a", .type = maybe}};
        one_fault(b.module());
    }
}

TEST(IrVerify, AViewAReferenceOrAVecBreaksTheCycle) {
    Builder b;
    const TypeId node = b.structure("m.S", {});
    b.module().structs[0].fields = {{.name = "a", .type = b.vec(node)},
                                    {.name = "b", .type = b.view(node)},
                                    {.name = "c", .type = b.reference(node)}};
    const std::vector<Problem> found = verify(b.module());
    EXPECT_TRUE(found.empty()) << all(found);
}

// The function of a drop block takes a reference to its struct and gives nothing.
TEST(IrVerify, TheDropFunctionOfAStruct) {
    struct Row {
        std::string_view name;
        std::vector<TypeId> parameters;
        TypeId result;
        bool test;
        bool sound;
    };

    Builder types;
    const TypeId nothing = types.type(TypeKind::void_type);
    const TypeId u8 = types.type(TypeKind::u8);
    const TypeId guard = types.structure("m.Guard", {});
    const TypeId other = types.structure("m.Other", {});
    const TypeId self = types.reference(guard);
    for (const Row& row : {
             Row{.name = "good",
                 .parameters = {self},
                 .result = nothing,
                 .test = false,
                 .sound = true},
             Row{.name = "no parameter",
                 .parameters = {},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "two parameters",
                 .parameters = {self, self},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "a value",
                 .parameters = {guard},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "a view",
                 .parameters = {types.view(guard)},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "another struct",
                 .parameters = {types.reference(other)},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "no struct",
                 .parameters = {types.reference(u8)},
                 .result = nothing,
                 .test = false,
                 .sound = false},
             Row{.name = "a result",
                 .parameters = {self},
                 .result = u8,
                 .test = false,
                 .sound = false},
             Row{.name = "a test",
                 .parameters = {self},
                 .result = nothing,
                 .test = true,
                 .sound = false},
         }) {
        Builder b = types;
        const FunctionId drop = b.function("m.drop", row.result);
        b.get(drop).test = row.test;
        for (const TypeId parameter : row.parameters) {
            const SlotId slot = b.slot(drop, parameter);
            b.get(drop).parameters.push_back(slot);
        }
        b.module().structs[0].drop = drop;
        const std::vector<Problem> found = verify(b.module());
        EXPECT_EQ(found.size(), row.sound ? 0U : 1U) << row.name << "\n" << all(found);
    }
    types.module().structs[1].drop = FunctionId{0};
    const std::vector<Problem> found = verify(types.module());
    ASSERT_EQ(found.size(), 1U) << all(found);
    EXPECT_EQ(found[0].message, "struct m.Other: its drop function is not there");
}

TEST(IrVerify, ProblemsComeInFunctionAndBlockOrder) {
    Tiny tiny;
    const BlockId later = tiny.b.block(tiny.f);
    tiny.b.emit(tiny.f, later, Drop{at(tiny.byte)});
    tiny.b.end(tiny.f, later, Return{});
    emit(tiny, Drop{at(tiny.byte)});
    const FunctionId g = tiny.b.function("m.g", tiny.nothing);
    tiny.b.block(g);

    const std::vector<Problem> found = check(tiny);
    ASSERT_EQ(found.size(), 3U) << all(found);
    EXPECT_EQ(found[0].block, tiny.entry);
    EXPECT_EQ(found[1].block, later);
    EXPECT_EQ(found[2].function, g);
}

TEST(IrVerify, TheTypeOfAPlace) {
    Tiny t;
    const Function& f = t.b.get(t.f);
    EXPECT_EQ(type_of(t.b.module(), f, at(t.pair, {field(0)})), t.u8_type);
    EXPECT_EQ(type_of(t.b.module(), f, at(t.option, {payload(0, 0)})), t.u8_type);
    EXPECT_EQ(type_of(t.b.module(), f, at(t.buffer, {element(t.size)})), t.u8_type);
    EXPECT_FALSE(type_of(t.b.module(), f, at(t.byte, {deref()})).has_value());
}

TEST(IrVerify, EqualTypesHaveOneId) {
    TypeTable types;
    const TypeId u8 = types.of(TypeKind::u8);
    const TypeId three = types.intern({.kind = TypeKind::array, .element = u8, .length = 3});
    EXPECT_EQ(types.of(TypeKind::u8), u8);
    EXPECT_EQ(types.intern({.kind = TypeKind::array, .element = u8, .length = 3}), three);
    EXPECT_NE(types.intern({.kind = TypeKind::array, .element = u8, .length = 4}), three);
    EXPECT_EQ(types.size(), 3U);
    EXPECT_EQ(types.get(three).length, 3U);
}

TEST(IrVerify, WhatNeedsCleanup) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId file = b.type(TypeKind::file);
    const TypeId bytes = b.vec(u8);
    const TypeId plain = b.structure("m.Plain", {{.name = "a", .type = u8}});
    const TypeId holds =
        b.structure("m.Holds", {{.name = "a", .type = u8}, {.name = "f", .type = file}});
    const TypeId maybe = b.enumeration(
        "Option<File>", {{.name = "some", .payloads = {file}}, {.name = "none", .payloads = {}}});
    const TypeId outer = b.structure("m.Outer", {{.name = "h", .type = b.array(maybe, 2)}});

    const TypeId guard = b.structure("m.Guard", {{.name = "a", .type = u8}});
    b.module().structs.back().drop = FunctionId{0};
    const TypeId keeper = b.structure("m.Keeper", {{.name = "g", .type = guard}});

    const std::vector<std::pair<TypeId, bool>> rows{
        {guard, true},
        {keeper, true},
        {b.array(guard, 2), true},
        {b.view(guard), false},
        {b.reference(guard), false},
        {file, true},
        {b.type(TypeKind::string), true},
        {bytes, true},
        {holds, true},
        {maybe, true},
        {b.array(bytes, 1), true},
        {outer, true},
        {u8, false},
        {plain, false},
        {b.array(plain, 4), false},
        {b.view(file), false},
        {b.view_mut(bytes), false},
        {b.reference(bytes), false},
        {b.type(TypeKind::str), false},
        {b.type(TypeKind::void_type), false},
    };
    for (const auto& [type, needed] : rows) {
        EXPECT_EQ(needs_cleanup(b.module(), type), needed) << type.index;
    }
}

// One memo gives the same answers when a later question meets an earlier one.
TEST(IrVerify, AMemoRemembersItsAnswers) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId file = b.type(TypeKind::file);
    const TypeId plain = b.structure("m.Plain", {{.name = "a", .type = u8}});
    const TypeId holds = b.structure("m.Holds", {{.name = "f", .type = file}});
    const TypeId maybe = b.enumeration(
        "Option<File>", {{.name = "some", .payloads = {file}}, {.name = "none", .payloads = {}}});
    const TypeId outer = b.structure("m.Outer", {{.name = "h", .type = b.array(maybe, 2)}});

    CleanupMemo memo{b.module()};
    EXPECT_FALSE(memo.needs(plain));
    EXPECT_TRUE(memo.needs(holds));
    EXPECT_TRUE(memo.needs(outer));
    EXPECT_TRUE(memo.needs(maybe));
    EXPECT_FALSE(memo.needs(plain));
}

// struct Node { children: Vec<Node> }: a Vec answers without a look inside.
TEST(IrVerify, ATypeThatHoldsItselfInAVecNeedsCleanup) {
    Builder b;
    const TypeId node = b.structure("m.Node", {});
    b.module().structs[0].fields = {{.name = "children", .type = b.vec(node)}};
    EXPECT_TRUE(needs_cleanup(b.module(), node));
}

// As deep a chain of structs as a program could hold does not end the stack.
TEST(IrVerify, ADeepTypeIsAnswered) {
    Builder b;
    TypeId inner = b.type(TypeKind::file);
    TypeId plain = b.type(TypeKind::u8);
    for (std::uint32_t depth = 0; depth < 100'000; ++depth) {
        inner = b.structure("m.S", {{.name = "a", .type = inner}});
        plain = b.structure("m.T", {{.name = "a", .type = plain}});
    }
    EXPECT_TRUE(needs_cleanup(b.module(), inner));
    EXPECT_FALSE(needs_cleanup(b.module(), plain));
}

// ----- Exports -----

// Adds m.f, which takes a byte and a View<u8>, and exports it.
[[nodiscard]] FunctionId exported_function(Builder& b, TypeId byte, TypeId result) {
    const FunctionId f = b.function("m.f", result);
    const SlotId x = b.slot(f, byte, "x");
    const SlotId input = b.slot(f, b.view(byte), "input");
    b.get(f).parameters = {x, input};
    b.module().exports = {{.function = f, .name = "size"}};
    return f;
}

// A module that exports m.f, which takes a byte and a View<u8> and gives a Result<usize, E>.
struct Exported {
    Builder b;
    TypeId byte = b.type(TypeKind::u8);
    TypeId usize = b.type(TypeKind::usize);
    TypeId error =
        b.enumeration("m.E", {{.name = "bad", .payloads = {}}, {.name = "worse", .payloads = {}}});
    TypeId result = b.enumeration("Result<usize, m.E>", {{.name = "ok", .payloads = {usize}},
                                                         {.name = "err", .payloads = {error}}});
    FunctionId f = exported_function(b, byte, result);
};

// The one problem of the module; "none" without one.
[[nodiscard]] std::string problem_of(Exported& made) {
    const std::vector<Problem> found = verify(made.b.module());
    EXPECT_LE(found.size(), 1U) << all(found);
    return found.empty() ? "none" : found.front().message;
}

TEST(IrVerify, AnExportWithACSignature) {
    Exported throwing;
    EXPECT_EQ(problem_of(throwing), "none");

    Exported plain;
    plain.b.get(plain.f).result_type = plain.usize;
    plain.b.get(plain.f).parameters.pop_back();
    EXPECT_EQ(problem_of(plain), "none");
}

TEST(IrVerify, WhatIsExported) {
    Exported absent;
    absent.b.module().exports[0].function = {7};
    EXPECT_EQ(problem_of(absent), "the export size: the function is not there");

    Exported test;
    test.b.get(test.f).test = true;
    EXPECT_EQ(problem_of(test), "the export size: the function is a test");

    Exported beside;
    beside.b.module().entry = beside.b.function("m.main", beside.b.type(TypeKind::void_type));
    EXPECT_EQ(problem_of(beside), "a module with an entry has exports");
}

TEST(IrVerify, TheNamesOfExports) {
    for (const std::string_view name : {"", "9a", "a.b", "a b", "int", "_a", "free"}) {
        Exported made;
        made.b.module().exports[0].name = name;
        EXPECT_EQ(problem_of(made),
                  std::format("the export {}: C cannot call a function by the name", name));
    }
    Exported twice;
    twice.b.module().exports.push_back({.function = twice.f, .name = "size"});
    EXPECT_EQ(problem_of(twice), "the export size: another export has the name");
}

TEST(IrVerify, AnExportOfWhatCDoesNotHave) {
    for (const TypeKind kind : {TypeKind::boolean, TypeKind::str, TypeKind::file}) {
        Exported parameter;
        parameter.b.get(parameter.f).slots[0].type = parameter.b.type(kind);
        EXPECT_EQ(problem_of(parameter), "the export size: parameter 0 has no C type");

        Exported result;
        result.b.get(result.f).result_type = result.b.type(kind);
        EXPECT_EQ(problem_of(result), "the export size: the result has no C type");
    }
    Exported wide;
    wide.b.get(wide.f).slots[1].type = wide.b.view(wide.usize);
    EXPECT_EQ(problem_of(wide), "the export size: parameter 1 has no C type");

    Exported exclusive;
    exclusive.b.get(exclusive.f).slots[1].type = exclusive.b.view_mut(exclusive.byte);
    EXPECT_EQ(problem_of(exclusive), "the export size: parameter 1 has no C type");

    Exported silent;
    silent.b.get(silent.f).result_type = silent.usize;
    EXPECT_EQ(problem_of(silent), "the export size: a view needs a status");
}

// A Result is known by its shape: ok with an integer or nothing, and err with an enum of cases
// without payloads.
TEST(IrVerify, AnExportWithAnotherResult) {
    const std::string none = "the export size: the result has no C type";
    Exported payload;
    payload.b.module().enums[0].cases[1].payloads = {payload.byte};
    EXPECT_EQ(problem_of(payload), none);

    Exported boolean;
    boolean.b.module().enums[1].cases[0].payloads = {boolean.b.type(TypeKind::boolean)};
    EXPECT_EQ(problem_of(boolean), none);

    Exported number;
    number.b.module().enums[1].cases[1].payloads = {number.byte};
    EXPECT_EQ(problem_of(number), none);

    Exported empty;
    empty.b.module().enums[1].cases[1].payloads = {};
    EXPECT_EQ(problem_of(empty), none);

    Exported bare;
    bare.b.get(bare.f).result_type = bare.error;
    EXPECT_EQ(problem_of(bare), none);

    Exported nothing;
    nothing.b.module().enums[1].cases[0].payloads = {};
    EXPECT_EQ(problem_of(nothing), "none");
}

}  // namespace
}  // namespace nex::ir::fixture
