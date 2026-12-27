// Hand-built IR modules for the tests of nex_ir.
#pragma once

#include "ir/ir.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nex::ir::fixture {

[[nodiscard]] inline Place at(SlotId slot, std::vector<Step> steps = {}) {
    return {.root = slot, .steps = std::move(steps)};
}

[[nodiscard]] inline Place at(GlobalId global) { return {.root = global, .steps = {}}; }

[[nodiscard]] constexpr Step deref() noexcept { return {.kind = StepKind::deref}; }

[[nodiscard]] constexpr Step field(std::uint32_t index) noexcept {
    return {.kind = StepKind::field, .index = index};
}

[[nodiscard]] constexpr Step element(SlotId subscript) noexcept {
    return {.kind = StepKind::element, .subscript = subscript};
}

[[nodiscard]] constexpr Step payload(std::uint32_t case_index, std::uint32_t position) noexcept {
    return {.kind = StepKind::payload, .index = case_index, .position = position};
}

[[nodiscard]] inline Integer number(std::uint64_t magnitude, bool negative = false) noexcept {
    return {.magnitude = magnitude, .negative = negative};
}

// Makes types and declarations of a module.
class Builder {
public:
    [[nodiscard]] Module& module() noexcept { return module_; }

    TypeId type(TypeKind kind) { return module_.types.of(kind); }

    TypeId array(TypeId element, std::uint64_t length) {
        return module_.types.intern(
            {.kind = TypeKind::array, .element = element, .length = length});
    }

    TypeId of_element(TypeKind kind, TypeId element) {
        return module_.types.intern({.kind = kind, .element = element});
    }

    TypeId view(TypeId element) { return of_element(TypeKind::view, element); }

    TypeId view_mut(TypeId element) { return of_element(TypeKind::view_mut, element); }

    TypeId reference(TypeId element) { return of_element(TypeKind::reference, element); }

    TypeId buffer(TypeId element) { return of_element(TypeKind::buffer, element); }

    TypeId structure(std::string name, std::vector<Field> fields) {
        const StructId id{static_cast<std::uint32_t>(module_.structs.size())};
        module_.structs.push_back({.name = std::move(name), .fields = std::move(fields)});
        return module_.types.intern({.kind = TypeKind::structure, .structure = id});
    }

    TypeId enumeration(std::string name, std::vector<Case> cases) {
        const EnumId id{static_cast<std::uint32_t>(module_.enums.size())};
        module_.enums.push_back({.name = std::move(name), .cases = std::move(cases)});
        return module_.types.intern({.kind = TypeKind::enumeration, .enumeration = id});
    }

    ConstantId constant(Constant made) {
        module_.constants.push_back(std::move(made));
        return {static_cast<std::uint32_t>(module_.constants.size() - 1)};
    }

    GlobalId global(std::string name, TypeId of, ConstantId value) {
        module_.globals.push_back({.name = std::move(name), .type = of, .value = value});
        return {static_cast<std::uint32_t>(module_.globals.size() - 1)};
    }

    // A function without slots or blocks.
    FunctionId function(std::string name, TypeId result_type) {
        module_.functions.push_back({.name = std::move(name),
                                     .test = false,
                                     .slots = {},
                                     .parameters = {},
                                     .result_type = result_type,
                                     .blocks = {},
                                     .span = {}});
        return {static_cast<std::uint32_t>(module_.functions.size() - 1)};
    }

    // Good until the next function is made.
    Function& get(FunctionId id) { return module_.functions[id.index]; }

    SlotId slot(FunctionId id, TypeId of, std::string name = {}) {
        Function& function = get(id);
        function.slots.push_back({.name = std::move(name), .type = of});
        return {static_cast<std::uint32_t>(function.slots.size() - 1)};
    }

    BlockId block(FunctionId id) {
        Function& function = get(id);
        function.blocks.push_back({.instructions = {}, .terminator_span = {}});
        return {static_cast<std::uint32_t>(function.blocks.size() - 1)};
    }

    void emit(FunctionId id, BlockId into, InstructionData data) {
        get(id).blocks[into.index].instructions.push_back({.data = std::move(data), .span = {}});
    }

    void end(FunctionId id, BlockId of, Terminator terminator) {
        get(id).blocks[of.index].terminator = std::move(terminator);
    }

private:
    Module module_;
};

