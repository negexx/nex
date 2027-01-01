// The code that the native backend makes, read as text: LLVM IR for what an instruction becomes,
// and assembly for what only the last step shows. What the code computes is not run here.
#include "ir/ir.hpp"
#include "ir_fixture.hpp"
#include "llvm/function.hpp"
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>
#include <llvm/IR/LLVMContext.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

using ir::BinaryOp;
using ir::BlockId;
using ir::CompareOp;
using ir::FunctionId;
using ir::InstructionData;
using ir::SlotId;
using ir::TrapKind;
using ir::TypeId;
using ir::TypeKind;
using ir::fixture::at;
using ir::fixture::Builder;
using ir::fixture::number;
using lower_fixture::Made;
using lower_fixture::made;
using lower_fixture::made_one;
using Strings = std::vector<std::string>;

constexpr std::array kProfiles{Profile::debug, Profile::release};

// ----- Emission -----

[[nodiscard]] Options options_for(Form form, Profile profile = Profile::debug) {
    return {.profile = profile, .form = form, .path_prefix = "src/", .probes = {}};
}

// What emit gives, as text; "error: ..." where it refuses.
[[nodiscard]] std::string emitted(const ir::Module& module, const SourceMap& sources,
                                  const Options& options) {
    const auto bytes = emit(module, sources, options);
    if (!bytes) {
        return "error: " + bytes.error();
    }
    std::string text;
    std::ranges::transform(*bytes, std::back_inserter(text),
                           [](std::byte byte) { return static_cast<char>(byte); });
    return text;
}

[[nodiscard]] std::string emitted(const Made& made, const Options& options) {
    EXPECT_EQ(lower_fixture::reports(made), Strings{});
    return emitted(made.lowered.module, made.typed.checked.map, options);
}

// The LLVM IR of one module "main".
[[nodiscard]] std::string llvm_ir_of(std::string source) {
    return emitted(made_one(std::move(source)), options_for(Form::llvm_ir));
}

// ----- Reading LLVM IR -----

// LLVM numbers the values, and the blocks and variables that share a name. Without the numbers
// "%a3 = load i8, ptr %a" is "%a = load i8, ptr %a", so a value reads as the slot it is from.
[[nodiscard]] std::string without_numbers(const std::string& text) {
    static const std::regex numbered{R"re(([%@](?:[A-Za-z_]+\.?)?)[0-9]+\b)re"};
    return std::regex_replace(text, numbered, "$1");
}

// The definition of a function, from "define" to its last line, without numbers; empty where there
// is none.
[[nodiscard]] std::string definition(const std::string& ir, std::string_view symbol) {
    // LLVM quotes a name that is no identifier, as that of every Nex function is.
    const std::string name =
        symbol.contains('$') ? std::format(" @\"{}\"(", symbol) : std::format(" @{}(", symbol);
    std::size_t begin = ir.find("\ndefine ");
    while (
        begin != std::string::npos &&
        !std::string_view(ir).substr(begin + 1, ir.find('\n', begin + 1) - begin).contains(name)) {
        begin = ir.find("\ndefine ", begin + 1);
    }
    const std::size_t end = ir.find("\n}\n", begin);
    if (begin == std::string::npos || end == std::string::npos) {
        ADD_FAILURE() << "no definition of " << symbol << " in\n" << ir;
        return {};
    }
    return without_numbers(ir.substr(begin, end + 2 - begin));
}

// Whether the text has all of these, each after the one before it.
[[nodiscard]] testing::AssertionResult has_in_order(std::string_view text,
                                                    std::initializer_list<std::string_view> parts) {
    std::size_t from = 0;
    for (const std::string_view part : parts) {
        const std::size_t found = text.find(part, from);
        if (found == std::string_view::npos) {
            return testing::AssertionFailure() << "'" << part << "' is not there, or not there in "
                                               << "this order, in\n"
                                               << text;
        }
        from = found + part.size();
    }
    return testing::AssertionSuccess();
}

[[nodiscard]] testing::AssertionResult has(std::string_view text, std::string_view part) {
    return has_in_order(text, {part});
}

// The text of the first match, by group; a failure where there is none.
[[nodiscard]] std::smatch match(const std::string& text, const std::string& pattern) {
    std::smatch found;
    if (!std::regex_search(text, found, std::regex(pattern))) {
        ADD_FAILURE() << "no " << pattern << " in\n" << text;
    }
    return found;
}

