// The text of a module, written out by hand from the hand-built modules.
#include "ir/ir.hpp"
#include "ir_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace nex::ir::fixture {
namespace {

constexpr std::string_view kEverything = R"(struct m.Pair { a: u8, b: Vec<u8> }
enum Option<u8> { some(u8), none }
enum IoError { failed }
enum Result<File, IoError> { ok(File), err(IoError) }
global @m.table: [u8; 3] = [..[1, 2], 1]
fn m.f(%0, %1) -> u8
  slot %0 x: u8
  slot %1 pair: &m.Pair
  result %2: u8
  slot %3: bool
  slot %4: u8
  slot %5: usize
  slot %6: View<u8>
  slot %7: Vec<u8>
  slot %8: &Vec<u8>
  slot %9: str
  slot %10: Result<File, IoError>
  slot %11: Option<u8>
  slot %12: i32
  slot %13: m.Pair
  slot %14: [u8; 3]
  slot %15: [u8; 2]
b0:
  %4 = const 7
  %3 = const true
  %4 = add %0, %4
  %12 = convert %4
  %12 = neg %12
  %3 = not %3
  %3 = lt %0, %4
  %14 = copy @m.table
  %6 = view %14
  %5 = len %6
  %6 = subview %6[%5..%5]
  check_range %5, %5, %5
  check_index %5, %5
  check_bound index %5, %5
  check_assert %3
  %4 = copy %6[%5]
  %8 = ref %13.b
  %4 = copy %1.*.a
  %4 = call m.f(%0, %1)
  call m.g()
  jump b1
b1:
  %9 = const "a\"b\\\n\x01"
  check_boundary %9, %5
  %10 = call_builtin file_open(%9)
  case_test %10 .ok, b2, b3
b2:
  drop %10
  jump b3
b3:
  %13 = aggregate m.Pair { a: %4, b: %7 }
  %11 = aggregate Option<u8>.some(%4)
  %14 = aggregate [%4, ..%15]
  %4 = move %11.some.0
  set_case %11 .none
  %2 = move %4
  drop %7
  branch %3, b4, b5
b4:
  return
b5:
  unreachable
fn m.g() -> void (no body)
test "works"
  slot %0: IoError
b0:
  fail_test %0
  return
)";

TEST(IrPrint, EveryDeclarationInstructionAndTerminator) {
    EXPECT_EQ(print(everything()), kEverything);
}

// A struct, a case with two payloads, and a negative number as constants.
TEST(IrPrint, ConstantsOfEveryShape) {
    Builder b;
    const TypeId i8 = b.type(TypeKind::i8);
    const TypeId boolean = b.type(TypeKind::boolean);
    const TypeId str = b.type(TypeKind::str);
    const TypeId pair =
        b.structure("m.P", {{.name = "a", .type = i8}, {.name = "b", .type = boolean}});
    const TypeId shape = b.enumeration("m.E", {{.name = "two", .payloads = {i8, str}}});
    const ConstantId least = b.constant({.value = number(128, true)});
    const ConstantId no = b.constant({.value = false});
    const ConstantId text = b.constant({.value = std::string{"hi\t\r"}});
    b.global("m.p", pair, b.constant({.value = StructConstant{{least, no}}}));
    b.global("m.e", shape,
             b.constant({.value = CaseConstant{.case_index = 0, .payloads = {least, text}}}));

    EXPECT_EQ(print(b.module()), "struct m.P { a: i8, b: bool }\n"
                                 "enum m.E { two(i8, str) }\n"
                                 "global @m.p: m.P = m.P { a: -128, b: false }\n"
                                 "global @m.e: m.E = m.E.two(-128, \"hi\\t\\r\")\n");
}

TEST(IrPrint, AStructShowsItsDropFunction) {
    Builder b;
    const TypeId nothing = b.type(TypeKind::void_type);
    const TypeId guard = b.structure("m.Guard", {{.name = "n", .type = b.type(TypeKind::u8)}});
    const TypeId empty = b.structure("m.Empty", {});
    for (const auto& [name, type] : {std::pair{"m.a", empty}, std::pair{"m.b", guard}}) {
        const FunctionId id = b.function(name, nothing);
        b.get(id).parameters = {b.slot(id, b.reference(type), "self")};
    }
    b.module().structs[0].drop = FunctionId{1};
    b.module().structs[1].drop = FunctionId{0};
    EXPECT_TRUE(print(b.module())
                    .starts_with("struct m.Guard { n: u8 } drop m.b\n"
                                 "struct m.Empty {} drop m.a\n"))
        << print(b.module());
}

// Each level spreads the one below twice. Written out in full it would not end.
TEST(IrPrint, ASharedConstantIsWrittenOnce) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const ConstantId one = b.constant({.value = number(1)});
    ConstantId last = b.constant({.value = ArrayConstant{{{.value = one}}}});
    std::uint64_t length = 1;
    for (int level = 0; level < 40; ++level) {
        last = b.constant({.value = ArrayConstant{{{.value = last, .spread = true},
                                                   {.value = last, .spread = true}}}});
        length *= 2;
    }
    b.global("m.big", b.array(u8, length), last);

    const std::string text = print(b.module());
    EXPECT_TRUE(text.starts_with("const #0 = [1]\nconst #1 = [..#0, ..#0]\n"));
    EXPECT_TRUE(text.ends_with("global @m.big: [u8; 1099511627776] = [..#39, ..#39]\n"));
    EXPECT_LT(text.size(), 2000U);
}

