// The test interpreter on hand-built IR. Expected values and event orders are written by hand from
// the reference (Cleanup order, Traps and runtime failure), never taken from a run.
#include "expect_same.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "ir_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir::fixture {
namespace {

using eval::Outcome;
using eval::Script;
using eval::Value;

using Lines = std::vector<std::string>;

// What a run came to, in one line, for a test to compare and a failure to show.
std::string summary(const Outcome& outcome) {
    if (const auto* trap = std::get_if<eval::Trap>(&outcome.end)) {
        using enum TrapKind;
        switch (trap->kind) {
            case overflow:
                return "trap overflow";
            case zero_divisor:
                return "trap zero_divisor";
            case index:
                return "trap index";
            case range:
                return "trap range";
            case assertion:
                return "trap assertion";
            case no_capacity:
                return "trap no_capacity";
        }
    }
    if (const auto* fault = std::get_if<eval::Fault>(&outcome.end)) {
        return "fault: " + fault->message;
    }
    if (const auto* limit = std::get_if<eval::LimitReached>(&outcome.end)) {
        return limit->kind == eval::LimitKind::steps ? "limit steps" : "limit depth";
    }
    const auto& value = std::get<Value>(outcome.end);
    if (const auto* number = std::get_if<eval::Number>(&value.data)) {
        return std::format("{}{}", number->negative ? "-" : "", number->magnitude);
    }
    if (const auto* flag = std::get_if<bool>(&value.data)) {
        return *flag ? "true" : "false";
    }
    return std::holds_alternative<std::monostate>(value.data) ? "nothing" : "a value";
}

Lines lines(const Outcome& outcome) {
    Lines out;
    for (const eval::Event& event : outcome.events) {
        out.push_back(eval::to_string(event));
    }
    return out;
}

// A function m.f of one block, and the types that the tests use.
struct BodyParts {
    Builder b;
    TypeId nothing = b.type(TypeKind::void_type);
    TypeId boolean = b.type(TypeKind::boolean);
    TypeId u8 = b.type(TypeKind::u8);
    TypeId usize = b.type(TypeKind::usize);
    TypeId str = b.type(TypeKind::str);
    TypeId file = b.type(TypeKind::file);
    TypeId error = b.enumeration("IoError", {{.name = "failed", .payloads = {}}});
    TypeId opened = b.enumeration("Result<File, IoError>", {{.name = "ok", .payloads = {file}},
                                                            {.name = "err", .payloads = {error}}});
    TypeId done = b.enumeration("Result<void, IoError>", {{.name = "ok", .payloads = {}},
                                                          {.name = "err", .payloads = {error}}});
    FunctionId f = b.function("m.f", nothing);
    BlockId entry = b.block(f);
};

// What it needs to grow and to run.
struct Body : BodyParts {
    SlotId slot(TypeId type, std::string name = {}) { return b.slot(f, type, std::move(name)); }

    SlotId parameter(TypeId type, std::string name = {}) {
        const SlotId made = slot(type, std::move(name));
        b.get(f).parameters.push_back(made);
        return made;
    }

    SlotId result(TypeId type) {
        const SlotId made = slot(type, "$ret");
        b.get(f).result = made;
        b.get(f).result_type = type;
        return made;
    }

    // Each instruction has the span of its number in the block.
    void emit(InstructionData data) { emit(entry, std::move(data)); }

    void emit(BlockId into, InstructionData data) {
        b.emit(f, into, std::move(data));
        std::vector<Instruction>& all = b.get(f).blocks[into.index].instructions;
        const auto number = static_cast<std::uint32_t>(all.size());
        all.back().span = {.begin = number, .end = number + 1};
    }

    // The entry block returns where nothing else ends it.
    Outcome run(std::vector<Value> arguments = {}, const Script& script = {},
                const eval::Limits& limits = {}) {
        Terminator& end = b.get(f).blocks[0].terminator;
        if (std::holds_alternative<std::monostate>(end)) {
            end = Return{};
        }
        return eval::run(b.module(), f, std::move(arguments), script, limits);
    }
};

std::string calculate(BinaryOp op, TypeKind kind, Value lhs, Value rhs) {
    Body body;
    const TypeId type = body.b.type(kind);
    const SlotId a = body.parameter(type);
    const SlotId b = body.parameter(type);
    const SlotId out = body.result(type);
    body.emit(Binary{.op = op, .dst = out, .lhs = a, .rhs = b});
    return summary(body.run({std::move(lhs), std::move(rhs)}));
}

Value plus(std::uint64_t magnitude) { return eval::number(magnitude); }

Value minus(std::uint64_t magnitude) { return eval::number(magnitude, true); }

// ----- Arithmetic -----

struct Extremes {
    TypeKind kind;
    std::uint64_t least;  // the magnitude of the minimum
    std::uint64_t most;
};

constexpr std::array kSigned{
    Extremes{.kind = TypeKind::i8, .least = 128, .most = 127},
    Extremes{.kind = TypeKind::i16, .least = 32768, .most = 32767},
    Extremes{.kind = TypeKind::i32, .least = 2147483648, .most = 2147483647},
    Extremes{.kind = TypeKind::i64, .least = 9223372036854775808U, .most = 9223372036854775807U},
    Extremes{.kind = TypeKind::isize, .least = 9223372036854775808U, .most = 9223372036854775807U},
};

constexpr std::array kUnsigned{
    Extremes{.kind = TypeKind::u8, .least = 0, .most = 255},
    Extremes{.kind = TypeKind::u16, .least = 0, .most = 65535},
    Extremes{.kind = TypeKind::u32, .least = 0, .most = 4294967295},
    Extremes{.kind = TypeKind::u64, .least = 0, .most = 18446744073709551615U},
    Extremes{.kind = TypeKind::usize, .least = 0, .most = 18446744073709551615U},
};

// IR-DIV: the owner's decision 6.
TEST(IrEval, AMinimumDividedByMinusOneTrapsAndItsRemainderIsZero) {
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(calculate(BinaryOp::div, kind, minus(least), minus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::rem, kind, minus(least), minus(1)), "0");
        EXPECT_EQ(calculate(BinaryOp::div, kind, minus(least), plus(1)), std::format("-{}", least));
        EXPECT_EQ(calculate(BinaryOp::div, kind, plus(most), minus(1)), std::format("-{}", most));
    }
}

TEST(IrEval, AZeroDivisorTrapsWhereSigned) {
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(calculate(BinaryOp::div, kind, minus(least), plus(0)), "trap zero_divisor");
        EXPECT_EQ(calculate(BinaryOp::rem, kind, minus(least), plus(0)), "trap zero_divisor");
    }
}

TEST(IrEval, AZeroDivisorTrapsWhereUnsigned) {
    for (const auto& [kind, least, most] : kUnsigned) {
        EXPECT_EQ(calculate(BinaryOp::div, kind, plus(most), plus(0)), "trap zero_divisor");
        EXPECT_EQ(calculate(BinaryOp::rem, kind, plus(most), plus(0)), "trap zero_divisor");
    }
}

TEST(IrEval, DivisionGoesTowardZero) {
    EXPECT_EQ(calculate(BinaryOp::div, TypeKind::i32, minus(7), plus(2)), "-3");
    EXPECT_EQ(calculate(BinaryOp::rem, TypeKind::i32, minus(7), plus(2)), "-1");
    EXPECT_EQ(calculate(BinaryOp::div, TypeKind::i32, plus(7), minus(2)), "-3");
    EXPECT_EQ(calculate(BinaryOp::rem, TypeKind::i32, plus(7), minus(2)), "1");
    EXPECT_EQ(calculate(BinaryOp::div, TypeKind::i32, minus(1), plus(2)), "0");
}

TEST(IrEval, SignedAdditionTrapsPastEitherEndOfItsType) {
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(calculate(BinaryOp::add, kind, plus(most), plus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::add, kind, minus(least), minus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::add, kind, minus(least), plus(most)), "-1");
    }
}

TEST(IrEval, SignedSubtractionTrapsPastEitherEndOfItsType) {
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(calculate(BinaryOp::sub, kind, minus(least), plus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::sub, kind, minus(1), plus(most)), std::format("-{}", least));
    }
}

TEST(IrEval, SignedMultiplicationTrapsPastEitherEndOfItsType) {
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(calculate(BinaryOp::mul, kind, minus(least), minus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::mul, kind, plus(most), plus(2)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::mul, kind, plus(most), minus(1)), std::format("-{}", most));
    }
}

TEST(IrEval, UnsignedArithmeticTrapsPastEitherEndOfItsType) {
    for (const auto& [kind, least, most] : kUnsigned) {
        EXPECT_EQ(calculate(BinaryOp::add, kind, plus(most), plus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::add, kind, plus(most - 1), plus(1)), std::format("{}", most));
        EXPECT_EQ(calculate(BinaryOp::sub, kind, plus(0), plus(1)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::sub, kind, plus(most), plus(most)), "0");
    }
}

TEST(IrEval, UnsignedMultiplicationTrapsPastTheEndOfItsType) {
    for (const auto& [kind, least, most] : kUnsigned) {
        EXPECT_EQ(calculate(BinaryOp::mul, kind, plus(most), plus(most)), "trap overflow");
        EXPECT_EQ(calculate(BinaryOp::mul, kind, plus(most), plus(0)), "0");
    }
}

TEST(IrEval, Negation) {
    const auto negate = [](TypeKind kind, Value value) {
        Body body;
        const SlotId x = body.parameter(body.b.type(kind));
        const SlotId out = body.result(body.b.type(kind));
        body.emit(Unary{.op = UnaryOp::neg, .dst = out, .operand = x});
        return summary(body.run({std::move(value)}));
    };
    for (const auto& [kind, least, most] : kSigned) {
        EXPECT_EQ(negate(kind, minus(least)), "trap overflow");
        EXPECT_EQ(negate(kind, plus(most)), std::format("-{}", most));
        EXPECT_EQ(negate(kind, minus(1)), "1");
        EXPECT_EQ(negate(kind, plus(0)), "0");
    }
}

TEST(IrEval, ComparisonsAndNot) {
    struct Row {
        CompareOp op;
        std::string_view less;  // -3 and 2
        std::string_view equal;
        std::string_view greater;  // -2 and -3
    };

    const auto compare = [](CompareOp op, Value lhs, Value rhs) {
        Body body;
        const TypeId type = body.b.type(TypeKind::i16);
        const SlotId a = body.parameter(type);
        const SlotId b = body.parameter(type);
        const SlotId out = body.result(body.boolean);
        body.emit(Compare{.op = op, .dst = out, .lhs = a, .rhs = b});
        return summary(body.run({std::move(lhs), std::move(rhs)}));
    };
    using enum CompareOp;
    for (const Row& row : {Row{.op = eq, .less = "false", .equal = "true", .greater = "false"},
                           Row{.op = ne, .less = "true", .equal = "false", .greater = "true"},
                           Row{.op = lt, .less = "true", .equal = "false", .greater = "false"},
                           Row{.op = le, .less = "true", .equal = "true", .greater = "false"},
                           Row{.op = gt, .less = "false", .equal = "false", .greater = "true"},
                           Row{.op = ge, .less = "false", .equal = "true", .greater = "true"}}) {
        EXPECT_EQ(compare(row.op, minus(3), plus(2)), row.less) << to_string(row.op);
        EXPECT_EQ(compare(row.op, minus(3), minus(3)), row.equal) << to_string(row.op);
        EXPECT_EQ(compare(row.op, minus(2), minus(3)), row.greater) << to_string(row.op);
    }

    Body body;
    const SlotId x = body.parameter(body.boolean);
    const SlotId out = body.result(body.boolean);
    const SlotId same = body.slot(body.boolean);
    body.emit(Compare{.op = eq, .dst = same, .lhs = x, .rhs = x});
    body.emit(Unary{.op = UnaryOp::logical_not, .dst = out, .operand = same});
    EXPECT_EQ(summary(body.run({Value{.data = false}})), "false");
}

TEST(IrEval, ConvertKeepsTheValue) {
    Body body;
    const SlotId x = body.parameter(body.b.type(TypeKind::i8));
    const SlotId out = body.result(body.b.type(TypeKind::i64));
    body.emit(Convert{.dst = out, .operand = x});
    EXPECT_EQ(summary(body.run({minus(128)})), "-128");
}

// ----- Checks and control flow -----

// Runs the check that make gives on three sizes. A trap must have the span of the check.
template <class Make>
std::string check(Make make, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    Body body;
    const SlotId x = body.parameter(body.usize);
    const SlotId y = body.parameter(body.usize);
    const SlotId z = body.parameter(body.usize);
    const SlotId unused = body.slot(body.boolean);
    body.emit(Const{.dst = unused, .value = true});
    body.emit(make(x, y, z));
    const Outcome outcome = body.run({plus(a), plus(b), plus(c)});
    if (const auto* trap = std::get_if<eval::Trap>(&outcome.end)) {
        EXPECT_EQ(trap->span.begin, 2U);
    }
    return summary(outcome);
}

TEST(IrEval, AnIndexOrRangeCheckTrapsWithItsKindAndSpan) {
    const auto index = [](SlotId x, SlotId y, SlotId /*z*/) {
        return CheckIndex{.index = x, .length = y};
    };
    EXPECT_EQ(check(index, 2, 3, 0), "nothing");
    EXPECT_EQ(check(index, 3, 3, 0), "trap index");
    const auto range = [](SlotId x, SlotId y, SlotId z) {
        return CheckRange{.lower = x, .upper = y, .length = z};
    };
    EXPECT_EQ(check(range, 3, 3, 3), "nothing");
    EXPECT_EQ(check(range, 3, 2, 3), "trap range");
    EXPECT_EQ(check(range, 2, 4, 3), "trap range");
}

TEST(IrEval, ABoundCheckTrapsWithItsKindAndSpan) {
    for (const auto& [kind, name] :
         {std::pair{TrapKind::index, "trap index"}, std::pair{TrapKind::range, "trap range"}}) {
        const auto bound = [kind](SlotId x, SlotId y, SlotId /*z*/) {
            return CheckBound{.kind = kind, .offset = x, .length = y};
        };
        EXPECT_EQ(check(bound, 3, 3, 0), "nothing");
        EXPECT_EQ(check(bound, 4, 3, 0), name);
    }
}