// Each call of the runtime's trap, in the order of the text, as "overflow at main.nex:2:12-2:17".
[[nodiscard]] Strings traps_of(const std::string& ir) {
    static constexpr std::array<std::string_view, 6> kKinds{
        "overflow", "zero_divisor", "index", "range", "assertion", "no_capacity"};
    static const std::regex call{
        R"re(call void @nex_rt_trap\(i8 (?:zeroext )?(\d+), ptr @([\w.]+)\))re"};
    Strings traps;
    for (std::sregex_iterator next(ir.begin(), ir.end(), call); next != std::sregex_iterator();
         ++next) {
        const std::smatch site = match(
            ir,
            "@" + (*next)[2].str() +
                R"re( = private unnamed_addr constant \{ ptr, i64, i32, i32, i32, i32 \} )re"
                R"re(\{ ptr @([\w.]+), i64 (\d+), i32 (\d+), i32 (\d+), i32 (\d+), i32 (\d+) \})re");
        if (site.empty()) {
            continue;
        }
        const std::smatch path = match(ir, "@" + site[1].str() + R"re( = .*c"([^"]*)")re");
        EXPECT_EQ(path[1].str().size(), std::stoul(site[2].str()));
        traps.push_back(std::format("{} at {}:{}:{}-{}:{}", kKinds.at(std::stoul((*next)[1].str())),
                                    path[1].str(), site[3].str(), site[4].str(), site[5].str(),
                                    site[6].str()));
    }
    return traps;
}

// ----- Hand-built functions -----

// The function main.f(a, b) -> r while a test fills its one block, which returns.
struct Hand {
    Builder* builder{};
    FunctionId id{};
    BlockId body{};
    SlotId a{};
    SlotId b{};
    SlotId r{};
};

void add(const Hand& f, InstructionData data) { f.builder->emit(f.id, f.body, std::move(data)); }

[[nodiscard]] SlotId slot(const Hand& f, TypeKind kind, std::string name) {
    return f.builder->slot(f.id, f.builder->type(kind), std::move(name));
}

// What emit gives for main.f. Every instruction has the source "a + b" of line 2.
template <typename Fill>
[[nodiscard]] std::string hand_built(TypeKind operand, TypeKind result, const Options& options,
                                     const Fill& fill) {
    Builder builder;
    const FunctionId id = builder.function("main.f", builder.type(result));
    const SlotId a = builder.slot(id, builder.type(operand), "a");
    const SlotId b = builder.slot(id, builder.type(operand), "b");
    const SlotId r = builder.slot(id, builder.type(result), "r");
    builder.get(id).parameters = {a, b};
    builder.get(id).result = r;
    const BlockId body = builder.block(id);
    builder.end(id, body, ir::Return{});
    fill(Hand{.builder = &builder, .id = id, .body = body, .a = a, .b = b, .r = r});

    SourceMap sources;
    const auto file = sources.add("src/main.nex", "fn f() {\n    a + b\n}\n");
    if (!file) {
        ADD_FAILURE() << to_string(file.error());
        return {};
    }
    for (ir::Block& block : builder.get(id).blocks) {
        for (ir::Instruction& instruction : block.instructions) {
            instruction.span = {.file = *file, .begin = 13, .end = 18};
        }
    }
    for (const ir::Problem& problem : ir::verify(builder.module())) {
        ADD_FAILURE() << problem.message;
    }
    return emitted(builder.module(), sources, options);
}

template <typename Fill>
[[nodiscard]] std::string hand_built(TypeKind operand, TypeKind result, const Fill& fill) {
    return hand_built(operand, result, options_for(Form::llvm_ir), fill);
}

// main.f where it is r = a <op> b.
[[nodiscard]] std::string binary(BinaryOp op, TypeKind kind) {
    return hand_built(kind, kind, [op](const Hand& f) {
        add(f, ir::Binary{.op = op, .dst = f.r, .lhs = f.a, .rhs = f.b});
    });
}

[[nodiscard]] std::string compared(CompareOp op, TypeKind kind) {
    return hand_built(kind, TypeKind::boolean, [op](const Hand& f) {
        add(f, ir::Compare{.op = op, .dst = f.r, .lhs = f.a, .rhs = f.b});
    });
}

[[nodiscard]] std::string converted(TypeKind from, TypeKind to) {
    return hand_built(from, to,
                      [](const Hand& f) { add(f, ir::Convert{.dst = f.r, .operand = f.a}); });
}

constexpr std::string_view kSymbol{"nex$main$f"};
constexpr std::string_view kOverflow{"overflow at main.nex:2:5-2:10"};
constexpr std::string_view kZeroDivisor{"zero_divisor at main.nex:2:5-2:10"};

// Instructions of every kind that this backend lowers so far, with calls and loops.
constexpr std::string_view kProgram{"fn gcd(a: u32, b: u32) -> u32 {\n"
                                    "    if b == 0 { return a }\n"
                                    "    return gcd(b, a % b)\n"
                                    "}\n"
                                    "fn f(n: u32, by: i8, flag: bool) -> i64 {\n"
                                    "    assert(n < 100)\n"
                                    "    var sum: i64 = -3\n"
                                    "    for i in 0..n {\n"
                                    "        if flag && !(gcd(i, n) > 1) { sum += i64(i) * 2 }\n"
                                    "        sum = sum - i64(by / 3)\n"
                                    "    }\n"
                                    "    return -sum\n"
                                    "}\n"};

// ----- Arithmetic -----

TEST(NativeCodegen, AddSubAndMulTrapWhereTheTypeHasNoRoom) {
    const std::array<std::pair<BinaryOp, std::string_view>, 3> operators{
        {{BinaryOp::add, "add"}, {BinaryOp::sub, "sub"}, {BinaryOp::mul, "mul"}}};
    const std::array<std::pair<TypeKind, std::string_view>, 10> types{{{TypeKind::i8, "s i8"},
                                                                       {TypeKind::i16, "s i16"},
                                                                       {TypeKind::i32, "s i32"},
                                                                       {TypeKind::i64, "s i64"},
                                                                       {TypeKind::isize, "s i64"},
                                                                       {TypeKind::u8, "u i8"},
                                                                       {TypeKind::u16, "u i16"},
                                                                       {TypeKind::u32, "u i32"},
                                                                       {TypeKind::u64, "u i64"},
                                                                       {TypeKind::usize, "u i64"}}};
    for (const auto& [op, name] : operators) {
        for (const auto& [kind, type] : types) {
            const std::string ir = binary(op, kind);
            const std::string_view bits = type.substr(2);
            EXPECT_TRUE(has_in_order(
                definition(ir, kSymbol),
                {std::format("call {{ {0}, i1 }} @llvm.{1}{2}.with.overflow.{0}({0} %a, {0} %b)",
                             bits, type.front(), name),
                 std::format("store {} %", bits), "ptr %r", "ret "}));
            EXPECT_EQ(traps_of(ir), Strings{std::string(kOverflow)});
        }
    }
}

// Zero is tested first: the processor would fault on it, and on the minimum by -1.
TEST(NativeCodegen, ASignedDivisionTestsBothDivisors) {
    const std::string ir = binary(BinaryOp::div, TypeKind::i16);
    EXPECT_TRUE(has_in_order(definition(ir, kSymbol),
                             {"icmp ne i16 %b, 0", "br i1 ", "label %next, label %trap",
                              "icmp ne i16 %a, -32768", "icmp ne i16 %b, -1", "or i1 ", "br i1 ",
                              "label %next, label %trap", "sdiv i16 %a, %b"}));
    EXPECT_EQ(traps_of(ir), (Strings{std::string(kZeroDivisor), std::string(kOverflow)}));
}

// The remainder of the minimum by -1 is 0, which the processor would fault on; by 1 it is 0 too.
TEST(NativeCodegen, ASignedRemainderByMinusOneIsByOne) {
    const std::string ir = binary(BinaryOp::rem, TypeKind::i64);
    EXPECT_TRUE(
        has_in_order(definition(ir, kSymbol),
                     {"icmp ne i64 %b, 0", "br i1 ", "label %next, label %trap",
                      "icmp eq i64 %b, -1", "select i1 ", ", i64 1, i64 %b", "srem i64 %a, %"}));
    EXPECT_EQ(traps_of(ir), Strings{std::string(kZeroDivisor)});
}

TEST(NativeCodegen, AnUnsignedDivisionTestsZeroAlone) {
    const std::string divided = binary(BinaryOp::div, TypeKind::u8);
    EXPECT_TRUE(has_in_order(definition(divided, kSymbol), {"icmp ne i8 %b, 0", "udiv i8 %a, %b"}));
    EXPECT_EQ(traps_of(divided), Strings{std::string(kZeroDivisor)});
    const std::string rest = binary(BinaryOp::rem, TypeKind::u8);
    EXPECT_TRUE(has_in_order(definition(rest, kSymbol), {"icmp ne i8 %b, 0", "urem i8 %a, %b"}));
    EXPECT_EQ(traps_of(rest), Strings{std::string(kZeroDivisor)});
}

TEST(NativeCodegen, ANegationIsACheckedSubtractionFromZero) {
    const std::string ir = hand_built(TypeKind::i32, TypeKind::i32, [](const Hand& f) {
        add(f, ir::Unary{.op = ir::UnaryOp::neg, .dst = f.r, .operand = f.a});
    });
    EXPECT_TRUE(has(definition(ir, kSymbol), "@llvm.ssub.with.overflow.i32(i32 0, i32 %a)"));
    EXPECT_EQ(traps_of(ir), Strings{std::string(kOverflow)});
}

// ----- Bools, comparisons and conversions -----

// In memory and in a call a bool is a byte of 0 or 1. Only its lowest bit is read, as a C caller
// says nothing of the rest of the register.
TEST(NativeCodegen, ABoolIsAByte) {
    const std::string ir = hand_built(TypeKind::boolean, TypeKind::boolean, [](const Hand& f) {
        add(f, ir::Unary{.op = ir::UnaryOp::logical_not, .dst = f.r, .operand = f.a});
    });
    EXPECT_TRUE(has_in_order(definition(ir, kSymbol),
                             {"define i8 @\"nex$main$f\"(i8 %, i8 %)", "%a = alloca i8",
                              "trunc i8 %a to i1", "xor i1 ", ", true", "zext i1 ", " to i8",
                              "store i8 ", "ptr %r", "ret i8 "}));
}

TEST(NativeCodegen, AComparisonGoesByTheSignOfTheOperands) {
    struct Words {
        CompareOp op;
        std::string_view of_signed;
        std::string_view of_unsigned;
    };

    const std::array<Words, 6> all{
        {{.op = CompareOp::eq, .of_signed = "eq", .of_unsigned = "eq"},
         {.op = CompareOp::ne, .of_signed = "ne", .of_unsigned = "ne"},
         {.op = CompareOp::lt, .of_signed = "slt", .of_unsigned = "ult"},
         {.op = CompareOp::le, .of_signed = "sle", .of_unsigned = "ule"},
         {.op = CompareOp::gt, .of_signed = "sgt", .of_unsigned = "ugt"},
         {.op = CompareOp::ge, .of_signed = "sge", .of_unsigned = "uge"}}};
    for (const auto& [op, of_signed, of_unsigned] : all) {
        EXPECT_TRUE(has(definition(compared(op, TypeKind::i32), kSymbol),
                        std::format("icmp {} i32 %a, %b", of_signed)));
        EXPECT_TRUE(has(definition(compared(op, TypeKind::usize), kSymbol),
                        std::format("icmp {} i64 %a, %b", of_unsigned)));
    }
    EXPECT_TRUE(has_in_order(definition(compared(CompareOp::eq, TypeKind::boolean), kSymbol),
                             {"trunc i8 %a to i1", "trunc i8 %b to i1", "icmp eq i1 "}));
}

// By the sign of the source: an i32 that is a u16 is never negative.
TEST(NativeCodegen, AConversionKeepsTheValue) {
    EXPECT_TRUE(
        has(definition(converted(TypeKind::i8, TypeKind::i64), kSymbol), "sext i8 %a to i64"));
    EXPECT_TRUE(
        has(definition(converted(TypeKind::u16, TypeKind::i32), kSymbol), "zext i16 %a to i32"));
    EXPECT_TRUE(has(definition(converted(TypeKind::isize, TypeKind::i64), kSymbol),
                    "store i64 %a, ptr %r"));
}

TEST(NativeCodegen, AConstantHasItsValue) {
    const auto constant = [](TypeKind kind, std::variant<ir::Integer, bool, std::string> value) {
        return definition(
            hand_built(kind, kind,
                       [&value](const Hand& f) { add(f, ir::Const{.dst = f.r, .value = value}); }),
            kSymbol);
    };
    EXPECT_TRUE(has(constant(TypeKind::i8, number(128, true)), "store i8 -128, ptr %r"));
    EXPECT_TRUE(has(constant(TypeKind::i64, number(9'223'372'036'854'775'808U, true)),
                    "store i64 -9223372036854775808, ptr %r"));
    // LLVM writes an integer as a signed one.
    EXPECT_TRUE(has(constant(TypeKind::u8, number(200)), "store i8 -56, ptr %r"));
    EXPECT_TRUE(has(constant(TypeKind::boolean, true), "store i8 1, ptr %r"));
    EXPECT_TRUE(has(constant(TypeKind::boolean, false), "store i8 0, ptr %r"));
}

TEST(NativeCodegen, ACopyAndAMoveTakeTheValue) {
    const std::string text =
        definition(hand_built(TypeKind::u16, TypeKind::u16,
                              [](const Hand& f) {
                                  const SlotId held = slot(f, TypeKind::u16, "held");
                                  add(f, ir::Copy{.dst = at(held), .source = at(f.b)});
                                  add(f, ir::Move{.dst = at(f.r), .source = at(held)});
                              }),
                   kSymbol);
    EXPECT_TRUE(has_in_order(text, {"%b = load i16, ptr %b", "store i16 %b, ptr %held",
                                    "%held = load i16, ptr %held", "store i16 %held, ptr %r"}));
}

// ----- Checks and traps -----

TEST(NativeCodegen, EachCheckTrapsItsOwnKind) {
    const std::string ir = hand_built(TypeKind::usize, TypeKind::usize, [](const Hand& f) {
        const SlotId length = slot(f, TypeKind::usize, "length");
        const SlotId flag = slot(f, TypeKind::boolean, "flag");
        add(f, ir::CheckIndex{.index = f.a, .length = length});
        add(f, ir::CheckRange{.lower = f.a, .upper = f.b, .length = length});
        add(f, ir::CheckBound{.kind = TrapKind::index, .offset = f.a, .length = length});
        add(f, ir::CheckBound{.kind = TrapKind::range, .offset = f.b, .length = length});
        add(f, ir::CheckAssert{.condition = flag});
    });
    EXPECT_TRUE(has_in_order(
        definition(ir, kSymbol),
        {"icmp ult i64 %a, %length", "label %next, label %trap", "icmp ule i64 %a, %b",
         "icmp ule i64 %b, %length", "and i1 ", "label %next, label %trap",
         "icmp ule i64 %a, %length", "label %next, label %trap", "icmp ule i64 %b, %length",
         "label %next, label %trap", "trunc i8 %flag to i1", "label %next, label %trap", "ret "}));
    EXPECT_EQ(traps_of(ir), (Strings{"index at main.nex:2:5-2:10", "range at main.nex:2:5-2:10",
                                     "index at main.nex:2:5-2:10", "range at main.nex:2:5-2:10",
                                     "assertion at main.nex:2:5-2:10"}));
}

// Each range is counted by hand from the source, in lines and columns from 1, the end past it.
TEST(NativeCodegen, ATrapHasTheRangeOfItsSource) {
    const std::string ir = llvm_ir_of("fn f(a: i32, b: i32) -> i32 {\n"
                                      "    assert(a != b)\n"
                                      "    return a / b -\n"
                                      "        (a %\n"
                                      "         b)\n"
                                      "}\n");
    EXPECT_EQ(traps_of(ir),
              (Strings{"assertion at main.nex:2:5-2:19", "zero_divisor at main.nex:3:12-3:17",
                       "overflow at main.nex:3:12-3:17", "zero_divisor at main.nex:4:10-5:11",
                       "overflow at main.nex:3:12-5:12"}));
}

// The runtime's trap does not return, so nothing after a trap needs its value. If it did return,
// the program would stop at the ud2 and not run on into other code.
TEST(NativeCodegen, NothingRunsAfterATrap) {
    const std::string ir = binary(BinaryOp::add, TypeKind::i32);
    EXPECT_TRUE(
        has_in_order(definition(ir, kSymbol), {"trap:", "call void @nex_rt_trap(",
                                               "call void @llvm.trap()", "unreachable", "next:"}));
    const std::string attributes =
        match(ir, R"re(declare void @nex_rt_trap\(i8 zeroext, ptr\) #(\d+))re")[1].str();
    EXPECT_TRUE(
        has(match(ir, "attributes #" + attributes + R"re( = \{([^}]*)\})re")[1].str(), "noreturn"));
    for (const Profile profile : kProfiles) {
        const std::string assembly = hand_built(
            TypeKind::i32, TypeKind::i32, options_for(Form::assembly, profile), [](const Hand& f) {
                add(f, ir::Binary{.op = BinaryOp::add, .dst = f.r, .lhs = f.a, .rhs = f.b});
            });
        EXPECT_TRUE(std::regex_search(assembly, std::regex(R"re(callq\s+nex_rt_trap\s+ud2)re")))
            << assembly;
    }
}

// ----- Control flow -----

TEST(NativeCodegen, ABranchAndAJumpGoToTheirBlocks) {
    const std::string ir = hand_built(TypeKind::boolean, TypeKind::boolean, [](const Hand& f) {
        const BlockId yes = f.builder->block(f.id);
        const BlockId no = f.builder->block(f.id);
        f.builder->end(f.id, f.body, ir::Branch{.condition = f.a, .on_true = yes, .on_false = no});
        f.builder->emit(f.id, yes, ir::Copy{.dst = at(f.r), .source = at(f.b)});
        f.builder->end(f.id, yes, ir::Return{});
        f.builder->end(f.id, no, ir::Jump{f.body});
    });
    const std::string text = ir.substr(0, ir.find("\n}\n"));
    const std::smatch branch =
        match(text, R"re((\w+):[^\n]*\n[^:]*br i1 [^\n]*, label %(\w+), label %(\w+)\n)re");
    ASSERT_EQ(branch.size(), 4U);
    EXPECT_TRUE(std::regex_search(
        text, std::regex("\n" + branch[2].str() + R"re(:[^:]*%b\d* = load[^:]*\n  ret i8 )re")))
        << text;
    EXPECT_TRUE(std::regex_search(
        text, std::regex("\n" + branch[3].str() + ":[^:]*\n  br label %" + branch[1].str())))
        << text;
}

// Code on no path. If it is reached all the same, the program stops there.
TEST(NativeCodegen, UnreachableTraps) {
    const std::string ir = hand_built(TypeKind::u8, TypeKind::u8, [](const Hand& f) {
        f.builder->end(f.id, f.body, ir::Unreachable{});
    });
    EXPECT_TRUE(
        has_in_order(definition(ir, kSymbol), {"call void @llvm.trap()\n  unreachable\n}"}));
    EXPECT_EQ(traps_of(ir), Strings{});
}

// ----- Functions and calls -----

// even is called before it is defined, and each of the two calls the other.
TEST(NativeCodegen, ACallPassesEachArgumentAndTakesTheResult) {
    const std::string ir = llvm_ir_of("fn odd(n: u32, flag: bool) -> bool {\n"
                                      "    if n == 0 { return flag }\n"
                                      "    return even(n - 1, flag)\n"
                                      "}\n"
                                      "fn even(n: u32, flag: bool) -> bool {\n"
                                      "    if n == 0 { return !flag }\n"
                                      "    return odd(n - 1, flag)\n"
                                      "}\n"
                                      "fn check(n: u32) { assert(n > 0) }\n"
                                      "fn both() { check(1) }\n");
    EXPECT_TRUE(has_in_order(definition(ir, "nex$main$odd"),
                             {"define i8 @\"nex$main$odd\"(i32 %, i8 %)",
                              " = call i8 @\"nex$main$even\"(i32 %", ", i8 %", "store i8 %"}));
    EXPECT_TRUE(has(definition(ir, "nex$main$even"), " = call i8 @\"nex$main$odd\"(i32 %"));
    EXPECT_TRUE(
        has_in_order(definition(ir, "nex$main$both"),
                     {"define void @", "  call void @\"nex$main$check\"(i32 %", "ret void"}));
}

// Both functions are a.b.c (symbols_test.cpp), and each call finds its own.
TEST(NativeCodegen, TwoFunctionsOfOneNameHaveTheirOwnSymbols) {
    const Made both = made({{.path = "a",
                             .text = "pub struct b {\n"
                                     "    x: u8\n"
                                     "    static fn c() -> u8 { return 1 }\n"
                                     "}\n"
                                     "fn method() -> u8 { return b.c() }\n"},
                            {.path = "a.b",
                             .text = "fn c() -> u8 { return 2 }\n"
                                     "fn function() -> u8 { return c() }\n"}});
    const std::string ir = emitted(both, options_for(Form::llvm_ir));
    EXPECT_TRUE(has(definition(ir, "nex$a$b$c"), "store i8 1, "));
    EXPECT_TRUE(has(definition(ir, "nex$a$b$c$2"), "store i8 2, "));
    EXPECT_TRUE(has(definition(ir, "nex$a$method"), "call i8 @\"nex$a$b$c\"()"));
    EXPECT_TRUE(has(definition(ir, "nex$a$b$function"), "call i8 @\"nex$a$b$c$2\"()"));
}

// Windows finds its way out of a function by these tables, for a debugger and a crash report.
TEST(NativeCodegen, EachFunctionHasAnUnwindTable) {
    const std::string ir = llvm_ir_of(std::string(kProgram));
    for (const std::string_view name : {"gcd", "f"}) {
        const std::string attributes =
            match(ir,
                  std::format(R"re(define [^\n]*@"nex\$main\${}"\([^\n]*\) #(\d+) )re", name))[1]
                .str();
        EXPECT_TRUE(has(match(ir, "attributes #" + attributes + R"re( = \{([^}]*)\})re")[1].str(),
                        "uwtable"));
    }
}

// ----- Exports for C (ADR 0035); exports_test.cpp calls them -----

// The LLVM IR of a library of one module "main".
[[nodiscard]] std::string library_ir(std::string source, Profile profile) {
    return emitted(made_one(std::move(source), {.for_build = true}),
                   options_for(Form::llvm_ir, profile));
}

[[nodiscard]] std::size_t count_of(std::string_view text, std::string_view part) {
    std::size_t count = 0;
    for (std::size_t found = text.find(part); found != std::string_view::npos;
         found = text.find(part, found + part.size())) {
        ++count;
    }
    return count;
}

constexpr std::string_view kDecoder{"pub enum E { missing, truncated }\n"
                                    "@export(C)\n"
                                    "pub fn size(input: View<u8>, by: u8) -> usize throws(E) {\n"
                                    "    if input.len == 0 { throw .missing }\n"
                                    "    if by > 9 { throw .truncated }\n"
                                    "    return input.len\n"
                                    "}\n"
                                    "@export(C)\n"
                                    "pub fn check(input: View<u8>) throws(E) {\n"
                                    "    if input.len == 0 { throw .missing }\n"
                                    "}\n"
                                    "@export(C)\n"
                                    "pub fn half(x: i8) -> i8 { return x / 2 }\n"};

// The function of an export is there, and C can see it.
void expect_plain_definition(const std::string& ir, std::string_view name) {
    const std::string made = definition(ir, name);
    EXPECT_FALSE(made.empty()) << name;
    EXPECT_FALSE(has(made.substr(0, made.find('(')), "internal")) << made;
    EXPECT_FALSE(has(made.substr(0, made.find('(')), "private")) << made;
}

// LLVM's verifier has seen the code of both profiles before it is printed.
TEST(NativeCodegen, AnExportIsAFunctionOfItsPlainName) {
    for (const Profile profile : kProfiles) {
        const std::string ir = library_ir(std::string(kDecoder), profile);
        for (const std::string_view name : {"size", "check", "half"}) {
            expect_plain_definition(ir, name);
        }
        // The internal function is there as before.
        EXPECT_FALSE(definition(ir, "nex$main$size").empty());
    }
}

TEST(NativeCodegen, AnExportThatDoesNotThrowForwards) {
    const std::string half = definition(library_ir(std::string(kDecoder), Profile::debug), "half");
    EXPECT_TRUE(has_in_order(
        half, {"define i8 @half(i8 %x) ", "call i8 @\"nex$main$half\"(i8 %x)", "ret i8 %"}));
    EXPECT_FALSE(has(half, "br ")) << half;
}

TEST(NativeCodegen, AnExportChecksItsArgumentsBeforeTheCall) {
    const std::string size = definition(library_ir(std::string(kDecoder), Profile::debug), "size");
    constexpr std::string_view kHead{"define i32 @size(ptr %input, i64 %input_len, i8 %by, "
                                     "ptr %out) "};
    constexpr std::string_view kCall{"call void @\"nex$main$size\"(ptr %result, ptr %input, "
                                     "i64 %input_len, i8 %by)"};
    EXPECT_TRUE(has_in_order(size, {kHead, "icmp eq ptr %out, null", "icmp eq ptr %input, null",
                                    "icmp ne i64 %input_len, 0", "i64 %input_len, 92233720368547",
                                    "br i1 ", "ret i32 3", kCall, "load i8, ptr %result"}));
    // A result of void has nowhere to go.
    EXPECT_TRUE(has(definition(library_ir(std::string(kDecoder), Profile::debug), "check"),
                    "define i32 @check(ptr %input, i64 %input_len) "));
}

TEST(NativeCodegen, AnExportStoresItsValueInOnePlace) {
    for (const Profile profile : kProfiles) {
        const std::string size = definition(library_ir(std::string(kDecoder), profile), "size");
        EXPECT_EQ(count_of(size, ", ptr %out,"), 1U) << size;
        EXPECT_TRUE(has_in_order(size, {"store i64 %", ", ptr %out, align 8"}));
    }
}

// Each of these would let LLVM trust what C says nothing of, such as the bits above a small integer
// or that a pointer is not null.
TEST(NativeCodegen, AnExportAssumesNothingOfItsParameters) {
    const std::string unoptimized = library_ir(std::string(kDecoder), Profile::debug);
    for (const std::string& ir :
         {unoptimized, library_ir(std::string(kDecoder), Profile::release)}) {
        for (const std::string_view name :
             {"size", "check", "half", "nex$main$size", "nex$main$check", "nex$main$half"}) {
            const std::string made = definition(ir, name);
            const std::string parameters =
                match(made, R"re(\ndefine [^\n]*@[^(]*(\([^\n]*) \{\n)re")[1].str();
            EXPECT_TRUE(has(parameters, "%"));
            for (const std::string_view word :
                 {"nonnull", "noalias", "zeroext", "signext", "noundef", "dereferenceable",
                  "range(", " align "}) {
                EXPECT_FALSE(has(parameters, word)) << word << " in " << parameters;
            }
        }
    }
}

// "site" and "path" are what the backend calls the constants of a trap, which are LLVM's to rename.
TEST(NativeCodegen, AnExportKeepsANameThatTheBackendUses) {
    const std::string source = "@export(C)\npub fn site(x: u8) -> u8 { return x + 1 }\n"
                               "@export(C)\npub fn path(x: u8) -> u8 { return x + 2 }\n"
                               "@export(C)\npub fn text() -> usize { return \"abc\".len }\n";
    for (const Profile profile : kProfiles) {
        const std::string ir = library_ir(source, profile);
        for (const std::string_view name : {"site", "path", "text"}) {
            EXPECT_FALSE(definition(ir, name).empty());
        }
    }
}

// So that a debugger can step from C into the Nex function.
TEST(NativeCodegen, AnExportHasTheLineOfItsFunction) {
    const std::string ir = library_ir(std::string(kDecoder), Profile::debug);
    const std::string scope = match(ir, R"re(define i32 @size\([^\n]* !dbg !(\d+) \{)re")[1].str();
    EXPECT_TRUE(has(match(ir, "\n!" + scope + " = ([^\n]*)")[1].str(),
                    "!DISubprogram(name: \"size\", linkageName: \"size\""));
    EXPECT_TRUE(std::regex_search(
        ir, std::regex("DILocation\\(line: 3, column: \\d+, scope: !" + scope + "\\)")))
        << ir;
}

// ----- Values in memory -----

// The callee must not write to the memory of its caller, and a result may be a part of an argument.
TEST(NativeCodegen, AValueInMemoryIsCopiedByTheCalleeAndGivenThroughATemporary) {
    const std::string ir = llvm_ir_of("struct P { a: u64, b: u8 }\n"
                                      "fn swap(take p: P) -> P { return p }\n"
                                      "fn twice(take p: P) -> P { return swap(p) }\n");
    const std::string swap = definition(ir, "nex$main$swap");
    EXPECT_TRUE(has(swap, "define void @\"nex$main$swap\"(ptr %, ptr %)"));
    EXPECT_TRUE(has_in_order(
        swap,
        {"%p = alloca [16 x i8], align 8",
         "call void @llvm.memmove.p0.p0.i64(ptr align 8 %p, ptr align 8 %, i64 16, i1 false)"}));
    const std::string twice = definition(ir, "nex$main$twice");
    EXPECT_TRUE(has_in_order(twice, {"%made = alloca [16 x i8], align 8",
                                     "call void @\"nex$main$swap\"(ptr %made, ptr ",
                                     "ptr align 8 %made, i64 16, i1 false)"}));
}

TEST(NativeCodegen, AnAggregateIsBuiltInATemporary) {
    const std::string made = definition(llvm_ir_of("struct P { a: u64, b: u8 }\n"
                                                   "fn f(edit p: P) { p = P { a: 1, b: 2 } }\n"),
                                        "nex$main$f");
    EXPECT_TRUE(has_in_order(made, {"%made = alloca [16 x i8], align 8", "store i64 %, ptr %made",
                                    "getelementptr i8, ptr %made, i64 8", "store i8 ",
                                    "ptr align 8 %made, i64 16, i1 false)"}));
}

TEST(NativeCodegen, AViewIsTwoScalars) {
    const std::string ir = llvm_ir_of("fn f(s: str, n: u8) -> str { return s }");
    EXPECT_TRUE(has(ir, "define { ptr, i64 } @\"nex$main$f\"(ptr %0, i64 %1, i8 %2)"));
}

TEST(NativeCodegen, AConstantIsReadOnlyAndATextIsThereOnce) {
    const std::string ir = llvm_ir_of("const word = \"twice\"\n"
                                      "fn a() -> str { return \"twice\" }\n"
                                      "fn b() -> str { return \"twice\" }\n"
                                      "fn c() -> str { return word }\n");
    const std::string text = "private unnamed_addr constant [5 x i8] c\"twice\", align 1";
    ASSERT_TRUE(has(ir, text));
    EXPECT_FALSE(ir.substr(ir.find(text) + 1).contains(text));
}

// ----- Cleanup -----

// However many functions drop a value of a type. Another object may have one of the same name.
TEST(NativeCodegen, EachTypeIsCleanedByOneInternalFunction) {
    const std::string ir = llvm_ir_of("import std.fs.{File}\n"
                                      "struct Two { x: File, y: File }\n"
                                      "fn a(take v: Two) { }\n"
                                      "fn b(take v: Two, take w: [Two; 2]) { }\n");
    const std::regex drop{R"re(define ([^\n]*)void @"?drop\$)re"};
    Strings linkages;
    for (std::sregex_iterator next(ir.begin(), ir.end(), drop); next != std::sregex_iterator();
         ++next) {
        linkages.push_back((*next)[1].str());
    }
    EXPECT_EQ(linkages, (Strings{"internal ", "internal "})) << ir;
}

// The block is called first, with the address of the struct.
TEST(NativeCodegen, TheDropOfAStructCallsItsBlockBeforeItsFields) {
    const std::string ir = emitted(made_one("import std.fs.{File}\n"
                                            "struct Guard { file: File\n drop { } }\n"
                                            "fn f(take g: Guard) { }\n",
                                            {.drop_blocks = true}),
                                   options_for(Form::llvm_ir));
    const std::size_t begin = ir.find("\ndefine internal void @\"drop$");
    ASSERT_NE(begin, std::string::npos) << ir;
    const std::string drop = without_numbers(ir.substr(begin, ir.find("\n}\n", begin) - begin));
    EXPECT_TRUE(has_in_order(
        drop, {"call void @\"nex$main$Guard", "(ptr %)", "call void @nex_rt_file_drop("}));
}

// ----- The whole module -----

// Each of these would let LLVM assume what Nex does not promise, and so drop a check.
TEST(NativeCodegen, NothingIsAssumed) {
    const std::string ir = llvm_ir_of("import std.fs.{File, IoError}\n" + std::string(kProgram) +
                                      "fn open(s: str, take old: [Option<File>; 2])"
                                      " throws(IoError) { File.open(s)?.close()? }\n"
                                      "struct P { a: [u16; 3], b: u8 }\n"
                                      "fn part(take p: P, edit q: P, i: usize) -> Option<u16> {\n"
                                      "    let one = p.a[1]\n"
                                      "    q = p\n"
                                      "    q.a[i] = one\n"
                                      "    return q.a[1..].get(i)\n"
                                      "}\n"
                                      "fn cut(s: str, i: usize) -> str { return s[i..] }\n");
    EXPECT_TRUE(has(ir, "define i64 @\"nex$main$f\"("));
    EXPECT_TRUE(has(ir, "define void @\"nex$main$part\"("));
    for (const std::string_view flag :
         {" nsw ", " nuw ", " nneg ", " exact ", " nonnull ", " noalias ", " noundef ",
          " samesign ", " disjoint ", " inbounds ", " sret", " dereferenceable"}) {
        EXPECT_FALSE(ir.contains(flag)) << flag << "in\n" << ir;
    }
}

TEST(NativeCodegen, TwoRunsGiveTheSameBytes) {
    const Made program = made_one(std::string(kProgram));
    for (const Profile profile : kProfiles) {
        for (const Form form : {Form::object, Form::assembly, Form::llvm_ir}) {
            const std::string once = emitted(program, options_for(form, profile));
            EXPECT_FALSE(once.starts_with("error: ")) << once;
            EXPECT_EQ(once, emitted(program, options_for(form, profile)));
        }
    }
}

TEST(NativeCodegen, EachFormIsWhatItSays) {
    const Made program = made_one(std::string(kProgram));
    // The machine field of a COFF object for x86-64 is 0x8664.
    EXPECT_TRUE(emitted(program, options_for(Form::object)).starts_with("\x64\x86"));
    EXPECT_TRUE(has(emitted(program, options_for(Form::assembly)), "retq"));
    EXPECT_TRUE(has(emitted(program, options_for(Form::llvm_ir)), "define "));
}

// LLVM itself would print the first error and end the process with status 1.
TEST(NativeCodegen, AnErrorThatLlvmReportsIsKept) {
    std::string errors;
    llvm::LLVMContext context;
    collect_errors(context, errors);
    context.emitError("the first");
    context.emitError("the second");
    EXPECT_TRUE(has_in_order(errors, {"the first\n", "the second\n"}));
}

// ----- What is not lowered yet -----

TEST(NativeCodegen, WhatIsNotLoweredIsNamed) {
    const auto refusal = [](std::string source) { return llvm_ir_of(std::move(source)); };
    EXPECT_EQ(refusal("fn f(take s: String) { }"),
              "error: main.f: the native backend does not lower a String yet");
    EXPECT_EQ(refusal("fn f(take b: Vec<String>) { }"),
              "error: the native backend does not lower the cleanup of a String yet");
    EXPECT_EQ(refusal("test \"t\" { expect.equal(1, 2) }"),
              "error: \"t\": the native backend does not lower expect_equal yet");
}

// Each spread doubles the constant before it, so a few lines stand for more than fits in memory.
TEST(NativeCodegen, AConstantThatIsTooLargeIsRefused) {
    const auto doubled = [](unsigned times) {
        Builder b;
        ir::ConstantId last =
            b.constant({.value = ir::ArrayConstant{{{.value = b.constant({.value = number(0)})}}}});
        for (unsigned at = 0; at < times; ++at) {
            last = b.constant({.value = ir::ArrayConstant{{{.value = last, .spread = true},
                                                           {.value = last, .spread = true}}}});
        }
        const TypeId bytes = b.array(b.type(TypeKind::u8), std::uint64_t{1} << times);
        const ir::GlobalId big = b.global("main.big", bytes, last);
        const FunctionId f = b.function("main.f", b.type(TypeKind::void_type));
        const SlotId copy = b.slot(f, bytes);
        const BlockId body = b.block(f);
        b.emit(f, body, ir::Copy{.dst = at(copy), .source = at(big)});
        b.end(f, body, ir::Return{});
        return emitted(b.module(), SourceMap{}, options_for(Form::llvm_ir));
    };
    EXPECT_TRUE(has(doubled(4), "[16 x i8] zeroinitializer, align 1"));
    EXPECT_EQ(doubled(27), "error: main.f: main.big: a constant is larger than 67108864 bytes");
    // The slot that would take it is refused first.
    EXPECT_EQ(doubled(60), "error: main.f: a value is too large for the native backend");
}

// LLVM reserves some names that start with "llvm.", and a module of Nex may be called that.
TEST(NativeCodegen, AConstantOfAModuleCalledLlvmIsNoNameOfLlvm) {
    const Made of = made({{.path = "llvm",
                           .text = "const used: [u8; 2] = [1, 2]\n"
                                   "fn f() -> View<u8> { return used }\n"}});
    EXPECT_TRUE(has(emitted(of, options_for(Form::llvm_ir)), "@\"const$llvm.used\""));
}

// Lowering makes a global as soon as a constant is named, so one that nothing reads may be there.
TEST(NativeCodegen, ATooLargeConstantThatNothingReadsIsLeftOut) {
    Builder b;
    const ir::ConstantId zero = b.constant({.value = number(0)});
    const ir::ConstantId one = b.constant({.value = ir::ArrayConstant{{{.value = zero}}}});
    static_cast<void>(
        b.global("main.big", b.array(b.type(TypeKind::u8), std::uint64_t{1} << 27U), one));
    const std::string ir = emitted(b.module(), SourceMap{}, options_for(Form::llvm_ir));
    EXPECT_FALSE(has(ir, "error:")) << ir;
    EXPECT_FALSE(has(ir, "const$main.big")) << ir;
}

TEST(NativeCodegen, AValueThatIsTooLargeIsRefused) {
    Builder b;
    const FunctionId f = b.function("main.f", b.type(TypeKind::void_type));
    static_cast<void>(b.slot(f, b.array(b.type(TypeKind::u8), std::uint64_t{1} << 31U), "large"));
    b.end(f, b.block(f), ir::Return{});
    EXPECT_EQ(emitted(b.module(), SourceMap{}, options_for(Form::object)),
              "error: main.f: a value is too large for the native backend");
}

TEST(NativeCodegen, AFunctionWithoutABodyIsRefused) {
    Builder builder;
    static_cast<void>(builder.function("main.f", builder.type(TypeKind::void_type)));
    EXPECT_EQ(emitted(builder.module(), SourceMap{}, options_for(Form::object)),
              "error: main.f: the native backend does not lower a function without a body yet");
}

// A trap that cannot say where it is would be a fault of the compiler, not of the program.
TEST(NativeCodegen, ATrapWithoutASourceIsRefused) {
    Builder builder;
    const TypeId boolean = builder.type(TypeKind::boolean);
    const FunctionId f = builder.function("main.f", builder.type(TypeKind::void_type));
    const SlotId flag = builder.slot(f, boolean, "flag");
    builder.get(f).parameters = {flag};
    const BlockId body = builder.block(f);
    builder.emit(f, body, ir::CheckAssert{.condition = flag});
    builder.end(f, body, ir::Return{});
    EXPECT_EQ(emitted(builder.module(), SourceMap{}, options_for(Form::object)),
              "error: main.f: an instruction that can trap has no valid source range");
}

}  // namespace
}  // namespace nex::native