TEST(IrPrint, ASharedTextIsWrittenOnce) {
    Builder b;
    const TypeId str = b.type(TypeKind::str);
    const ConstantId word = b.constant({.value = std::string{"word"}});
    const ConstantId alone = b.constant({.value = std::string{"alone"}});
    const ConstantId both =
        b.constant({.value = ArrayConstant{{{.value = word}, {.value = word}}}});
    b.global("m.alone", str, alone);
    b.global("m.both", b.array(str, 2), both);
    b.global("m.word", str, word);
    EXPECT_EQ(print(b.module()), "const #0 = \"word\"\n"
                                 "global @m.alone: str = \"alone\"\n"
                                 "global @m.both: [str; 2] = [#0, #0]\n"
                                 "global @m.word: str = #0\n");
}

// The IDs of types and of constants follow the order in which they were made.
TEST(IrPrint, TheOrderOfMakingDoesNotShow) {
    const auto module_of = [](bool wide_first) {
        Builder b;
        if (wide_first) {
            b.type(TypeKind::i64);
            b.constant({.value = number(9)});
        }
        const TypeId u8 = b.type(TypeKind::u8);
        const ConstantId one = b.constant({.value = number(1)});
        b.global("m.one", u8, one);
        const FunctionId f = b.function("m.f", b.type(TypeKind::void_type));
        b.slot(f, b.view(u8), "v");
        b.end(f, b.block(f), Return{});
        return print(b.module());
    };
    EXPECT_EQ(module_of(false), "global @m.one: u8 = 1\n"
                                "fn m.f() -> void\n"
                                "  slot %0 v: View<u8>\n"
                                "b0:\n"
                                "  return\n");
    EXPECT_EQ(module_of(true), module_of(false));
}

// The end of a test that fails with an error of void has no operand.
TEST(IrPrint, AFailTestWithoutAnError) {
    Builder b;
    const FunctionId f = b.function("m.f", b.type(TypeKind::void_type));
    const BlockId only = b.block(f);
    b.emit(f, only, FailTest{});
    b.end(f, only, Return{});
    EXPECT_EQ(print(b.module()), "fn m.f() -> void\n"
                                 "b0:\n"
                                 "  fail_test\n"
                                 "  return\n");
}

TEST(IrPrint, TheRemainingTypesAndWords) {
    Builder b;
    const TypeId nothing = b.type(TypeKind::void_type);
    const TypeId u8 = b.type(TypeKind::u8);
    const FunctionId f = b.function("m.f", nothing);
    for (const TypeKind kind : {TypeKind::i16, TypeKind::u16, TypeKind::u32, TypeKind::u64,
                                TypeKind::isize, TypeKind::string, TypeKind::file}) {
        b.slot(f, b.type(kind));
    }
    b.slot(f, b.view_mut(u8));
    const SlotId a = b.slot(f, u8);
    const BlockId only = b.block(f);
    for (const BinaryOp op : {BinaryOp::sub, BinaryOp::mul, BinaryOp::div, BinaryOp::rem}) {
        b.emit(f, only, Binary{.op = op, .dst = a, .lhs = a, .rhs = a});
    }
    for (const CompareOp op :
         {CompareOp::eq, CompareOp::ne, CompareOp::le, CompareOp::gt, CompareOp::ge}) {
        b.emit(f, only, Compare{.op = op, .dst = a, .lhs = a, .rhs = a});
    }
    b.emit(f, only, CheckBound{.kind = TrapKind::range, .offset = a, .length = a});
    for (const Builtin builtin :
         {Builtin::file_close, Builtin::vec_clear, Builtin::vec_push, Builtin::vec_reserve,
          Builtin::vec_push_reserved, Builtin::get, Builtin::expect_equal, Builtin::expect_error,
          Builtin::allocator_heap, Builtin::vec_new, Builtin::vec_allocator, Builtin::vec_clone,
          Builtin::vec_insert, Builtin::vec_remove, Builtin::vec_extend, Builtin::vec_pop}) {
        b.emit(f, only, CallBuiltin{.builtin = builtin, .arguments = {a}});
    }

    const std::string text = print(b.module());
    EXPECT_EQ(text, "fn m.f() -> void\n"
                    "  slot %0: i16\n"
                    "  slot %1: u16\n"
                    "  slot %2: u32\n"
                    "  slot %3: u64\n"
                    "  slot %4: isize\n"
                    "  slot %5: String\n"
                    "  slot %6: File\n"
                    "  slot %7: ViewMut<u8>\n"
                    "  slot %8: u8\n"
                    "b0:\n"
                    "  %8 = sub %8, %8\n"
                    "  %8 = mul %8, %8\n"
                    "  %8 = div %8, %8\n"
                    "  %8 = rem %8, %8\n"
                    "  %8 = eq %8, %8\n"
                    "  %8 = ne %8, %8\n"
                    "  %8 = le %8, %8\n"
                    "  %8 = gt %8, %8\n"
                    "  %8 = ge %8, %8\n"
                    "  check_bound range %8, %8\n"
                    "  call_builtin file_close(%8)\n"
                    "  call_builtin vec_clear(%8)\n"
                    "  call_builtin vec_push(%8)\n"
                    "  call_builtin vec_reserve(%8)\n"
                    "  call_builtin vec_push_reserved(%8)\n"
                    "  call_builtin get(%8)\n"
                    "  call_builtin expect_equal(%8)\n"
                    "  call_builtin expect_error(%8)\n"
                    "  call_builtin allocator_heap(%8)\n"
                    "  call_builtin vec_new(%8)\n"
                    "  call_builtin vec_allocator(%8)\n"
                    "  call_builtin vec_clone(%8)\n"
                    "  call_builtin vec_insert(%8)\n"
                    "  call_builtin vec_remove(%8)\n"
                    "  call_builtin vec_extend(%8)\n"
                    "  call_builtin vec_pop(%8)\n"
                    "  <no terminator>\n");
}

}  // namespace
}  // namespace nex::ir::fixture