TEST(IrEval, AFalseAssertTraps) {
    Body body;
    const SlotId condition = body.parameter(body.boolean);
    body.emit(CheckAssert{.condition = condition});
    EXPECT_EQ(summary(body.run({Value{.data = true}})), "nothing");
    EXPECT_EQ(summary(body.run({Value{.data = false}})), "trap assertion");
}

// 1 + 2 + ... + n, with a branch back.
TEST(IrEval, ALoop) {
    Body body;
    const SlotId n = body.parameter(body.usize);
    const SlotId sum = body.result(body.usize);
    const SlotId one = body.slot(body.usize);
    const SlotId more = body.slot(body.boolean);
    const BlockId test = body.b.block(body.f);
    const BlockId pass = body.b.block(body.f);
    const BlockId after = body.b.block(body.f);
    body.emit(Const{.dst = sum, .value = number(0)});
    body.emit(Const{.dst = one, .value = number(1)});
    body.b.end(body.f, body.entry, Jump{test});
    body.emit(test, Compare{.op = CompareOp::ge, .dst = more, .lhs = n, .rhs = one});
    body.b.end(body.f, test, Branch{.condition = more, .on_true = pass, .on_false = after});
    body.emit(pass, Binary{.op = BinaryOp::add, .dst = sum, .lhs = sum, .rhs = n});
    body.emit(pass, Binary{.op = BinaryOp::sub, .dst = n, .lhs = n, .rhs = one});
    body.b.end(body.f, pass, Jump{test});
    body.b.end(body.f, after, Return{});
    const Outcome outcome = body.run({plus(10)});
    EXPECT_EQ(summary(outcome), "55");
    EXPECT_EQ(lines(outcome), Lines{"called m.f"});
}

TEST(IrEval, ALoopWithoutAnEndReachesTheStepLimit) {
    Body body;
    body.b.end(body.f, body.entry, Jump{body.entry});
    EXPECT_EQ(summary(body.run()), "limit steps");
}

// The last step of a run is its return.
TEST(IrEval, TheStepLimitIsExact) {
    Body body;
    const SlotId flag = body.slot(body.boolean);
    body.emit(Const{.dst = flag, .value = true});
    EXPECT_EQ(summary(body.run({}, {}, {.steps = 2})), "nothing");
    EXPECT_EQ(summary(body.run({}, {}, {.steps = 1})), "limit steps");
}

TEST(IrEval, FaultsOfTheRunItself) {
    Body reached;
    reached.b.end(reached.f, reached.entry, Unreachable{});
    EXPECT_TRUE(summary(reached.run()).starts_with("fault: unreachable"));

    Body wrong;
    const SlotId flag = wrong.slot(wrong.boolean);
    wrong.emit(Const{.dst = flag, .value = number(1)});
    EXPECT_TRUE(summary(wrong.run()).starts_with("fault: the module does not verify"));

    Body arguments;
    const SlotId byte = arguments.parameter(arguments.u8);
    static_cast<void>(byte);
    EXPECT_TRUE(summary(arguments.run()).starts_with("fault: the arguments"));
    EXPECT_TRUE(summary(arguments.run({Value{.data = true}})).starts_with("fault: the arguments"));
    EXPECT_TRUE(summary(arguments.run({plus(256)})).starts_with("fault: the arguments"));
    EXPECT_EQ(summary(arguments.run({plus(255)})), "nothing");

    // More elements than room.
    Body overfull;
    static_cast<void>(overfull.parameter(overfull.b.vec(overfull.u8)));
    EXPECT_TRUE(
        summary(overfull.run({Value{
                    .data = eval::FakeVec{.resource = 0, .capacity = 0, .elements = {plus(1)}}}}))
            .starts_with("fault: the arguments"));

    EXPECT_TRUE(summary(eval::run(arguments.b.module(), FunctionId{9}, {}, {}))
                    .starts_with("fault: there is no such function"));
}

// An enum that is still being built, a case that is not there, and parts too few or too many.
TEST(IrEval, ArgumentsOfTheWrongShapeAreRefused) {
    const auto run = [](auto type_of, Value value) {
        Body body;
        static_cast<void>(body.parameter(type_of(body)));
        return summary(body.run({std::move(value)}));
    };
    const auto refuses = [&run](auto type_of, Value value) {
        EXPECT_EQ(run(type_of, std::move(value)),
                  "fault: the arguments are not of the types of the parameters");
    };
    const auto error = [](Body& body) { return body.error; };
    EXPECT_EQ(run(error, eval::chosen(0)), "nothing");
    refuses(error, Value{.data = eval::Chosen{.case_index = 0, .payloads = {}, .set = false}});
    refuses(error, eval::chosen(1));

    const auto array = [](Body& body) { return body.b.array(body.u8, 2); };
    EXPECT_EQ(run(array, eval::parts({plus(1), plus(2)})), "nothing");
    refuses(array, eval::parts({plus(1)}));
    refuses(array, eval::parts({plus(1), plus(2), plus(3)}));

    const auto structure = [](Body& body) {
        return body.b.structure("m.S",
                                {{.name = "a", .type = body.u8}, {.name = "b", .type = body.u8}});
    };
    EXPECT_EQ(run(structure, eval::parts({plus(1), plus(2)})), "nothing");
    refuses(structure, eval::parts({plus(1)}));
    refuses(structure, eval::parts({plus(1), plus(2), plus(3)}));

    const auto payload = [](Body& body) {
        return body.b.enumeration("m.E", {{.name = "one", .payloads = {body.u8}}});
    };
    EXPECT_EQ(run(payload, eval::chosen(0, {plus(1)})), "nothing");
    refuses(payload, eval::chosen(0));
    refuses(payload, eval::chosen(0, {plus(1), plus(2)}));
}

// ----- Held and empty -----

Value file(std::uint32_t resource, std::string name) {
    return eval::file(resource, std::move(name));
}

// The run ends in a fault whose message has the words.
void expect_fault(const Outcome& outcome, std::string_view words) {
    const auto* fault = std::get_if<eval::Fault>(&outcome.end);
    ASSERT_NE(fault, nullptr) << summary(outcome) << ", not a fault: " << words;
    EXPECT_TRUE(fault->message.contains(words)) << fault->message;
}

// IR-FAULT, on a function with a held File x and an empty one y.
TEST(IrEval, MisuseOfAHeldOrEmptyValueFaults) {
    const auto run = [](std::vector<InstructionData> (*make)(SlotId x, SlotId y)) {
        Body body;
        const SlotId x = body.parameter(body.file, "x");
        const SlotId y = body.slot(body.file, "y");
        for (InstructionData& data : make(x, y)) {
            body.emit(std::move(data));
        }
        return body.run({file(0, "a")});
    };
    using Code = std::vector<InstructionData>;
    expect_fault(run([](SlotId, SlotId y) { return Code{Drop{at(y)}}; }), "y is dropped");
    expect_fault(run([](SlotId x, SlotId) { return Code{Drop{at(x)}, Drop{at(x)}}; }),
                 "x is dropped");
    expect_fault(run([](SlotId x, SlotId y) { return Code{Move{.dst = at(x), .source = at(y)}}; }),
                 "y is moved");
    expect_fault(run([](SlotId x, SlotId y) {
                     return Code{Move{.dst = at(y), .source = at(x)}, Drop{at(x)}};
                 }),
                 "x is dropped");
    expect_fault(run([](SlotId, SlotId) { return Code{}; }), "returns while x");
    expect_fault(run([](SlotId x, SlotId y) { return Code{Move{.dst = at(y), .source = at(x)}}; }),
                 "returns while y");

    const Outcome moved = run(
        [](SlotId x, SlotId y) { return Code{Move{.dst = at(y), .source = at(x)}, Drop{at(y)}}; });
    EXPECT_EQ(summary(moved), "nothing");
    EXPECT_EQ(lines(moved), (Lines{"called m.f", "cleaned 0 a"}));
}

TEST(IrEval, OverwritingAHeldValueFaults) {
    Body body;
    const SlotId x = body.parameter(body.file, "x");
    const SlotId y = body.parameter(body.file, "y");
    body.emit(Move{.dst = at(x), .source = at(y)});
    const Outcome outcome = body.run({file(0, "a"), file(1, "b")});
    expect_fault(outcome, "x is overwritten");
    EXPECT_EQ(lines(outcome), Lines{"called m.f"});
}

TEST(IrEval, AFaultNamesItsFunctionAndBlock) {
    Body body;
    const SlotId y = body.slot(body.file, "y");
    const BlockId second = body.b.block(body.f);
    body.b.end(body.f, body.entry, Jump{second});
    body.emit(second, Drop{at(y)});
    body.b.end(body.f, second, Return{});
    const Outcome outcome = body.run();
    const auto* fault = std::get_if<eval::Fault>(&outcome.end);
    ASSERT_NE(fault, nullptr);
    EXPECT_EQ(fault->function, body.f);
    EXPECT_EQ(fault->block, second);
}

// Scalars are held or empty too.
TEST(IrEval, ReadingAnEmptyScalarFaults) {
    Body copied;
    const SlotId from = copied.slot(copied.u8, "from");
    const SlotId to = copied.slot(copied.u8, "to");
    copied.emit(Copy{.dst = at(to), .source = at(from)});
    expect_fault(copied.run(), "from is copied");

    Body moved;
    const SlotId x = moved.parameter(moved.u8, "x");
    const SlotId y = moved.slot(moved.u8, "y");
    const SlotId out = moved.result(moved.u8);
    moved.emit(Move{.dst = at(y), .source = at(x)});
    moved.emit(Binary{.op = BinaryOp::add, .dst = out, .lhs = y, .rhs = x});
    expect_fault(moved.run({plus(1)}), "x is read");

    Body result;
    static_cast<void>(result.result(result.u8));
    expect_fault(result.run(), "returns without a result");
}

// A copy leaves its source, and a scalar may be written over.
TEST(IrEval, CopiesAndScalarStores) {
    Body body;
    const SlotId x = body.parameter(body.u8);
    const SlotId y = body.slot(body.u8);
    const SlotId out = body.result(body.u8);
    body.emit(Const{.dst = y, .value = number(9)});
    body.emit(Copy{.dst = at(y), .source = at(x)});
    body.emit(Binary{.op = BinaryOp::add, .dst = out, .lhs = x, .rhs = y});
    EXPECT_EQ(summary(body.run({plus(4)})), "8");
}

// IR-TRAP: no cleanup event follows a trap.
TEST(IrEval, NothingIsCleanedAfterATrap) {
    Body body;
    const SlotId x = body.parameter(body.file);
    const SlotId no = body.slot(body.boolean);
    body.emit(Const{.dst = no, .value = false});
    body.emit(CheckAssert{.condition = no});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({file(0, "a")});
    EXPECT_EQ(summary(outcome), "trap assertion");
    EXPECT_EQ(lines(outcome), Lines{"called m.f"});
}

// ----- Drops -----

Lines drops(Body& body, TypeId type, Value value) {
    const SlotId x = body.parameter(type, "x");
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({std::move(value)});
    EXPECT_EQ(summary(outcome), "nothing");
    return lines(outcome);
}

// The owner's decision 4: fields in reverse declaration order, elements last to first. A Vec
// goes after its elements.
TEST(IrEval, ADropWalksThePartsInReverse) {
    Body body;
    const TypeId box =
        body.b.structure("m.Box", {{.name = "a", .type = body.file},
                                   {.name = "n", .type = body.u8},
                                   {.name = "bc", .type = body.b.vec(body.file)},
                                   {.name = "de", .type = body.b.array(body.file, 2)},
                                   {.name = "s", .type = body.b.type(TypeKind::string)}});
    EXPECT_EQ(drops(body, box,
                    eval::parts({file(0, "a"), plus(1), eval::vec(3, {file(1, "b"), file(2, "c")}),
                                 eval::parts({file(4, "d"), file(5, "e")}), eval::string(6, "t")})),
              (Lines{"called m.f", "cleaned 6 String", "cleaned 5 e", "cleaned 4 d", "cleaned 2 c",
                     "cleaned 1 b", "released 0 provider 0 size 16 align 8", "cleaned 3 Vec",
                     "cleaned 0 a"}));
}

// IR-PARTS: the active case alone, its payloads in reverse.
TEST(IrEval, ADropFollowsTheActiveCase) {
    Body ok;
    EXPECT_EQ(drops(ok, ok.opened, eval::chosen(kResultOk, {file(0, "a")})),
              (Lines{"called m.f", "cleaned 0 a"}));
    Body err;
    EXPECT_EQ(drops(err, err.opened, eval::chosen(kResultErr, {eval::chosen(0)})),
              Lines{"called m.f"});
    Body two;
    const TypeId pair =
        two.b.enumeration("m.E", {{.name = "one", .payloads = {two.file}},
                                  {.name = "two", .payloads = {two.file, two.file}}});
    EXPECT_EQ(drops(two, pair, eval::chosen(1, {file(0, "a"), file(1, "b")})),
              (Lines{"called m.f", "cleaned 1 b", "cleaned 0 a"}));
}

// ----- The drop block of a struct (ADR 0057, rows 14, 19, 20, 24 and 30) -----

// The function of the block of m.Guard { n: u8, file: File }, which calls m.seen and then does what
// the test adds to it.
struct GuardedParts : Body {
    TypeId guard =
        b.structure("m.Guard", {{.name = "n", .type = u8}, {.name = "file", .type = file}});
    FunctionId seen = b.function("m.seen", nothing);
    FunctionId drop = b.function("m.drop", nothing);
    SlotId self = b.slot(drop, b.reference(guard), "self");
    BlockId block = b.block(drop);
};

struct Guarded : GuardedParts {
    Guarded() {
        b.end(seen, b.block(seen), Return{});
        b.get(drop).parameters = {self};
        b.emit(drop, block, Call{.dst = std::nullopt, .callee = seen, .arguments = {}});
        b.end(drop, block, Return{});
        b.module().structs[0].drop = drop;
    }
};

Value guard(std::uint32_t resource, std::string name) {
    return eval::parts({plus(1), file(resource, std::move(name))});
}