// A module that verifies and has every instruction, terminator and place step.
[[nodiscard]] inline Module everything() {
    Builder b;
    const TypeId nothing = b.type(TypeKind::void_type);
    const TypeId boolean = b.type(TypeKind::boolean);
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId i32 = b.type(TypeKind::i32);
    const TypeId usize = b.type(TypeKind::usize);
    const TypeId str = b.type(TypeKind::str);
    const TypeId file = b.type(TypeKind::file);
    const TypeId bytes = b.buffer(u8);
    const TypeId three = b.array(u8, 3);
    const TypeId two = b.array(u8, 2);
    const TypeId pair =
        b.structure("m.Pair", {{.name = "a", .type = u8}, {.name = "b", .type = bytes}});
    const TypeId option = b.enumeration(
        "Option<u8>", {{.name = "some", .payloads = {u8}}, {.name = "none", .payloads = {}}});
    const TypeId io_error = b.enumeration("IoError", {{.name = "failed", .payloads = {}}});
    const TypeId opened =
        b.enumeration("Result<File, IoError>", {{.name = "ok", .payloads = {file}},
                                                {.name = "err", .payloads = {io_error}}});

    const ConstantId one = b.constant({.value = number(1)});
    const ConstantId second = b.constant({.value = number(2)});
    const ConstantId front =
        b.constant({.value = ArrayConstant{{{.value = one}, {.value = second}}}});
    const ConstantId all =
        b.constant({.value = ArrayConstant{{{.value = front, .spread = true}, {.value = one}}}});
    const GlobalId table = b.global("m.table", three, all);

    const FunctionId f = b.function("m.f", u8);
    const SlotId x = b.slot(f, u8, "x");
    const SlotId held = b.slot(f, b.reference(pair), "pair");
    const SlotId ret = b.slot(f, u8);
    b.get(f).parameters = {x, held};
    b.get(f).result = ret;
    const SlotId flag = b.slot(f, boolean);
    const SlotId small = b.slot(f, u8);
    const SlotId n = b.slot(f, usize);
    const SlotId window = b.slot(f, b.view(u8));
    const SlotId buffer = b.slot(f, bytes);
    const SlotId borrowed = b.slot(f, b.reference(bytes));
    const SlotId path = b.slot(f, str);
    const SlotId result = b.slot(f, opened);
    const SlotId maybe = b.slot(f, option);
    const SlotId wide = b.slot(f, i32);
    const SlotId made = b.slot(f, pair);
    const SlotId triple = b.slot(f, three);
    const SlotId couple = b.slot(f, two);
    const FunctionId g = b.function("m.g", nothing);

    std::vector<BlockId> blocks;
    blocks.reserve(6);
    for (int i = 0; i < 6; ++i) {
        blocks.push_back(b.block(f));
    }
    const auto in = [&b, f, &blocks](std::size_t block, InstructionData data) {
        b.emit(f, blocks[block], std::move(data));
    };

    in(0, Const{.dst = small, .value = number(7)});
    in(0, Const{.dst = flag, .value = true});
    in(0, Binary{.op = BinaryOp::add, .dst = small, .lhs = x, .rhs = small});
    in(0, Convert{.dst = wide, .operand = small});
    in(0, Unary{.op = UnaryOp::neg, .dst = wide, .operand = wide});
    in(0, Unary{.op = UnaryOp::logical_not, .dst = flag, .operand = flag});
    in(0, Compare{.op = CompareOp::lt, .dst = flag, .lhs = x, .rhs = small});
    in(0, Copy{.dst = at(triple), .source = at(table)});
    in(0, View{.dst = window, .source = at(triple)});
    in(0, Len{.dst = n, .source = at(window)});
    in(0, Subview{.dst = window, .base = window, .lower = n, .upper = n});
    in(0, CheckRange{.lower = n, .upper = n, .length = n});
    in(0, CheckIndex{.index = n, .length = n});
    in(0, CheckBound{.kind = TrapKind::index, .offset = n, .length = n});
    in(0, CheckAssert{.condition = flag});
    in(0, Copy{.dst = at(small), .source = at(window, {element(n)})});
    in(0, Ref{.dst = borrowed, .source = at(made, {field(1)})});
    in(0, Copy{.dst = at(small), .source = at(held, {deref(), field(0)})});
    in(0, Call{.dst = at(small), .callee = f, .arguments = {x, held}});
    in(0, Call{.callee = g, .arguments = {}});
    b.end(f, blocks[0], Jump{blocks[1]});

    in(1, Const{.dst = path, .value = std::string{"a\"b\\\n\x01"}});
    in(1, CheckBoundary{.text = path, .offset = n});
    in(1, CallBuiltin{.dst = at(result), .builtin = Builtin::file_open, .arguments = {path}});
    b.end(f, blocks[1],
          CaseTest{.place = at(result),
                   .case_index = kResultOk,
                   .on_match = blocks[2],
                   .on_other = blocks[3]});

    in(2, Drop{at(result)});
    b.end(f, blocks[2], Jump{blocks[3]});

    in(3, Aggregate{.dst = at(made), .parts = {{.value = small}, {.value = buffer}}});
    in(3, Aggregate{.dst = at(maybe), .case_index = kOptionSome, .parts = {{.value = small}}});
    in(3, Aggregate{.dst = at(triple),
                    .parts = {{.value = small}, {.value = couple, .spread = true}}});
    in(3, Move{.dst = at(small), .source = at(maybe, {payload(kOptionSome, 0)})});
    in(3, SetCase{.dst = at(maybe), .case_index = kOptionNone});
    in(3, Move{.dst = at(ret), .source = at(small)});
    in(3, Drop{at(buffer)});
    b.end(f, blocks[3], Branch{.condition = flag, .on_true = blocks[4], .on_false = blocks[5]});
    b.end(f, blocks[4], Return{});
    b.end(f, blocks[5], Unreachable{});

    const FunctionId test = b.function("\"works\"", nothing);
    b.get(test).test = true;
    const SlotId error = b.slot(test, io_error);
    const BlockId only = b.block(test);
    b.emit(test, only, FailTest{error});
    b.end(test, only, Return{});
    return std::move(b.module());
}

}  // namespace nex::ir::fixture