// The function returns before the fields are cleaned up, and each value has its own run.
TEST(IrEval, ADropRunsTheBlockOfEachStructBeforeItsFields) {
    Guarded body;
    const TypeId outer = body.b.structure(
        "m.Outer", {{.name = "one", .type = body.guard},
                    {.name = "some", .type = body.b.vec(body.b.array(body.guard, 2))},
                    {.name = "last",
                     .type = body.b.enumeration(
                         "m.E", {{.name = "none", .payloads = {}},
                                 {.name = "two", .payloads = {body.file, body.guard}}})}});
    EXPECT_EQ(drops(body, outer,
                    eval::parts({guard(0, "a"),
                                 eval::vec(1, {eval::parts({guard(2, "b"), guard(3, "c")})}),
                                 eval::chosen(1, {file(4, "d"), guard(5, "e")})})),
              (Lines{"called m.f", "called m.drop", "called m.seen", "cleaned 5 e", "cleaned 4 d",
                     "called m.drop", "called m.seen", "cleaned 3 c", "called m.drop",
                     "called m.seen", "cleaned 2 b", "released 0 provider 0 size 32 align 8",
                     "cleaned 1 Vec", "called m.drop", "called m.seen", "cleaned 0 a"}));
}

// The block works on the value itself: the file that it stores is the one that is cleaned up.
TEST(IrEval, ADropBlockChangesTheValueThatIsCleaned) {
    Guarded body;
    const SlotId fresh = body.b.slot(body.drop, body.opened);
    const SlotId name = body.b.slot(body.drop, body.str);
    const Place held = at(body.self, {deref(), field(1)});
    for (const InstructionData& data : {
             InstructionData{Const{.dst = name, .value = "new"}},
             InstructionData{
                 CallBuiltin{.dst = at(fresh), .builtin = Builtin::file_open, .arguments = {name}}},
             InstructionData{Drop{held}},
             InstructionData{Move{.dst = held, .source = at(fresh, {payload(kResultOk, 0)})}},
         }) {
        body.b.emit(body.drop, body.block, data);
    }
    EXPECT_EQ(drops(body, body.guard, guard(0, "old")),
              (Lines{"called m.f", "called m.drop", "called m.seen", "opened 1 new",
                     "cleaned 0 old", "cleaned 1 new"}));
}

TEST(IrEval, ATrapInADropBlockCleansNothingMore) {
    Guarded body;
    const SlotId no = body.b.slot(body.drop, body.boolean);
    body.b.emit(body.drop, body.block, Const{.dst = no, .value = false});
    body.b.emit(body.drop, body.block, CheckAssert{.condition = no});
    const SlotId x = body.parameter(body.guard);
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({guard(0, "a")});
    EXPECT_EQ(summary(outcome), "trap assertion");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "called m.drop", "called m.seen"}));
}

// What a built-in cleans up has its block run too.
TEST(IrEval, ABuiltinRunsTheDropBlocksOfWhatItCleans) {
    Guarded clear;
    const TypeId guards = clear.b.vec(clear.guard);
    const SlotId held = clear.parameter(clear.b.reference(guards));
    clear.emit(
        CallBuiltin{.dst = std::nullopt, .builtin = Builtin::vec_clear, .arguments = {held}});
    const auto vec = eval::store(eval::vec(0, {guard(1, "a"), guard(2, "b")}));
    const Outcome cleared = clear.run({eval::reference_to(vec)});
    expect_same(summary(cleared), "nothing");
    expect_same(lines(cleared), Lines{"called m.f", "called m.drop", "called m.seen", "cleaned 2 b",
                                      "called m.drop", "called m.seen", "cleaned 1 a"});
    expect_same(vec->value, eval::vec(0, {}, 2));

    for (const Builtin builtin : {Builtin::vec_push, Builtin::vec_insert}) {
        Guarded body;
        std::vector<SlotId> arguments{body.parameter(body.b.reference(body.b.vec(body.guard)))};
        std::vector<Value> values{eval::reference_to(eval::store(eval::vec(0)))};
        if (builtin == Builtin::vec_insert) {
            arguments.push_back(body.parameter(body.usize));
            values.push_back(plus(0));
        }
        arguments.push_back(body.parameter(body.guard));
        values.push_back(guard(1, "a"));
        const SlotId result = body.result(body.done);
        body.emit(CallBuiltin{.dst = at(result), .builtin = builtin, .arguments = arguments});
        const Outcome failed = body.run(std::move(values), {.failing_allocations = {0}});
        expect_same(summary(failed), "a value");
        expect_same(lines(failed),
                    Lines{"called m.f", "called m.drop", "called m.seen", "cleaned 1 a"});
    }
}

// The failure keeps the error as it was before its cleanup.
TEST(IrEval, AFailTestRunsTheDropBlockOfItsError) {
    Guarded body;
    body.b.get(body.f).test = true;
    const SlotId error = body.parameter(body.guard);
    body.emit(FailTest{.error = error});
    const Outcome outcome = body.run({guard(0, "a")});
    EXPECT_EQ(lines(outcome),
              (Lines{"called m.f", "called m.drop", "called m.seen", "cleaned 0 a", "failed 0"}));
    ASSERT_EQ(outcome.failures.size(), 1U);
    EXPECT_EQ(outcome.failures[0].values, std::vector<Value>{guard(0, "a")});
}

// A struct whose block is its only cleanup is an owner: losing one is a fault, in a payload too.
TEST(IrEval, AStructWithADropBlockIsNotLost) {
    struct SmallParts : Body {
        TypeId mark = b.structure("m.Mark", {{.name = "n", .type = u8}});
        TypeId option = b.enumeration(
            "m.Option", {{.name = "some", .payloads = {mark}}, {.name = "none", .payloads = {}}});
    };

    struct Small : SmallParts {
        Small() {
            const FunctionId drop = b.function("m.drop", nothing);
            b.get(drop).parameters = {b.slot(drop, b.reference(mark), "self")};
            b.end(drop, b.block(drop), Return{});
            b.module().structs[0].drop = drop;
        }
    };

    const Value one = eval::parts({plus(1)});

    Small left;
    left.parameter(left.mark, "x");
    expect_fault(left.run({one}), "the function returns while x holds a value");

    Small stored;
    const SlotId to = stored.parameter(stored.mark, "to");
    const SlotId from = stored.parameter(stored.mark, "from");
    stored.emit(Move{.dst = at(to), .source = at(from)});
    expect_fault(stored.run({one, one}), "to is overwritten while it holds a value");

    Small changed;
    const SlotId held = changed.parameter(changed.option, "held");
    changed.emit(SetCase{.dst = at(held), .case_index = 1});
    expect_fault(changed.run({eval::chosen(0, {one})}),
                 "held is overwritten while it holds a value");
}

TEST(IrEval, FaultsOfADropBlock) {
    Guarded bodiless;
    bodiless.b.get(bodiless.drop).blocks.clear();
    const SlotId x = bodiless.parameter(bodiless.guard);
    bodiless.emit(Drop{at(x)});
    expect_fault(bodiless.run({guard(0, "a")}), "m.drop has no body");

    Guarded moved;
    moved.b.emit(moved.drop, moved.block, Drop{at(moved.self, {deref(), field(1)})});
    const SlotId y = moved.parameter(moved.guard);
    moved.emit(Drop{at(y)});
    expect_fault(moved.run({guard(0, "a")}), "m.drop leaves a value that is not whole");
}

// ----- Parts -----

struct Pairs : Body {
    TypeId pair = b.structure("m.P", {{.name = "a", .type = file}, {.name = "b", .type = file}});
};

// The old field is dropped, then the new value is stored.
TEST(IrEval, AFieldIsReplaced) {
    Pairs body;
    const SlotId x = body.parameter(body.pair, "x");
    const SlotId fresh = body.parameter(body.file, "fresh");
    body.emit(Drop{at(x, {field(0)})});
    body.emit(Move{.dst = at(x, {field(0)}), .source = at(fresh)});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({eval::parts({file(0, "a"), file(1, "b")}), file(2, "c")});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 0 a", "cleaned 1 b", "cleaned 2 c"}));
}

TEST(IrEval, AValueWithoutOneOfItsPartsIsNotWhole) {
    Pairs dropped;
    const SlotId x = dropped.parameter(dropped.pair, "x");
    dropped.emit(Drop{at(x, {field(0)})});
    dropped.emit(Drop{at(x)});
    const Outcome outcome = dropped.run({eval::parts({file(0, "a"), file(1, "b")})});
    expect_fault(outcome, "x is dropped");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 0 a"}));

    // What is left of it is not forgotten.
    Pairs left;
    const SlotId y = left.parameter(left.pair, "y");
    left.emit(Drop{at(y, {field(0)})});
    expect_fault(left.run({eval::parts({file(0, "a"), file(1, "b")})}), "returns while y");

    Pairs held;
    const SlotId z = held.parameter(held.pair, "z");
    const SlotId fresh = held.parameter(held.file);
    held.emit(Move{.dst = at(z, {field(1)}), .source = at(fresh)});
    expect_fault(held.run({eval::parts({file(0, "a"), file(1, "b")}), file(2, "c")}),
                 "z is overwritten");

    Pairs empty;
    const SlotId nothing = empty.slot(empty.pair, "nothing");
    const SlotId one = empty.parameter(empty.file);
    empty.emit(Move{.dst = at(nothing, {field(1)}), .source = at(one)});
    expect_fault(empty.run({file(0, "a")}), "nothing has no such part");
}

TEST(IrEval, AMoveOfTheOnlyPayloadEmptiesTheRoot) {
    Body body;
    const SlotId r = body.parameter(body.opened, "r");
    const SlotId x = body.slot(body.file, "x");
    body.emit(Move{.dst = at(x), .source = at(r, {payload(kResultOk, 0)})});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({eval::chosen(kResultOk, {file(0, "a")})});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 0 a"}));

    body.emit(Drop{at(r)});
    expect_fault(body.run({eval::chosen(kResultOk, {file(0, "a")})}), "r is dropped");

    // The payload of a case that is not the active one is not there.
    expect_fault(body.run({eval::chosen(kResultErr, {eval::chosen(0)})}), "r has no such part");
}

Value twins() { return eval::chosen(0, {file(0, "a"), file(1, "b")}); }

struct Twins : Body {
    TypeId both = b.enumeration("m.E", {{.name = "both", .payloads = {file, file}}});
};

TEST(IrEval, EachPayloadMovesOutOnItsOwn) {
    Twins body;
    const SlotId r = body.parameter(body.both, "r");
    const SlotId x = body.slot(body.file);
    const SlotId y = body.slot(body.file);
    body.emit(Move{.dst = at(x), .source = at(r, {payload(0, 0)})});
    body.emit(Move{.dst = at(y), .source = at(r, {payload(0, 1)})});
    body.emit(Drop{at(y)});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({twins()});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 1 b", "cleaned 0 a"}));

    // No part of it is held, so the whole is empty.
    body.emit(Drop{at(r)});
    expect_fault(body.run({twins()}), "r is dropped");
}

TEST(IrEval, APayloadThatIsNeverCleanedFaultsAtTheReturn) {
    Twins body;
    const SlotId r = body.parameter(body.both, "r");
    const SlotId x = body.slot(body.file);
    body.emit(Move{.dst = at(x), .source = at(r, {payload(0, 0)})});
    body.emit(Drop{at(x)});
    expect_fault(body.run({twins()}), "returns while r holds a value");

    body.emit(Drop{at(r, {payload(0, 1)})});
    const Outcome outcome = body.run({twins()});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 0 a", "cleaned 1 b"}));
}

TEST(IrEval, AMovedPayloadIsNotThereAgain) {
    const auto again = [](const auto& use) {
        Twins body;
        const SlotId r = body.parameter(body.both, "r");
        const SlotId x = body.slot(body.file);
        const SlotId y = body.slot(body.file);
        body.emit(Move{.dst = at(x), .source = at(r, {payload(0, 0)})});
        body.emit(use(r, y));
        return body.run({twins()});
    };
    expect_fault(again([](SlotId r, SlotId y) -> InstructionData {
                     return Move{.dst = at(y), .source = at(r, {payload(0, 0)})};
                 }),
                 "r is moved while it is empty");
    expect_fault(again([](SlotId r, SlotId /*y*/) -> InstructionData {
                     return Drop{at(r, {payload(0, 0)})};
                 }),
                 "r is dropped while it is empty");
    expect_fault(again([](SlotId r, SlotId /*y*/) -> InstructionData { return Drop{at(r)}; }),
                 "r is dropped while it is empty");
}

// An enum in a payload that has nothing left counts as nothing for the one around it.
TEST(IrEval, AnEnumWithNoPayloadLeftIsEmptyInTheOneAroundItToo) {
    Twins body;
    const TypeId outer = body.b.enumeration("m.O", {{.name = "one", .payloads = {body.both}}});
    const SlotId held = body.parameter(body.b.reference(outer));
    const SlotId x = body.slot(body.file);
    const SlotId y = body.slot(body.file);
    body.emit(Move{.dst = at(x), .source = at(held, {deref(), payload(0, 0), payload(0, 0)})});
    body.emit(Move{.dst = at(y), .source = at(held, {deref(), payload(0, 0), payload(0, 1)})});
    body.emit(Drop{at(y)});
    body.emit(Drop{at(x)});
    const std::shared_ptr<eval::Storage> nested = eval::store(eval::chosen(0, {twins()}));
    EXPECT_EQ(summary(body.run({eval::reference_to(nested)})), "nothing");
    EXPECT_EQ(nested->value, Value{});
}

TEST(IrEval, APayloadIsBuiltInPlaceAndCountsFromSetCaseOn) {
    // The case is set, or not, after its payload is moved in.
    const auto build = [](std::vector<InstructionData> after) {
        Body body;
        const SlotId x = body.parameter(body.file);
        const SlotId ret = body.result(body.opened);
        body.emit(Move{.dst = at(ret, {payload(kResultOk, 0)}), .source = at(x)});
        for (InstructionData& data : after) {
            body.emit(std::move(data));
        }
        return body.run({file(0, "a")});
    };
    constexpr SlotId kRet{1};
    const Outcome set = build({SetCase{.dst = at(kRet), .case_index = kResultOk}});
    const auto* value = std::get_if<Value>(&set.end);
    ASSERT_NE(value, nullptr) << summary(set);
    EXPECT_EQ(*value, eval::chosen(kResultOk, {file(0, "a")}));

    expect_fault(build({}), "returns without a result");
    expect_fault(build({Drop{at(kRet)}}), "is dropped");
    expect_fault(build({Drop{at(kRet, {payload(kResultOk, 0)})}}), "no such part");
    // The File that is built is not lost.
    expect_fault(build({SetCase{.dst = at(kRet), .case_index = kResultErr}}), "is overwritten");
}

TEST(IrEval, SetCaseNeedsThePayloadsOfItsCase) {
    Body missing;
    static_cast<void>(missing.result(missing.opened));
    missing.emit(SetCase{.dst = at(SlotId{0}), .case_index = kResultOk});
    expect_fault(missing.run(), "is set to a case without its payloads");

    // A case without payloads is whole at once, also in place of another case.
    Body nothing;
    const SlotId out = nothing.result(nothing.done);
    nothing.emit(SetCase{.dst = at(out), .case_index = kResultOk});
    const Outcome outcome = nothing.run();
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::chosen(kResultOk));

    Body held;
    const SlotId r = held.parameter(held.opened, "r");
    held.emit(SetCase{.dst = at(r), .case_index = kResultErr});
    expect_fault(held.run({eval::chosen(kResultOk, {file(0, "a")})}), "r is overwritten");
}

// A slot that a loop builds again.
TEST(IrEval, ACaseIsBuiltOverAnotherWithoutCleanup) {
    Body body;
    const SlotId r = body.parameter(body.opened);
    const SlotId x = body.parameter(body.file);
    body.emit(Move{.dst = at(r, {payload(kResultOk, 0)}), .source = at(x)});
    body.emit(SetCase{.dst = at(r), .case_index = kResultOk});
    body.emit(Drop{at(r)});
    const Outcome outcome = body.run({eval::chosen(kResultErr, {eval::chosen(0)}), file(0, "a")});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 0 a"}));
}

TEST(IrEval, CaseTests) {
    const auto test = [](const std::optional<Value>& value) {
        Body body;
        const SlotId given = body.parameter(body.opened, "given");
        const SlotId out = body.result(body.boolean);
        const BlockId yes = body.b.block(body.f);
        const BlockId no = body.b.block(body.f);
        if (!value) {
            body.emit(Drop{at(given)});
        }
        body.b.end(
            body.f, body.entry,
            CaseTest{
                .place = at(given), .case_index = kResultErr, .on_match = yes, .on_other = no});
        body.emit(yes, Const{.dst = out, .value = true});
        body.emit(yes, Drop{at(given)});
        body.b.end(body.f, yes, Return{});
        body.emit(no, Const{.dst = out, .value = false});
        body.emit(no, Drop{at(given)});
        body.b.end(body.f, no, Return{});
        return body.run({value.value_or(eval::chosen(kResultOk, {file(0, "a")}))});
    };
    EXPECT_EQ(summary(test(eval::chosen(kResultErr, {eval::chosen(0)}))), "true");
    EXPECT_EQ(summary(test(eval::chosen(kResultOk, {file(0, "a")}))), "false");
    expect_fault(test(std::nullopt), "given is tested while it is empty");
}

// ----- Aggregates -----

// The parts with cleanup move, and the others stay where they are.
TEST(IrEval, AggregatesTakeTheirParts) {
    Body body;
    const TypeId made_type =
        body.b.structure("m.S", {{.name = "n", .type = body.u8}, {.name = "f", .type = body.file}});
    const SlotId n = body.parameter(body.u8);
    const SlotId x = body.parameter(body.file, "x");
    const SlotId out = body.result(body.b.array(made_type, 1));
    const SlotId made = body.slot(made_type);
    body.emit(Aggregate{.dst = at(made), .parts = {{.value = n}, {.value = x}}});
    body.emit(Aggregate{.dst = at(out), .parts = {{.value = made}}});
    body.emit(Binary{.op = BinaryOp::add, .dst = n, .lhs = n, .rhs = n});
    const Outcome outcome = body.run({plus(7), file(0, "a")});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::parts({eval::parts({plus(7), file(0, "a")})}));

    body.emit(Drop{at(x)});
    expect_fault(body.run({plus(7), file(0, "a")}), "x is dropped");
}

TEST(IrEval, ASpreadGivesItsElements) {
    Body body;
    const SlotId x = body.parameter(body.file);
    const SlotId rest = body.parameter(body.b.array(body.file, 2), "rest");
    const SlotId out = body.result(body.b.array(body.file, 3));
    body.emit(Aggregate{.dst = at(out), .parts = {{.value = rest, .spread = true}, {.value = x}}});
    const Outcome outcome = body.run({file(0, "a"), eval::parts({file(1, "b"), file(2, "c")})});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::parts({file(1, "b"), file(2, "c"), file(0, "a")}));
}

TEST(IrEval, AnAggregateOfACase) {
    Body body;
    const SlotId x = body.parameter(body.file);
    const SlotId out = body.result(body.opened);
    body.emit(Aggregate{.dst = at(out), .case_index = kResultOk, .parts = {{.value = x}}});
    const Outcome outcome = body.run({file(0, "a")});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::chosen(kResultOk, {file(0, "a")}));
}

// Copies that double an array would fill the memory long before a million instructions.
TEST(IrEval, ACopyTakesAStepForEachPart) {
    Body body;
    SlotId last = body.slot(body.b.array(body.u8, 1));
    const SlotId one = body.slot(body.u8);
    body.emit(Const{.dst = one, .value = number(1)});
    body.emit(Aggregate{.dst = at(last), .parts = {{.value = one}}});
    for (std::uint32_t power = 1; power <= 40; ++power) {
        const SlotId next = body.slot(body.b.array(body.u8, std::uint64_t{1} << power));
        body.emit(
            Aggregate{.dst = at(next),
                      .parts = {{.value = last, .spread = true}, {.value = last, .spread = true}}});
        last = next;
    }
    EXPECT_EQ(summary(body.run()), "limit steps");
}

// ----- References -----

// An edit parameter: the caller still owns what it leads to, so holding it at the return is fine.
TEST(IrEval, AReferenceWritesToTheCallersStorage) {
    Pairs body;
    const SlotId held = body.parameter(body.b.reference(body.pair), "held");
    const SlotId fresh = body.parameter(body.file);
    body.emit(Drop{at(held, {deref(), field(1)})});
    body.emit(Move{.dst = at(held, {deref(), field(1)}), .source = at(fresh)});
    const std::shared_ptr<eval::Storage> pair =
        eval::store(eval::parts({file(0, "a"), file(1, "b")}));
    const Outcome outcome = body.run({eval::reference_to(pair), file(2, "c")});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 1 b"}));
    EXPECT_EQ(pair->value, eval::parts({file(0, "a"), file(2, "c")}));
}

TEST(IrEval, OverwritingThroughAReferenceFaults) {
    Body body;
    const SlotId held = body.parameter(body.b.reference(body.file), "held");
    const SlotId fresh = body.parameter(body.file);
    body.emit(Move{.dst = at(held, {deref()}), .source = at(fresh)});
    expect_fault(body.run({eval::reference_to(eval::store(file(0, "a"))), file(1, "b")}),
                 "held is overwritten");
}

TEST(IrEval, ARefOfAPartNamesThatPart) {
    Body body;
    const TypeId pair =
        body.b.structure("m.N", {{.name = "a", .type = body.u8}, {.name = "b", .type = body.u8}});
    const SlotId x = body.parameter(pair);
    const SlotId out = body.result(pair);
    const SlotId part = body.slot(body.b.reference(body.u8));
    const SlotId nine = body.slot(body.u8);
    body.emit(Ref{.dst = part, .source = at(x, {field(1)})});
    body.emit(Const{.dst = nine, .value = number(9)});
    body.emit(Copy{.dst = at(part, {deref()}), .source = at(nine)});
    body.emit(Copy{.dst = at(out), .source = at(x)});
    const Outcome outcome = body.run({eval::parts({plus(1), plus(2)})});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::parts({plus(1), plus(9)}));
}

TEST(IrEval, BorrowingAnEmptyValueFaults) {
    Body lent;
    const SlotId x = lent.slot(lent.u8, "x");
    const SlotId held = lent.slot(lent.b.reference(lent.u8));
    lent.emit(Ref{.dst = held, .source = at(x)});
    expect_fault(lent.run(), "x is lent while it is empty");

    Body viewed;
    const SlotId array = viewed.slot(viewed.b.array(viewed.u8, 2), "array");
    const SlotId window = viewed.slot(viewed.b.view(viewed.u8));
    viewed.emit(View{.dst = window, .source = at(array)});
    expect_fault(viewed.run(), "array is viewed while it is empty");
}

// A payload is moved out through a reference: the enum is empty, and the reference is still there.
TEST(IrEval, APayloadMovesOutThroughAReference) {
    Body body;
    const SlotId held = body.parameter(body.b.reference(body.opened));
    const SlotId out = body.result(body.file);
    const SlotId again = body.slot(body.b.reference(body.opened));
    body.emit(Move{.dst = at(out), .source = at(held, {deref(), payload(kResultOk, 0)})});
    body.emit(Copy{.dst = at(again), .source = at(held)});
    const std::shared_ptr<eval::Storage> result =
        eval::store(eval::chosen(kResultOk, {file(0, "a")}));
    const Outcome outcome = body.run({eval::reference_to(result)});
    EXPECT_EQ(summary(outcome), "a value");
    EXPECT_EQ(result->value, Value{});
}

// The root of a move ends at the reference, and at the element of a view: what is beside it stays.
TEST(IrEval, APayloadMoveKeepsWhatIsBesideTheBorrowedPart) {
    const auto beside = [] { return eval::chosen(kResultOk, {file(1, "b")}); };
    const std::vector<Value> both{eval::chosen(kResultOk, {file(0, "a")}), beside()};

    Body lent;
    const TypeId pair = lent.b.structure(
        "m.R", {{.name = "a", .type = lent.opened}, {.name = "b", .type = lent.opened}});
    const SlotId held = lent.parameter(lent.b.reference(pair));
    const SlotId part = lent.slot(lent.b.reference(lent.opened));
    const SlotId from_part = lent.result(lent.file);
    lent.emit(Ref{.dst = part, .source = at(held, {deref(), field(0)})});
    lent.emit(Move{.dst = at(from_part), .source = at(part, {deref(), payload(kResultOk, 0)})});
    const std::shared_ptr<eval::Storage> fields = eval::store(eval::parts(both));
    EXPECT_EQ(summary(lent.run({eval::reference_to(fields)})), "a value");
    EXPECT_EQ(fields->value, eval::parts({Value{}, beside()}));

    Body viewed;
    const SlotId window = viewed.parameter(viewed.b.view_mut(viewed.opened));
    const SlotId zero = viewed.parameter(viewed.usize);
    const SlotId from_element = viewed.result(viewed.file);
    viewed.emit(Move{.dst = at(from_element),
                     .source = at(window, {element(zero), payload(kResultOk, 0)})});
    const std::shared_ptr<eval::Storage> elements = eval::store(eval::parts(both));
    EXPECT_EQ(summary(viewed.run({eval::view_of(elements), plus(0)})), "a value");
    EXPECT_EQ(elements->value, eval::parts({Value{}, beside()}));
}

// ----- Views -----

Value bytes(const std::vector<std::uint64_t>& values) {
    std::vector<Value> elements;
    elements.reserve(values.size());
    for (const std::uint64_t value : values) {
        elements.push_back(plus(value));
    }
    return eval::parts(std::move(elements));
}

// Elements 1 and 2 of four, then the last of these: a view into the input at 2 of length 1.
TEST(IrEval, ASubviewKeepsItsStorageOffsetAndLength) {
    Body body;
    const TypeId window = body.b.view(body.u8);
    const SlotId input = body.parameter(window);
    const SlotId out = body.result(window);
    const SlotId cut = body.slot(window);
    const SlotId one = body.slot(body.usize);
    const SlotId two = body.slot(body.usize);
    const SlotId three = body.slot(body.usize);
    body.emit(Const{.dst = one, .value = number(1)});
    body.emit(Const{.dst = two, .value = number(2)});
    body.emit(Const{.dst = three, .value = number(3)});
    body.emit(Subview{.dst = cut, .base = input, .lower = one, .upper = three});
    body.emit(Subview{.dst = out, .base = cut, .lower = one, .upper = two});
    const std::shared_ptr<eval::Storage> storage = eval::store(bytes({10, 20, 30, 40}));
    const Outcome outcome = body.run({eval::view_of(storage)});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    const auto* view = std::get_if<eval::Window>(&value->data);
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->base.storage, storage);
    EXPECT_TRUE(view->base.path.empty());
    EXPECT_EQ(view->offset, 2U);
    EXPECT_EQ(view->length, 1U);
}

// The bytes of input[lower..][index], where the bounds were not checked before.
Outcome element_of_subview(std::uint64_t lower, std::uint64_t upper, std::uint64_t index) {
    Body body;
    const TypeId window = body.b.view(body.u8);
    const SlotId input = body.parameter(window, "input");
    const SlotId from = body.parameter(body.usize);
    const SlotId to = body.parameter(body.usize);
    const SlotId subscript = body.parameter(body.usize);
    const SlotId out = body.result(body.u8);
    const SlotId cut = body.slot(window, "cut");
    body.emit(Subview{.dst = cut, .base = input, .lower = from, .upper = to});
    body.emit(Copy{.dst = at(out), .source = at(cut, {element(subscript)})});
    return body.run({eval::view_of(eval::store(bytes({10, 20, 30, 40}))), plus(lower), plus(upper),
                     plus(index)});
}

TEST(IrEval, AnElementOfAViewIsFoundFromItsOffset) {
    EXPECT_EQ(summary(element_of_subview(1, 3, 0)), "20");
    EXPECT_EQ(summary(element_of_subview(1, 3, 1)), "30");
}

// Lowering must check first, so a bad index or bound here is a fault and no trap.
TEST(IrEval, AnUncheckedIndexOrRangeFaults) {
    expect_fault(element_of_subview(1, 3, 2), "cut has no element 2");
    expect_fault(element_of_subview(0, 5, 0), "input has no range 0 to 5");
    expect_fault(element_of_subview(3, 1, 0), "input has no range 3 to 1");

    Body array;
    const SlotId x = array.parameter(array.b.array(array.u8, 2), "x");
    const SlotId index = array.parameter(array.usize);
    const SlotId out = array.result(array.u8);
    array.emit(Copy{.dst = at(out), .source = at(x, {element(index)})});
    EXPECT_EQ(summary(array.run({bytes({5, 6}), plus(1)})), "6");
    expect_fault(array.run({bytes({5, 6}), plus(2)}), "x has no element 2");
}

TEST(IrEval, AViewMutWritesToItsElements) {
    Body body;
    const SlotId input = body.parameter(body.b.view_mut(body.u8));
    const SlotId index = body.parameter(body.usize);
    const SlotId value = body.parameter(body.u8);
    body.emit(Copy{.dst = at(input, {element(index)}), .source = at(value)});
    const std::shared_ptr<eval::Storage> storage = eval::store(bytes({1, 2, 3}));
    EXPECT_EQ(summary(body.run({eval::view_of(storage), plus(1), plus(9)})), "nothing");
    EXPECT_EQ(storage->value, bytes({1, 9, 3}));
}

// The length of the owner, then of a view of it. The functions give their types in a body.
template <class OwnerType, class ViewType>
Value lengths(OwnerType owner_type, ViewType view_type, Value owner) {
    Body body;
    const TypeId of = owner_type(body);
    const SlotId held = body.parameter(body.b.reference(of));
    const TypeId window_type = view_type(body);
    const SlotId window = body.slot(window_type);
    const SlotId direct = body.slot(body.usize);
    const SlotId through = body.slot(body.usize);
    const SlotId out = body.result(body.b.array(body.usize, 2));
    body.emit(View{.dst = window, .source = at(held, {deref()})});
    body.emit(Len{.dst = direct, .source = at(held, {deref()})});
    body.emit(Len{.dst = through, .source = at(window)});
    body.emit(Aggregate{.dst = at(out), .parts = {{.value = direct}, {.value = through}}});
    const Outcome outcome = body.run({eval::reference_to(eval::store(std::move(owner)))});
    const auto* value = std::get_if<Value>(&outcome.end);
    EXPECT_NE(value, nullptr) << summary(outcome);
    return value == nullptr ? Value{} : *value;
}

// The length of a view of the storage's array, Vec, view, String or str, and of itself.
TEST(IrEval, ViewsAndLengths) {
    const auto window_of = [](Body& body) { return body.b.view(body.u8); };
    const auto str_type = [](Body& body) { return body.str; };
    EXPECT_EQ(
        lengths([](Body& body) { return body.b.array(body.u8, 3); }, window_of, bytes({1, 2, 3})),
        bytes({3, 3}));
    EXPECT_EQ(lengths([](Body& body) { return body.b.vec(body.u8); }, window_of,
                      eval::vec(0, {plus(1), plus(2)}, 5)),
              bytes({2, 2}));
    EXPECT_EQ(lengths(window_of, window_of, eval::view_of(eval::store(bytes({1})))), bytes({1, 1}));
    EXPECT_EQ(lengths([](Body& body) { return body.b.type(TypeKind::string); }, str_type,
                      eval::string(0, "four")),
              bytes({4, 4}));
    EXPECT_EQ(lengths(str_type, str_type, eval::text("hello")), bytes({5, 5}));
}

TEST(IrEval, AStrIsCut) {
    Body body;
    const SlotId one = body.slot(body.usize);
    const SlotId three = body.slot(body.usize);
    const SlotId whole = body.slot(body.str);
    const SlotId out = body.result(body.str);
    body.emit(Const{.dst = one, .value = number(1)});
    body.emit(Const{.dst = three, .value = number(3)});
    body.emit(Const{.dst = whole, .value = std::string{"abcd"}});
    body.emit(Subview{.dst = whole, .base = whole, .lower = one, .upper = three});
    const SlotId two = body.slot(body.usize);
    body.emit(Const{.dst = two, .value = number(2)});
    body.emit(Subview{.dst = out, .base = whole, .lower = one, .upper = two});
    const Outcome outcome = body.run();
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(bytes_of(std::get<eval::Text>(value->data)), "c");
}

// The check of one offset into a text of m.f. A trap must have the span of the check.
Outcome boundary(std::string of, std::uint64_t offset) {
    Body body;
    const SlotId text = body.parameter(body.str, "text");
    const SlotId at = body.parameter(body.usize);
    const SlotId unused = body.slot(body.boolean);
    body.emit(Const{.dst = unused, .value = true});
    body.emit(CheckBoundary{.text = text, .offset = at});
    Outcome outcome = body.run({eval::text(std::move(of)), plus(offset)});
    if (const auto* trap = std::get_if<eval::Trap>(&outcome.end)) {
        EXPECT_EQ(trap->span.begin, 2U);
    }
    return outcome;
}

// The bytes 0x80 and 0xBF are the least and the greatest inside a character; 0x7F, 0xC2 and 0xF4
// start one.
TEST(IrEval, ABoundaryCheckTrapsRangeInsideACharacter) {
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 0)), "nothing");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 1)), "nothing");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 2)), "trap range");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 3)), "nothing");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 4)), "trap range");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 5)), "trap range");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 6)), "trap range");
    EXPECT_EQ(summary(boundary("\x7F\xC2\x80\xF4\x8F\xBF\xBF", 7)), "nothing");
    EXPECT_EQ(summary(boundary("", 0)), "nothing");
}

// check_range comes first, so an offset past the length is a mistake of the lowering.
TEST(IrEval, ABoundaryCheckPastTheLengthFaults) {
    expect_fault(boundary("ab", 3), "text has no offset 3");
    expect_fault(boundary("", 1), "text has no offset 1");
}

// The text is the first byte of two: its end is a boundary, whatever byte its storage has next.
TEST(IrEval, ABoundaryCheckReadsNothingAtTheLength) {
    Body body;
    const SlotId text = body.parameter(body.str);
    const SlotId none = body.slot(body.usize);
    const SlotId one = body.slot(body.usize);
    body.emit(Const{.dst = none, .value = number(0)});
    body.emit(Const{.dst = one, .value = number(1)});
    body.emit(Subview{.dst = text, .base = text, .lower = none, .upper = one});
    body.emit(CheckBoundary{.text = text, .offset = one});
    EXPECT_EQ(summary(body.run({eval::text("\xC3\xA9")})), "nothing");
}

// ----- Globals -----

// {1, 2} spread twice, then 7.
TEST(IrEval, AGlobalIsReadAndItsViewsShareOneStorage) {
    Body body;
    const ConstantId one = body.b.constant({.value = number(1)});
    const ConstantId two = body.b.constant({.value = number(2)});
    const ConstantId seven = body.b.constant({.value = number(7)});
    const ConstantId front =
        body.b.constant({.value = ArrayConstant{{{.value = one}, {.value = two}}}});
    const ConstantId all =
        body.b.constant({.value = ArrayConstant{{{.value = front, .spread = true},
                                                 {.value = front, .spread = true},
                                                 {.value = seven}}}});
    const TypeId five = body.b.array(body.u8, 5);
    const GlobalId table = body.b.global("m.table", five, all);
    const TypeId window = body.b.view(body.u8);
    const SlotId first = body.slot(window);
    const SlotId second = body.slot(window);
    const SlotId copied = body.slot(five);
    const TypeId all_type = body.b.structure("m.R", {{.name = "first", .type = window},
                                                     {.name = "second", .type = window},
                                                     {.name = "copied", .type = five}});
    const SlotId out = body.result(all_type);
    body.emit(View{.dst = first, .source = at(table)});
    body.emit(View{.dst = second, .source = at(table)});
    body.emit(Copy{.dst = at(copied), .source = at(table)});
    body.emit(Aggregate{.dst = at(out),
                        .parts = {{.value = first}, {.value = second}, {.value = copied}}});
    const Outcome outcome = body.run();
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    const std::vector<Value>& fields = std::get<eval::Parts>(value->data).values;
    EXPECT_EQ(fields[0], fields[1]);
    EXPECT_EQ(fields[2], bytes({1, 2, 1, 2, 7}));
    // The table outlives the run.
    EXPECT_EQ(std::get<eval::Window>(fields[0].data).base.storage->value, bytes({1, 2, 1, 2, 7}));
}

TEST(IrEval, AGlobalOfEveryOtherKindOfConstant) {
    Body body;
    const ConstantId yes = body.b.constant({.value = true});
    const ConstantId name = body.b.constant({.value = std::string{"nex"}});
    const ConstantId least = body.b.constant({.value = number(128, true)});
    const ConstantId failed =
        body.b.constant({.value = CaseConstant{.case_index = 0, .payloads = {}}});
    const ConstantId err =
        body.b.constant({.value = CaseConstant{.case_index = kResultErr, .payloads = {failed}}});
    const ConstantId all =
        body.b.constant({.value = StructConstant{.fields = {yes, name, least, err}}});
    const TypeId type =
        body.b.structure("m.C", {{.name = "yes", .type = body.boolean},
                                 {.name = "name", .type = body.str},
                                 {.name = "least", .type = body.b.type(TypeKind::i8)},
                                 {.name = "err", .type = body.done}});
    const GlobalId global = body.b.global("m.all", type, all);
    const SlotId out = body.result(type);
    body.emit(Copy{.dst = at(out), .source = at(global)});
    const Outcome outcome = body.run();
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    const std::vector<Value>& fields = std::get<eval::Parts>(value->data).values;
    ASSERT_EQ(fields.size(), 4U);
    EXPECT_EQ(fields[0], Value{.data = true});
    EXPECT_EQ(bytes_of(std::get<eval::Text>(fields[1].data)), "nex");
    EXPECT_EQ(fields[2], minus(128));
    EXPECT_EQ(fields[3], eval::chosen(kResultErr, {eval::chosen(0)}));
}

// The verifier refuses a write to a global itself, but not one through a reference to it.
TEST(IrEval, AnyWriteToAGlobalFaults) {
    const auto write = [](auto make) {
        Body body;
        const TypeId option =
            body.b.enumeration("Option<u8>", {{.name = "some", .payloads = {body.u8}},
                                              {.name = "none", .payloads = {}}});
        const ConstantId one = body.b.constant({.value = number(1)});
        const ConstantId some =
            body.b.constant({.value = CaseConstant{.case_index = kOptionSome, .payloads = {one}}});
        const GlobalId global = body.b.global("m.maybe", option, some);
        const SlotId held = body.slot(body.b.reference(option), "held");
        const SlotId byte = body.slot(body.u8);
        body.emit(Const{.dst = byte, .value = number(5)});
        body.emit(Ref{.dst = held, .source = at(global)});
        body.emit(make(held, byte));
        return body.run();
    };
    const auto refused = [&write](auto make) {
        expect_fault(write(make), "held is in a global, which is read only");
    };
    const auto some = [](SlotId held) { return at(held, {deref(), payload(kOptionSome, 0)}); };
    refused([&](SlotId held, SlotId byte) { return Copy{.dst = some(held), .source = at(byte)}; });
    refused([&](SlotId held, SlotId byte) { return Move{.dst = at(byte), .source = some(held)}; });
    refused([](SlotId held, SlotId) {
        return SetCase{.dst = at(held, {deref()}), .case_index = kOptionNone};
    });
    refused([](SlotId held, SlotId) {
        return Aggregate{.dst = at(held, {deref()}), .case_index = kOptionNone, .parts = {}};
    });
    EXPECT_EQ(summary(write([&](SlotId held, SlotId byte) {
                  return Copy{.dst = at(byte), .source = some(held)};
              })),
              "nothing");
}

// 40 constants that each spread the one before twice: 2^40 elements in a small module.
TEST(IrEval, ALargeGlobalReachesTheStepLimitOnlyWhereItIsUsed) {
    Body body;
    ConstantId last = body.b.constant({.value = number(1)});
    last = body.b.constant({.value = ArrayConstant{{{.value = last}}}});
    for (int power = 1; power <= 40; ++power) {
        last = body.b.constant({.value = ArrayConstant{{{.value = last, .spread = true},
                                                        {.value = last, .spread = true}}}});
    }
    const GlobalId huge =
        body.b.global("m.huge", body.b.array(body.u8, std::uint64_t{1} << 40U), last);
    EXPECT_EQ(summary(body.run()), "nothing");
    const SlotId length = body.slot(body.usize);
    body.emit(Len{.dst = length, .source = at(huge)});
    EXPECT_EQ(summary(body.run()), "limit steps");
}

// The destination faults first; the global would then take more steps than are left.
TEST(IrEval, AFaultIsNotReplacedByALimit) {
    Body body;
    const ConstantId one = body.b.constant({.value = number(1)});
    const ConstantId all =
        body.b.constant({.value = ArrayConstant{{{.value = one}, {.value = one}}}});
    const TypeId two = body.b.array(body.u8, 2);
    const GlobalId global = body.b.global("m.two", two, all);
    const SlotId nowhere = body.slot(body.b.reference(two), "nowhere");
    body.emit(Copy{.dst = at(nowhere, {deref()}), .source = at(global)});
    expect_fault(body.run({}, {}, {.steps = 2}), "nowhere is followed while it is empty");
}

// ----- Calls -----

// m.pass takes a File and gives it back; m.touch takes one and drops it.
FunctionId add_pass(Body& body) {
    const FunctionId pass = body.b.function("m.pass", body.file);
    const SlotId x = body.b.slot(pass, body.file, "x");
    const SlotId ret = body.b.slot(pass, body.file);
    body.b.get(pass).parameters = {x};
    body.b.get(pass).result = ret;
    const BlockId only = body.b.block(pass);
    body.b.emit(pass, only, Move{.dst = at(ret), .source = at(x)});
    body.b.end(pass, only, Return{});
    return pass;
}

FunctionId add_touch(Body& body) {
    const FunctionId touch = body.b.function("m.touch", body.nothing);
    const SlotId x = body.b.slot(touch, body.file, "x");
    body.b.get(touch).parameters = {x};
    const BlockId only = body.b.block(touch);
    body.b.emit(touch, only, Drop{at(x)});
    body.b.end(touch, only, Return{});
    return touch;
}

TEST(IrEval, CallsMoveTheirArgumentsAndResults) {
    Body body;
    const FunctionId pass = add_pass(body);
    const FunctionId touch = add_touch(body);
    const SlotId x = body.parameter(body.file, "x");
    const SlotId y = body.slot(body.file, "y");
    body.emit(Call{.dst = at(y), .callee = pass, .arguments = {x}});
    body.emit(Call{.callee = touch, .arguments = {y}});
    const Outcome outcome = body.run({file(0, "a")});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome),
              (Lines{"called m.f", "called m.pass", "called m.touch", "cleaned 0 a"}));

    body.emit(Drop{at(x)});
    expect_fault(body.run({file(0, "a")}), "x is dropped");
}

// The old value of x went into the call, so nothing is overwritten.
TEST(IrEval, ACallMayGiveBackWhatItTookFromItsDestination) {
    Body body;
    const FunctionId pass = add_pass(body);
    const SlotId x = body.parameter(body.file);
    body.emit(Call{.dst = at(x), .callee = pass, .arguments = {x}});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({file(0, "a")});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "called m.pass", "cleaned 0 a"}));
}

// The success payload of a Result is a return destination.
TEST(IrEval, ACallBuildsInAPayload) {
    Body body;
    const FunctionId pass = add_pass(body);
    const SlotId x = body.parameter(body.file);
    const SlotId ret = body.result(body.opened);
    body.emit(Call{.dst = at(ret, {payload(kResultOk, 0)}), .callee = pass, .arguments = {x}});
    body.emit(SetCase{.dst = at(ret), .case_index = kResultOk});
    const Outcome outcome = body.run({file(0, "a")});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, eval::chosen(kResultOk, {file(0, "a")}));
}

TEST(IrEval, FaultsOfCalls) {
    Body held;
    const FunctionId pass = add_pass(held);
    const SlotId x = held.parameter(held.file);
    const SlotId y = held.parameter(held.file, "y");
    held.emit(Call{.dst = at(y), .callee = pass, .arguments = {x}});
    expect_fault(held.run({file(0, "a"), file(1, "b")}), "y is overwritten");

    Body twice;
    const FunctionId touch = add_touch(twice);
    const SlotId z = twice.parameter(twice.file, "z");
    twice.emit(Call{.callee = touch, .arguments = {z}});
    twice.emit(Call{.callee = touch, .arguments = {z}});
    const Outcome outcome = twice.run({file(0, "a")});
    expect_fault(outcome, "z is read while it is empty");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "called m.touch", "cleaned 0 a"}));

    Body bodiless;
    const FunctionId declared = bodiless.b.function("m.declared", bodiless.nothing);
    bodiless.emit(Call{.callee = declared, .arguments = {}});
    const Outcome called = bodiless.run();
    expect_fault(called, "m.declared has no body");
    EXPECT_EQ(lines(called), Lines{"called m.f"});
    expect_fault(eval::run(bodiless.b.module(), declared, {}, {}), "m.declared has no body");

    // A callee keeps a File that it should have dropped.
    Body leaky;
    const FunctionId keep = leaky.b.function("m.keep", leaky.nothing);
    leaky.b.get(keep).parameters = {leaky.b.slot(keep, leaky.file, "kept")};
    leaky.b.end(keep, leaky.b.block(keep), Return{});
    const SlotId w = leaky.parameter(leaky.file);
    leaky.emit(Call{.callee = keep, .arguments = {w}});
    expect_fault(leaky.run({file(0, "a")}), "returns while kept holds a value");
}

// An argument of type void has no value, and the next one still finds its parameter.
TEST(IrEval, AVoidArgument) {
    Body body;
    const FunctionId g = body.b.function("m.g", body.u8);
    const SlotId none = body.b.slot(g, body.nothing);
    const SlotId x = body.b.slot(g, body.u8);
    body.b.get(g).parameters = {none, x};
    body.b.get(g).result = x;
    body.b.end(g, body.b.block(g), Return{});
    const SlotId empty = body.slot(body.nothing);
    const SlotId given = body.parameter(body.u8);
    const SlotId out = body.result(body.u8);
    body.emit(Call{.dst = at(out), .callee = g, .arguments = {empty, given}});
    EXPECT_EQ(summary(body.run({plus(6)})), "6");
}

// m.f(n) is n == 0 ? 0 : m.f(n - 1) + n, so each call has slots of its own.
void make_recursive(Body& body) {
    const SlotId n = body.parameter(body.usize);
    const SlotId out = body.result(body.usize);
    const SlotId zero = body.slot(body.usize);
    const SlotId one = body.slot(body.usize);
    const SlotId less = body.slot(body.usize);
    const SlotId last = body.slot(body.boolean);
    const BlockId end = body.b.block(body.f);
    const BlockId more = body.b.block(body.f);
    body.emit(Const{.dst = zero, .value = number(0)});
    body.emit(Const{.dst = one, .value = number(1)});
    body.emit(Compare{.op = CompareOp::eq, .dst = last, .lhs = n, .rhs = zero});
    body.b.end(body.f, body.entry, Branch{.condition = last, .on_true = end, .on_false = more});
    body.emit(end, Copy{.dst = at(out), .source = at(zero)});
    body.b.end(body.f, end, Return{});
    body.emit(more, Binary{.op = BinaryOp::sub, .dst = less, .lhs = n, .rhs = one});
    body.emit(more, Call{.dst = at(out), .callee = body.f, .arguments = {less}});
    body.emit(more, Binary{.op = BinaryOp::add, .dst = out, .lhs = out, .rhs = n});
    body.b.end(body.f, more, Return{});
}

TEST(IrEval, RecursionAndItsLimit) {
    Body body;
    make_recursive(body);
    EXPECT_EQ(summary(body.run({plus(10)})), "55");
    // m.f(2) has three calls open.
    EXPECT_EQ(summary(body.run({plus(2)}, {}, {.depth = 3})), "3");
    EXPECT_EQ(summary(body.run({plus(2)}, {}, {.depth = 2})), "limit depth");
}

TEST(IrEval, UnboundedRecursionReachesTheDepthLimit) {
    Body body;
    body.emit(Call{.callee = body.f, .arguments = {}});
    const Outcome outcome = body.run();
    EXPECT_EQ(summary(outcome), "limit depth");
    EXPECT_EQ(outcome.events.size(), 1'000U);
}

// The calls are not on the C++ stack, which 200,000 of them would fill.
TEST(IrEval, ManyOpenCalls) {
    Body body;
    make_recursive(body);
    EXPECT_EQ(summary(body.run({plus(200'000)}, {}, {.steps = 10'000'000, .depth = 200'001})),
              "20000100000");
}

// A trap in a callee ends the caller too.
TEST(IrEval, ATrapEndsEveryOpenCall) {
    Body body;
    const FunctionId g = body.b.function("m.g", body.nothing);
    const SlotId no = body.b.slot(g, body.boolean);
    const BlockId only = body.b.block(g);
    body.b.emit(g, only, Const{.dst = no, .value = false});
    body.b.emit(g, only, CheckAssert{.condition = no});
    body.b.end(g, only, Return{});
    const SlotId x = body.parameter(body.file);
    body.emit(Call{.callee = g, .arguments = {}});
    body.emit(Drop{at(x)});
    const Outcome outcome = body.run({file(0, "a")});
    EXPECT_EQ(summary(outcome), "trap assertion");
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "called m.g"}));
}

TEST(IrEval, AViewOfAnEndedCallFaultsWhenItIsRead) {
    Body body;
    const TypeId window = body.b.view(body.u8);
    const TypeId one_byte = body.b.array(body.u8, 1);
    const FunctionId g = body.b.function("m.g", window);
    const SlotId byte = body.b.slot(g, body.u8);
    const SlotId local = body.b.slot(g, one_byte);
    const SlotId ret = body.b.slot(g, window);
    body.b.get(g).result = ret;
    const BlockId only = body.b.block(g);
    body.b.emit(g, only, Const{.dst = byte, .value = number(1)});
    body.b.emit(g, only, Aggregate{.dst = at(local), .parts = {{.value = byte}}});
    body.b.emit(g, only, View{.dst = ret, .source = at(local)});
    body.b.end(g, only, Return{});
    const SlotId dangling = body.slot(window, "dangling");
    const SlotId zero = body.slot(body.usize);
    const SlotId out = body.result(body.u8);
    body.emit(Const{.dst = zero, .value = number(0)});
    body.emit(Call{.dst = at(dangling), .callee = g, .arguments = {}});
    body.emit(Copy{.dst = at(out), .source = at(dangling, {element(zero)})});
    expect_fault(body.run(), "dangling has no such part");
}

// ----- Files -----

Value failed_result() { return eval::chosen(kResultErr, {eval::chosen(0)}); }

Value done_result() { return eval::chosen(kResultOk); }

// Opens "a", "b" and "c", drops each result and gives back none of them.
TEST(IrEval, OpensFailAsScripted) {
    Body body;
    for (const char* name : {"a", "b", "c"}) {
        const SlotId path = body.slot(body.str);
        const SlotId result = body.slot(body.opened);
        body.emit(Const{.dst = path, .value = std::string{name}});
        body.emit(
            CallBuiltin{.dst = at(result), .builtin = Builtin::file_open, .arguments = {path}});
        body.emit(Drop{at(result)});
    }
    EXPECT_EQ(lines(body.run()), (Lines{"called m.f", "opened 0 a", "cleaned 0 a", "opened 1 b",
                                        "cleaned 1 b", "opened 2 c", "cleaned 2 c"}));
    // A failed open leaves nothing to close.
    const Outcome failed = body.run({}, {.failing_opens = {1}});
    EXPECT_EQ(summary(failed), "nothing");
    EXPECT_EQ(lines(failed),
              (Lines{"called m.f", "opened 0 a", "cleaned 0 a", "opened 1 c", "cleaned 1 c"}));
}

TEST(IrEval, TheResultOfAnOpen) {
    Body body;
    const SlotId path = body.parameter(body.str);
    const SlotId out = body.result(body.opened);
    body.emit(CallBuiltin{.dst = at(out), .builtin = Builtin::file_open, .arguments = {path}});
    const auto result = [&body](const Script& script) {
        const Outcome outcome = body.run({eval::text("a.bin")}, script);
        const auto* value = std::get_if<Value>(&outcome.end);
        EXPECT_NE(value, nullptr) << summary(outcome);
        return value == nullptr ? Value{} : *value;
    };
    EXPECT_EQ(result({}), eval::chosen(kResultOk, {file(0, "a.bin")}));
    EXPECT_EQ(result({.failing_opens = {0}}), failed_result());
}

// The first case is the error that is given, so one with a payload has no value to give.
TEST(IrEval, AnErrorTypeWhoseFirstCaseHasAPayloadFaults) {
    Body body;
    const TypeId errors = body.b.enumeration(
        "m.E", {{.name = "code", .payloads = {body.u8}}, {.name = "plain", .payloads = {}}});
    const TypeId type =
        body.b.enumeration("Result<File, m.E>", {{.name = "ok", .payloads = {body.file}},
                                                 {.name = "err", .payloads = {errors}}});
    const SlotId path = body.parameter(body.str);
    const SlotId out = body.result(type);
    body.emit(CallBuiltin{.dst = at(out), .builtin = Builtin::file_open, .arguments = {path}});
    EXPECT_EQ(summary(body.run({eval::text("a")})), "a value");
    expect_fault(body.run({eval::text("a")}, {.failing_opens = {0}}),
                 "the error type of file_open has no first case without payloads");
}

// Two resources are never the same, wherever the arguments keep theirs.
TEST(IrEval, OpenedFilesAreNumberedAfterTheArguments) {
    Body body;
    const SlotId held = body.parameter(body.b.reference(body.b.vec(body.file)));
    static_cast<void>(held);
    const SlotId path = body.parameter(body.str);
    const SlotId out = body.result(body.opened);
    body.emit(CallBuiltin{.dst = at(out), .builtin = Builtin::file_open, .arguments = {path}});
    const std::shared_ptr<eval::Storage> files =
        eval::store(eval::vec(2, {file(7, "x"), file(3, "y")}));
    EXPECT_EQ(lines(body.run({eval::reference_to(files), eval::text("a")})),
              (Lines{"called m.f", "opened 8 a"}));
}

// It takes the File on failure too, and that is no cleanup.
TEST(IrEval, ACloseConsumesItsFile) {
    const auto close = [](const Script& script, bool drop_after) {
        Body body;
        const SlotId x = body.parameter(body.file, "x");
        const SlotId out = body.result(body.done);
        body.emit(CallBuiltin{.dst = at(out), .builtin = Builtin::file_close, .arguments = {x}});
        if (drop_after) {
            body.emit(Drop{at(x)});
        }
        return body.run({file(0, "a")}, script);
    };
    for (const auto& [script, result] :
         {std::pair{Script{}, done_result()},
          std::pair{Script{.failing_closes = {0}}, failed_result()}}) {
        const Outcome outcome = close(script, false);
        const auto* value = std::get_if<Value>(&outcome.end);
        ASSERT_NE(value, nullptr) << summary(outcome);
        EXPECT_EQ(*value, result);
        EXPECT_EQ(lines(outcome), (Lines{"called m.f", "closed 0 a"}));
        expect_fault(close(script, true), "x is dropped");
    }
}

// ----- Vecs -----

// Runs one built-in on a Vec that the caller keeps, and gives the end and the events.
struct OnVec {
    std::shared_ptr<eval::Storage> vec;
    Outcome outcome;
};

OnVec on_files(Builtin builtin, Value vec, std::optional<Value> argument,
               const Script& script = {}) {
    Body body;
    const SlotId held = body.parameter(body.b.reference(body.b.vec(body.file)));
    std::vector<SlotId> arguments{held};
    const std::shared_ptr<eval::Storage> storage = eval::store(std::move(vec));
    std::vector<Value> values{eval::reference_to(storage)};
    if (argument) {
        const bool count = builtin == Builtin::vec_reserve;
        arguments.push_back(body.parameter(count ? body.usize : body.file, "argument"));
        values.push_back(std::move(*argument));
    }
    std::optional<Place> dst;
    if (builtin == Builtin::vec_push || builtin == Builtin::vec_reserve) {
        dst = at(body.result(body.done));
    }
    body.emit(CallBuiltin{.dst = dst, .builtin = builtin, .arguments = arguments});
    Outcome outcome = body.run(std::move(values), script);
    return {.vec = storage, .outcome = std::move(outcome)};
}

Value result_of(const OnVec& ran) {
    const auto* value = std::get_if<Value>(&ran.outcome.end);
    return value == nullptr ? Value{} : *value;
}

TEST(IrEval, APushGrowsItsVec) {
    const OnVec full = on_files(Builtin::vec_push, eval::vec(0, {file(1, "a")}), file(2, "b"));
    EXPECT_EQ(result_of(full), done_result()) << summary(full.outcome);
    EXPECT_EQ(lines(full.outcome), (Lines{"called m.f", "allocated 1 provider 0 size 16 align 8",
                                          "released 0 provider 0 size 8 align 8"}));
    EXPECT_EQ(full.vec->value, eval::vec(0, {file(1, "a"), file(2, "b")}));

    // There is room, so no allocation is there to fail.
    const OnVec spare = on_files(Builtin::vec_push, eval::vec(0, {}, 1), file(2, "b"),
                                 {.failing_allocations = {0}});
    EXPECT_EQ(result_of(spare), done_result()) << summary(spare.outcome);
    EXPECT_EQ(lines(spare.outcome), Lines{"called m.f"});
    EXPECT_EQ(spare.vec->value, eval::vec(0, {file(2, "b")}));
}

// The callee cleans up the value, exactly once, and the Vec is as it was.
TEST(IrEval, AFailedPushCleansItsValue) {
    const OnVec ran = on_files(Builtin::vec_push, eval::vec(0, {file(1, "a")}), file(2, "b"),
                               {.failing_allocations = {0}});
    EXPECT_EQ(result_of(ran), failed_result()) << summary(ran.outcome);
    EXPECT_EQ(lines(ran.outcome), (Lines{"called m.f", "cleaned 2 b"}));
    EXPECT_EQ(ran.vec->value, eval::vec(0, {file(1, "a")}));
}

// On a Vec of one element with that much room to spare.
OnVec reserve(std::uint64_t spare, std::uint64_t additional, const Script& script) {
    return on_files(Builtin::vec_reserve, eval::vec(0, {file(1, "a")}, spare), plus(additional),
                    script);
}

TEST(IrEval, AReserveMakesRoomForMore) {
    const OnVec grown = reserve(1, 3, {});
    EXPECT_EQ(result_of(grown), done_result()) << summary(grown.outcome);
    EXPECT_EQ(lines(grown.outcome), (Lines{"called m.f", "allocated 1 provider 0 size 32 align 8",
                                           "released 0 provider 0 size 16 align 8"}));
    EXPECT_EQ(grown.vec->value, eval::vec(0, {file(1, "a")}, 3));

    const OnVec enough = reserve(3, 3, {.failing_allocations = {0}});
    EXPECT_EQ(result_of(enough), done_result()) << summary(enough.outcome);
    EXPECT_EQ(lines(enough.outcome), Lines{"called m.f"});
}

// The allocation fails, or the size would not even fit in a usize.
TEST(IrEval, AFailedReserveLeavesTheVecAsItWas) {
    for (const OnVec& failed :
         {reserve(1, 3, {.failing_allocations = {0}}), reserve(1, 18446744073709551615U, {})}) {
        EXPECT_EQ(result_of(failed), failed_result()) << summary(failed.outcome);
        EXPECT_EQ(lines(failed.outcome), Lines{"called m.f"});
        EXPECT_EQ(failed.vec->value, eval::vec(0, {file(1, "a")}, 1));
    }
}

TEST(IrEval, APushReservedNeedsSpareCapacity) {
    const OnVec stored =
        on_files(Builtin::vec_push_reserved, eval::vec(0, {file(1, "a")}, 1), file(2, "b"));
    EXPECT_EQ(summary(stored.outcome), "nothing");
    EXPECT_EQ(lines(stored.outcome), Lines{"called m.f"});
    EXPECT_EQ(stored.vec->value, eval::vec(0, {file(1, "a"), file(2, "b")}));

    const OnVec full =
        on_files(Builtin::vec_push_reserved, eval::vec(0, {file(1, "a")}), file(2, "b"));
    EXPECT_EQ(summary(full.outcome), "trap no_capacity");
    EXPECT_EQ(lines(full.outcome), Lines{"called m.f"});
}

// Last to first; the memory stays.
TEST(IrEval, AClearCleansTheElements) {
    const OnVec ran =
        on_files(Builtin::vec_clear, eval::vec(0, {file(1, "a"), file(2, "b")}, 1), std::nullopt);
    EXPECT_EQ(summary(ran.outcome), "nothing");
    EXPECT_EQ(lines(ran.outcome), (Lines{"called m.f", "cleaned 2 b", "cleaned 1 a"}));
    EXPECT_EQ(ran.vec->value, eval::vec(0, {}, 3));
}

// A Vec without one of its elements is not whole, and no built-in takes it for one that is.
TEST(IrEval, ABuiltinOnAVecWithoutAnElementFaults) {
    using enum Builtin;
    for (const Builtin builtin : {vec_clear, vec_push, vec_reserve, vec_push_reserved}) {
        for (const bool moved : {false, true}) {
            Body body;
            const SlotId held = body.parameter(body.b.reference(body.b.vec(body.file)), "held");
            const SlotId zero = body.parameter(body.usize);
            const SlotId fresh = body.parameter(body.file);
            const SlotId taken = body.slot(body.file);
            const Place first = at(held, {deref(), element(zero)});
            if (moved) {
                body.emit(Move{.dst = at(taken), .source = first});
            } else {
                body.emit(Drop{first});
            }
            std::vector<SlotId> arguments{held};
            if (builtin == vec_reserve) {
                arguments.push_back(zero);
            } else if (builtin != vec_clear) {
                arguments.push_back(fresh);
            }
            std::optional<Place> dst;
            if (builtin == vec_push || builtin == vec_reserve) {
                dst = at(body.slot(body.done));
            }
            body.emit(CallBuiltin{.dst = dst, .builtin = builtin, .arguments = arguments});
            const Outcome outcome = body.run(
                {eval::reference_to(eval::store(eval::vec(0, {file(1, "a"), file(2, "b")}, 1))),
                 plus(0), file(3, "c")});
            expect_fault(outcome, "held is used while it is empty");
            EXPECT_EQ(lines(outcome),
                      moved ? Lines{"called m.f"} : (Lines{"called m.f", "cleaned 1 a"}))
                << to_string(builtin);
        }
    }
}

// ----- The events of the memory of a Vec -----

// Each allocation and release has its block, provider, size and alignment (ADR 0050, row 25). The
// block of a Vec that is given has the first number, as here: 0 is released by the drop.
TEST(IrEval, ADropReleasesTheBlockAfterTheElements) {
    Body body;
    const SlotId held = body.parameter(body.b.vec(body.file));
    body.emit(Drop{at(held)});
    const Outcome outcome = body.run({eval::vec(0, {file(1, "a"), file(2, "b")})});
    EXPECT_EQ(lines(outcome), (Lines{"called m.f", "cleaned 2 b", "cleaned 1 a",
                                     "released 0 provider 0 size 16 align 8", "cleaned 0 Vec"}));
}

// Reserves room for three in an empty Vec of the element, which is then dropped.
template <typename Element> Lines reserve_and_drop(Element element) {
    Body body;
    const TypeId bytes = body.b.vec(element(body));
    const SlotId held = body.parameter(bytes);
    const SlotId count = body.parameter(body.usize);
    const SlotId borrowed = body.slot(body.b.reference(bytes));
    const SlotId made = body.slot(body.done);
    body.emit(Ref{.dst = borrowed, .source = at(held)});
    body.emit(CallBuiltin{
        .dst = at(made), .builtin = Builtin::vec_reserve, .arguments = {borrowed, count}});
    body.emit(Drop{at(held)});
    return lines(body.run({eval::vec(0), plus(3)}));
}

// An element of u8 and u32 takes eight bytes, not five.
TEST(IrEval, ABlockHasTheStrideAndAlignmentOfTheLayout) {
    const auto padded = [](Body& body) {
        return body.b.structure("m.S", {{.name = "a", .type = body.u8},
                                        {.name = "b", .type = body.b.type(TypeKind::u32)}});
    };
    EXPECT_EQ(reserve_and_drop(padded),
              (Lines{"called m.f", "allocated 0 provider 0 size 24 align 4",
                     "released 0 provider 0 size 24 align 4", "cleaned 0 Vec"}));
}

// Elements of size zero take no memory, so there is no block to record.
TEST(IrEval, AVecOfSizeZeroRecordsNoBlock) {
    const auto empty = [](Body& body) { return body.b.array(body.u8, 0); };
    EXPECT_EQ(reserve_and_drop(empty), (Lines{"called m.f", "cleaned 0 Vec"}));
}

// ----- The operations of a Vec (ADR 0050, rows 15 to 21) -----

using MakeType = std::function<TypeId(Body&)>;

TypeId byte_type(const Body& body) { return body.u8; }

TypeId file_type(const Body& body) { return body.file; }

TypeId size_type(const Body& body) { return body.usize; }

TypeId allocator_type(Body& body) { return body.b.type(TypeKind::allocator); }

TypeId view_type(Body& body) { return body.b.view(body.u8); }

TypeId done_type(const Body& body) { return body.done; }

TypeId cloned_type(Body& body) {
    return body.b.enumeration("Result<Vec<u8>, IoError>",
                              {{.name = "ok", .payloads = {body.b.vec(body.u8)}},
                               {.name = "err", .payloads = {body.error}}});
}

TypeId popped_type(Body& body) {
    return body.b.enumeration(
        "Option<u8>", {{.name = "some", .payloads = {body.u8}}, {.name = "none", .payloads = {}}});
}

struct Passed {
    MakeType type;
    Value value;
};

// One built-in on a Vec that the caller keeps. The result of the built-in is that of the function.
OnVec operate(const MakeType& element, Value vec, Builtin builtin, std::vector<Passed> passed,
              const MakeType& result = {}, const Script& script = {}) {
    Body body;
    const SlotId held = body.parameter(body.b.reference(body.b.vec(element(body))), "held");
    const std::shared_ptr<eval::Storage> storage = eval::store(std::move(vec));
    std::vector<SlotId> arguments{held};
    std::vector<Value> values{eval::reference_to(storage)};
    for (Passed& one : passed) {
        arguments.push_back(body.parameter(one.type(body)));
        values.push_back(std::move(one.value));
    }
    std::optional<Place> dst;
    if (result) {
        dst = at(body.result(result(body)));
    }
    body.emit(CallBuiltin{.dst = dst, .builtin = builtin, .arguments = arguments});
    Outcome outcome = body.run(std::move(values), script);
    return {.vec = storage, .outcome = std::move(outcome)};
}

Value byte_vec(std::uint32_t resource, const std::vector<std::uint64_t>& of,
               std::uint64_t spare = 0, std::uint32_t provider = 0) {
    std::vector<Value> elements;
    elements.reserve(of.size());
    for (const std::uint64_t byte : of) {
        elements.push_back(plus(byte));
    }
    Value made = eval::vec(resource, std::move(elements), spare);
    std::get<eval::FakeVec>(made.data).provider = provider;
    return made;
}

Value some(Value value) { return eval::chosen(kOptionSome, {std::move(value)}); }

TEST(IrEval, AGrowthTakesTwiceTheCapacity) {
    const OnVec ran = operate(byte_type, byte_vec(0, {1, 2, 3}), Builtin::vec_push,
                              {{.type = byte_type, .value = plus(4)}}, done_type);
    EXPECT_EQ(result_of(ran), done_result()) << summary(ran.outcome);
    EXPECT_EQ(ran.vec->value, byte_vec(0, {1, 2, 3, 4}, 2));
    EXPECT_EQ(lines(ran.outcome), (Lines{"called m.f", "allocated 1 provider 0 size 6 align 1",
                                         "released 0 provider 0 size 3 align 1"}));
}

// No request is made for elements of size zero, so none can fail, and the capacity is counted to
// the largest usize.
TEST(IrEval, AVecOfSizeZeroAsksForNothing) {
    const auto empty = [](Body& body) { return body.b.array(body.u8, 0); };
    constexpr std::uint64_t kMost = 18446744073709551615U;
    const OnVec grown = operate(empty, eval::vec(0), Builtin::vec_reserve,
                                {{.type = size_type, .value = plus(kMost)}}, done_type,
                                {.failing_allocations = {0}});
    EXPECT_EQ(result_of(grown), done_result()) << summary(grown.outcome);
    EXPECT_EQ(grown.vec->value, eval::vec(0, {}, kMost));
    EXPECT_EQ(lines(grown.outcome), Lines{"called m.f"});

    const OnVec past = operate(empty, eval::vec(0, {eval::parts({})}), Builtin::vec_reserve,
                               {{.type = size_type, .value = plus(kMost)}}, done_type);
    EXPECT_EQ(result_of(past), failed_result()) << summary(past.outcome);
    EXPECT_EQ(past.vec->value, eval::vec(0, {eval::parts({})}));
}

TEST(IrEval, AllocatorsAreTheOnesGiven) {
    const OnVec asked =
        operate(byte_type, byte_vec(0, {}, 0, 3), Builtin::vec_allocator, {}, allocator_type);
    EXPECT_EQ(result_of(asked), eval::allocator(3)) << summary(asked.outcome);

    Body body;
    const SlotId heap = body.slot(allocator_type(body));
    const SlotId made = body.result(body.b.vec(body.u8));
    body.emit(CallBuiltin{.dst = at(heap), .builtin = Builtin::allocator_heap, .arguments = {}});
    body.emit(CallBuiltin{.dst = at(made), .builtin = Builtin::vec_new, .arguments = {heap}});
    const Outcome outcome = body.run();
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr) << summary(outcome);
    EXPECT_EQ(*value, byte_vec(0, {}));
    EXPECT_EQ(lines(outcome), Lines{"called m.f"});
}

// The result of one operation and the events of its run.
void expect_ran(const OnVec& ran, const Value& result, const Lines& events) {
    EXPECT_EQ(result_of(ran), result) << summary(ran.outcome);
    EXPECT_EQ(lines(ran.outcome), events);
}

// Exactly the length, through the allocator that is given, and nothing for an empty one.
TEST(IrEval, ACloneHasTheLengthAndTheGivenAllocator) {
    const auto clone = [](Value of, const Script& script = {}) {
        return operate(byte_type, std::move(of), Builtin::vec_clone,
                       {{.type = allocator_type, .value = eval::allocator(2)}}, cloned_type,
                       script);
    };
    const OnVec copied = clone(byte_vec(0, {7, 8}, 3));
    expect_ran(copied, eval::chosen(kResultOk, {byte_vec(1, {7, 8}, 0, 2)}),
               {"called m.f", "allocated 1 provider 2 size 2 align 1"});
    EXPECT_EQ(copied.vec->value, byte_vec(0, {7, 8}, 3));

    const OnVec nothing = clone(byte_vec(0, {}, 3), {.failing_allocations = {0}});
    expect_ran(nothing, eval::chosen(kResultOk, {byte_vec(1, {}, 0, 2)}), {"called m.f"});

    const OnVec failed = clone(byte_vec(0, {7}), {.failing_allocations = {0}});
    expect_ran(failed, failed_result(), {"called m.f"});
    EXPECT_EQ(failed.vec->value, byte_vec(0, {7}));
}

TEST(IrEval, AnInsertPutsTheValueAtTheIndex) {
    const auto insert = [](std::uint64_t index, const Script& script = {}) {
        return operate(
            file_type, eval::vec(0, {file(1, "a"), file(2, "b")}), Builtin::vec_insert,
            {{.type = size_type, .value = plus(index)}, {.type = file_type, .value = file(3, "c")}},
            done_type, script);
    };
    const std::vector<std::vector<Value>> at{
        {file(3, "c"), file(1, "a"), file(2, "b")},
        {file(1, "a"), file(3, "c"), file(2, "b")},
        {file(1, "a"), file(2, "b"), file(3, "c")},
    };
    for (std::uint64_t index = 0; index < 3; ++index) {
        const OnVec ran = insert(index);
        EXPECT_EQ(result_of(ran), done_result()) << summary(ran.outcome);
        EXPECT_EQ(ran.vec->value, eval::vec(0, at[index], 1)) << index;
    }
    const OnVec failed = insert(1, {.failing_allocations = {0}});
    expect_ran(failed, failed_result(), {"called m.f", "cleaned 3 c"});
    EXPECT_EQ(failed.vec->value, eval::vec(0, {file(1, "a"), file(2, "b")}));
    // Past the length it traps before it asks for memory.
    const OnVec past = insert(3);
    EXPECT_EQ(summary(past.outcome), "trap index");
    EXPECT_EQ(lines(past.outcome), Lines{"called m.f"});
}

TEST(IrEval, ARemoveGivesTheElementAndClosesTheGap) {
    const auto remove = [](std::uint64_t index) {
        return operate(file_type, eval::vec(0, {file(1, "a"), file(2, "b"), file(3, "c")}),
                       Builtin::vec_remove, {{.type = size_type, .value = plus(index)}}, file_type);
    };
    const OnVec middle = remove(1);
    EXPECT_EQ(result_of(middle), file(2, "b")) << summary(middle.outcome);
    EXPECT_EQ(middle.vec->value, eval::vec(0, {file(1, "a"), file(3, "c")}, 1));
    EXPECT_EQ(lines(middle.outcome), Lines{"called m.f"});
    for (const std::uint64_t index : {std::uint64_t{3}, std::uint64_t{18446744073709551615U}}) {
        EXPECT_EQ(summary(remove(index).outcome), "trap index") << index;
    }
}

TEST(IrEval, APopTakesTheLastElementOrNone) {
    const OnVec full = operate(byte_type, byte_vec(0, {1, 2}), Builtin::vec_pop, {}, popped_type);
    EXPECT_EQ(result_of(full), some(plus(2))) << summary(full.outcome);
    EXPECT_EQ(full.vec->value, byte_vec(0, {1}, 1));
    const OnVec none = operate(byte_type, byte_vec(0, {}), Builtin::vec_pop, {}, popped_type);
    EXPECT_EQ(result_of(none), eval::chosen(kOptionNone)) << summary(none.outcome);
}

TEST(IrEval, AnExtendCopiesWhatTheViewHolds) {
    const std::shared_ptr<eval::Storage> source =
        eval::store(eval::parts({plus(7), plus(8), plus(9)}));
    const auto extend = [&source](const Script& script = {}) {
        return operate(byte_type, byte_vec(0, {1}), Builtin::vec_extend,
                       {{.type = view_type, .value = eval::view_of(source)}}, done_type, script);
    };
    const OnVec ran = extend();
    EXPECT_EQ(result_of(ran), done_result()) << summary(ran.outcome);
    EXPECT_EQ(ran.vec->value, byte_vec(0, {1, 7, 8, 9}));
    EXPECT_EQ(lines(ran.outcome), (Lines{"called m.f", "allocated 1 provider 0 size 4 align 1",
                                         "released 0 provider 0 size 1 align 1"}));
    const OnVec failed = extend({.failing_allocations = {0}});
    EXPECT_EQ(result_of(failed), failed_result()) << summary(failed.outcome);
    EXPECT_EQ(failed.vec->value, byte_vec(0, {1}));
}

// ----- get and expect -----

TEST(IrEval, AGetNeverTraps) {
    const auto get = [](std::uint64_t index) {
        Body body;
        const TypeId option =
            body.b.enumeration("Option<u8>", {{.name = "some", .payloads = {body.u8}},
                                              {.name = "none", .payloads = {}}});
        const TypeId window = body.b.view(body.u8);
        const SlotId input = body.parameter(window);
        const SlotId subscript = body.parameter(body.usize);
        const SlotId out = body.result(option);
        const SlotId one = body.slot(body.usize);
        const SlotId three = body.slot(body.usize);
        const SlotId cut = body.slot(window);
        body.emit(Const{.dst = one, .value = number(1)});
        body.emit(Const{.dst = three, .value = number(3)});
        body.emit(Subview{.dst = cut, .base = input, .lower = one, .upper = three});
        body.emit(
            CallBuiltin{.dst = at(out), .builtin = Builtin::get, .arguments = {cut, subscript}});
        const Outcome outcome =
            body.run({eval::view_of(eval::store(bytes({10, 20, 30, 40}))), plus(index)});
        const auto* value = std::get_if<Value>(&outcome.end);
        EXPECT_NE(value, nullptr) << summary(outcome);
        return value == nullptr ? Value{} : *value;
    };
    EXPECT_EQ(get(1), eval::chosen(kOptionSome, {plus(30)}));
    EXPECT_EQ(get(2), eval::chosen(kOptionNone));
    EXPECT_EQ(get(18446744073709551615U), eval::chosen(kOptionNone));
}

TEST(IrEval, AFailedExpectationIsCountedAndTheRunGoesOn) {
    Body body;
    const SlotId x = body.parameter(body.u8);
    const SlotId y = body.parameter(body.u8);
    const SlotId reached = body.result(body.boolean);
    body.emit(CallBuiltin{.builtin = Builtin::expect_equal, .arguments = {x, y}});
    body.emit(CallBuiltin{.builtin = Builtin::expect_equal, .arguments = {y, x}});
    body.emit(Const{.dst = reached, .value = true});
    const Outcome same = body.run({plus(3), plus(3)});
    EXPECT_EQ(summary(same), "true");
    EXPECT_EQ(same.failures.size(), 0U);
    const Outcome differ = body.run({plus(3), plus(4)});
    EXPECT_EQ(summary(differ), "true");
    EXPECT_EQ(differ.failures.size(), 2U);
}

// expect.error on a held result and error, then what comes after it.
struct ExpectError : Body {
    TypeId errors =
        b.enumeration("m.E", {{.name = "short", .payloads = {}}, {.name = "long", .payloads = {}}});
    TypeId read = b.enumeration("Result<File, m.E>", {{.name = "ok", .payloads = {file}},
                                                      {.name = "err", .payloads = {errors}}});
    SlotId result = parameter(read, "result");
    SlotId wanted = parameter(errors, "wanted");
    SlotId borrowed_result = slot(b.reference(read), "borrowed_result");
    SlotId borrowed_wanted = slot(b.reference(errors), "borrowed_wanted");
};

void borrow(ExpectError& body) {
    body.emit(Ref{.dst = body.borrowed_result, .source = at(body.result)});
    body.emit(Ref{.dst = body.borrowed_wanted, .source = at(body.wanted)});
}

void expect(ExpectError& body) {
    body.emit(CallBuiltin{.builtin = Builtin::expect_error,
                          .arguments = {body.borrowed_result, body.borrowed_wanted}});
}

// It reads both, so the second expectation finds what the first one did.
TEST(IrEval, AnExpectedError) {
    const auto twice = [](Value actual, std::uint32_t expected) {
        ExpectError body;
        borrow(body);
        expect(body);
        expect(body);
        body.emit(Drop{at(body.result)});
        return body.run({std::move(actual), eval::chosen(expected)});
    };
    const Outcome met = twice(eval::chosen(kResultErr, {eval::chosen(1)}), 1);
    EXPECT_EQ(summary(met), "nothing");
    EXPECT_EQ(met.failures.size(), 0U);
    const Outcome other = twice(eval::chosen(kResultErr, {eval::chosen(1)}), 0);
    EXPECT_EQ(summary(other), "nothing");
    EXPECT_EQ(other.failures.size(), 2U);
}

// The File that was not expected is still held, and the test drops it.
TEST(IrEval, AnExpectedErrorLeavesTheFileOfAnOk) {
    const auto ok = [] { return eval::chosen(kResultOk, {file(0, "a")}); };
    ExpectError body;
    borrow(body);
    expect(body);
    const Outcome kept = body.run({ok(), eval::chosen(0)});
    expect_fault(kept, "returns while result holds a value");
    EXPECT_EQ(kept.failures.size(), 1U);
    EXPECT_EQ(lines(kept), (Lines{"called m.f", "failed 0"}));

    body.emit(Drop{at(body.result)});
    const Outcome dropped = body.run({ok(), eval::chosen(0)});
    EXPECT_EQ(summary(dropped), "nothing");
    EXPECT_EQ(dropped.failures.size(), 1U);
    EXPECT_EQ(lines(dropped), (Lines{"called m.f", "failed 0", "cleaned 0 a"}));
}

TEST(IrEval, AnExpectedErrorNeedsHeldArguments) {
    const auto without = [](SlotId ExpectError::* emptied) {
        ExpectError body;
        const SlotId taken = body.slot(body.b.get(body.f).slots[(body.*emptied).index].type);
        borrow(body);
        body.emit(Move{.dst = at(taken), .source = at(body.*emptied)});
        expect(body);
        const Outcome outcome =
            body.run({eval::chosen(kResultErr, {eval::chosen(0)}), eval::chosen(0)});
        EXPECT_EQ(outcome.failures.size(), 0U);
        return outcome;
    };
    expect_fault(without(&ExpectError::result), "borrowed_result is used while it is empty");
    expect_fault(without(&ExpectError::wanted), "borrowed_wanted is used while it is empty");
}

TEST(IrEval, AFailTestCountsAsAFailedExpectation) {
    Body body;
    body.b.get(body.f).test = true;
    const SlotId error = body.parameter(body.error);
    body.emit(FailTest{error});
    const Outcome outcome = body.run({eval::chosen(0)});
    EXPECT_EQ(summary(outcome), "nothing");
    EXPECT_EQ(outcome.failures.size(), 1U);
}

// The error is cleaned up at once, and the failure is recorded at the return: what traps before it
// ends the test first.
TEST(IrEval, AFailTestIsRecordedWhereTheTestReturns) {
    const auto test = [](bool holds) {
        Body body;
        body.b.get(body.f).test = true;
        const SlotId error = body.parameter(body.file);
        const SlotId kept = body.parameter(body.file);
        const SlotId condition = body.parameter(body.boolean);
        body.emit(FailTest{error});
        body.emit(Drop{at(kept)});
        body.emit(CheckAssert{condition});
        return body.run({file(0, "error"), file(1, "kept"), Value{.data = holds}});
    };
    const Outcome recorded = test(true);
    EXPECT_EQ(summary(recorded), "nothing");
    EXPECT_EQ(lines(recorded),
              (Lines{"called m.f", "cleaned 0 error", "cleaned 1 kept", "failed 0"}));
    ASSERT_EQ(recorded.failures.size(), 1U);
    EXPECT_EQ(recorded.failures[0].values, std::vector<Value>{file(0, "error")});
    const Outcome trapped = test(false);
    EXPECT_EQ(summary(trapped), "trap assertion");
    EXPECT_EQ(trapped.failures.size(), 0U);
}

TEST(IrEval, AFailTestOfVoidHasNoValue) {
    Body body;
    body.b.get(body.f).test = true;
    body.emit(FailTest{});
    const Outcome outcome = body.run({});
    EXPECT_EQ(summary(outcome), "nothing");
    ASSERT_EQ(outcome.failures.size(), 1U);
    EXPECT_TRUE(outcome.failures[0].values.empty());
}

// A built-in too may not write over a held value.
TEST(IrEval, ABuiltinOverwritesNoHeldValue) {
    Body body;
    const SlotId path = body.parameter(body.str);
    const SlotId r = body.parameter(body.opened, "r");
    body.emit(CallBuiltin{.dst = at(r), .builtin = Builtin::file_open, .arguments = {path}});
    expect_fault(body.run({eval::text("b"), eval::chosen(kResultOk, {file(0, "a")})}),
                 "r is overwritten");
}

}  // namespace
}  // namespace nex::ir::fixture
